#!/usr/bin/env bash
# build-jna.sh - Builds a JNA jar (core + jna-platform) and a static libjnidispatch archive for Emscripten.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
WORKSPACE="$SCRIPT_DIR"

JNA_REPO="https://github.com/java-native-access/jna.git"
# 5.19.1 (Minecraft 26.4's, as 5.19.1-mojang: the same classes, re-signed Windows DLLs). One jar of 5.19.1 core and
# jna-platform replaces every JNA Minecraft ships (none before 1.8.2, then 3.4.0, 4.4.0 and 5.8.0 through 5.19.1, with
# platform 3.4.0 or the matching jna-platform): what Mojang's jars use of it links against 5.19.1 unchanged.
# jna.patch adds the wasm natives (libraries from the static registry, closures from libffi's pool) and re-adds the
# JNA 3.x/4.x API that 5.0 removed, for mods compiled against it.
JNA_REF="${JNA_REF:-5.19.1}"
JNA_PATCH="${JNA_PATCH:-$SCRIPT_DIR/jna.patch}"
EXPECTED_EMSDK_VERSION="${EXPECTED_EMSDK_VERSION:-6.0.3}"
ANT_VERSION="${ANT_VERSION:-1.10.15}"
ANT_BASE_URL="${ANT_BASE_URL:-https://archive.apache.org/dist/ant/binaries}"
ANT_CACHE_ROOT="${ANT_CACHE_ROOT:-$WORKSPACE/.cache}"

OUTPUT_DIR="${OUTPUT_DIR:-}"
VARIANT="${VARIANT:-mt}"
KEEP_TMP="false"
TMP_DIR=""

usage() {
    cat <<'EOF'
Usage: build-jna.sh [options]

Options:
  --variant=<mt|st>            Build variant (default: mt).
  --output-dir=<path>          Output directory (default: tools/native-deps/out/<variant>).
  --jna-ref=<ref>              JNA git ref/tag (default: 5.19.1).
  --jna-patch=<path>           Optional patch to apply to the jna clone.
  --ant-cache-root=<path>      Persistent Apache Ant cache root.
  --tmp-dir=<path>             Temporary build directory (default: mktemp).
  --keep-tmp                   Keep temporary build directory.
  -h, --help                   Show this help message.

Environment overrides:
  VARIANT
  OUTPUT_DIR
  JNA_REF
  JNA_PATCH
  EXPECTED_EMSDK_VERSION
  ANT_CACHE_ROOT
EOF
}

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --output-dir=*) OUTPUT_DIR="${arg#*=}" ;;
        --jna-ref=*) JNA_REF="${arg#*=}" ;;
        --jna-patch=*) JNA_PATCH="${arg#*=}" ;;
        --ant-cache-root=*) ANT_CACHE_ROOT="${arg#*=}" ;;
        --tmp-dir=*) TMP_DIR="${arg#*=}" ;;
        --keep-tmp) KEEP_TMP="true" ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "ERROR: unknown argument '$arg'" >&2
            usage
            exit 1
            ;;
    esac
done

log() {
    echo "[build-jna/$VARIANT] $*"
}

require_cmd() {
    if ! command -v "$1" >/dev/null 2>&1; then
        echo "ERROR: required command '$1' not found" >&2
        exit 1
    fi
}

apply_patch_once() {
    local repo_dir="$1"
    local patch_file="$2"
    local patch_name="$3"

    if [ ! -f "$patch_file" ]; then
        return 0
    fi

    if git -C "$repo_dir" apply --check "$patch_file" >/dev/null 2>&1; then
        log "Applying $patch_name"
        git -C "$repo_dir" apply "$patch_file"
    elif git -C "$repo_dir" apply --reverse --check "$patch_file" >/dev/null 2>&1; then
        log "$patch_name already applied, skipping."
    else
        echo "ERROR: $patch_name cannot be applied cleanly in $repo_dir" >&2
        exit 1
    fi
}

setup_ant() {
    if [ -n "${ANT_HOME:-}" ] && [ -x "$ANT_HOME/bin/ant" ]; then
        printf '%s' "$ANT_HOME/bin/ant"
        return 0
    fi

    local ant_root="$ANT_CACHE_ROOT/apache-ant-$ANT_VERSION"
    local ant_archive="$ANT_CACHE_ROOT/apache-ant-$ANT_VERSION-bin.tar.gz"
    mkdir -p "$ANT_CACHE_ROOT"

    if [ ! -x "$ant_root/bin/ant" ]; then
        if [ ! -f "$ant_archive" ]; then
            log "Downloading Apache Ant $ANT_VERSION" >&2
            curl -fsSL --retry 5 -o "$ant_archive" "$ANT_BASE_URL/apache-ant-$ANT_VERSION-bin.tar.gz"
        else
            log "Using cached Apache Ant archive: $ant_archive" >&2
        fi

        rm -rf "$ant_root"
        tar -xzf "$ant_archive" -C "$ANT_CACHE_ROOT"
    fi

    if [ ! -x "$ant_root/bin/ant" ]; then
        echo "ERROR: failed to initialize Apache Ant in $ant_root" >&2
        exit 1
    fi

    printf '%s' "$ant_root/bin/ant"
}

detect_java_home() {
    if [ -n "${JAVA_HOME:-}" ] && [ -f "$JAVA_HOME/include/jni.h" ]; then
        printf '%s' "$JAVA_HOME"
        return 0
    fi

    if command -v javac >/dev/null 2>&1; then
        local javac_path
        javac_path="$(readlink -f "$(command -v javac)")"
        local guessed_home
        guessed_home="$(dirname "$(dirname "$javac_path")")"
        if [ -f "$guessed_home/include/jni.h" ]; then
            printf '%s' "$guessed_home"
            return 0
        fi
    fi

    return 1
}

# The value of a <property name="NAME" value="..."/> in JNA's common.xml.
jna_property() {
    sed -n "s/.*<property name=\"$1\" value=\"\([^\"]*\)\".*/\1/p" "$JNA_SRC_DIR/common.xml" | head -n1
}

require_cmd git
require_cmd emcc
require_cmd emar
require_cmd curl
require_cmd tar
require_cmd javac
require_cmd jar

EMCC_VERSION_LINE="$(emcc --version | sed -n '1p')"
if [ -n "$EXPECTED_EMSDK_VERSION" ] && ! printf '%s' "$EMCC_VERSION_LINE" | grep -qE " $EXPECTED_EMSDK_VERSION[ -]"; then
    echo "ERROR: emcc version mismatch. Expected emsdk $EXPECTED_EMSDK_VERSION, got: $EMCC_VERSION_LINE" >&2
    exit 1
fi

JAVA_HOME_DETECTED="$(detect_java_home || true)"
if [ -z "$JAVA_HOME_DETECTED" ]; then
    echo "ERROR: unable to find a JDK with JNI headers. Set JAVA_HOME to a JDK path." >&2
    exit 1
fi

case "$VARIANT" in
    mt) PTHREAD_FLAGS=(-pthread) ;;
    st) PTHREAD_FLAGS=() ;;
    *)
        echo "ERROR: --variant must be mt or st (got '$VARIANT')" >&2
        exit 1
        ;;
esac

if [ -z "$OUTPUT_DIR" ]; then
    OUTPUT_DIR="$WORKSPACE/out/$VARIANT"
fi

if [ -n "$TMP_DIR" ]; then
    mkdir -p "$TMP_DIR"
else
    TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ikvm-jna-build-${VARIANT}.XXXXXX")"
fi

cleanup() {
    if [ "$KEEP_TMP" = "true" ]; then
        log "Keeping temp directory: $TMP_DIR"
    else
        rm -rf "$TMP_DIR"
    fi
}
trap cleanup EXIT

JNA_SRC_DIR="$WORKSPACE/jna"
LIBFFI_INCLUDE_DIR="$WORKSPACE/out/$VARIANT/libffi-include"

# jnidispatch's closures come from the pool of this libffi build: it has to carry closure-sigs/jna.txt.
if [ ! -f "$LIBFFI_INCLUDE_DIR/ffi.h" ] || [ ! -f "$LIBFFI_INCLUDE_DIR/ffitarget.h" ]; then
    echo "ERROR: expected configured libffi headers not found under $LIBFFI_INCLUDE_DIR" >&2
    echo "Run build-libffi.sh for variant '$VARIANT' before build-jna.sh." >&2
    exit 1
fi

if [ ! -d "$JNA_SRC_DIR/.git" ]; then
    log "Cloning jna @ $JNA_REF"
    git clone --depth 1 --branch "$JNA_REF" "$JNA_REPO" "$JNA_SRC_DIR"
else
    log "jna source already present, skipping clone."
fi

CHECKOUT_REF="$(git -C "$JNA_SRC_DIR" describe --tags --always 2>/dev/null || true)"
if [ "$CHECKOUT_REF" != "$JNA_REF" ]; then
    echo "ERROR: jna checkout is at '$CHECKOUT_REF' but expected '$JNA_REF'." >&2
    echo "Remove '$JNA_SRC_DIR' so it is re-cloned at the correct ref." >&2
    exit 1
fi

apply_patch_once "$JNA_SRC_DIR" "$JNA_PATCH" "$(basename "$JNA_PATCH")"

ANT_CMD="$(setup_ant)"

# `javah` (which build-native=true enables) compiles the core classes (stamping Version.java with the release version and native version) and writes
# their JNI headers plus jni.properties: the checksum of the native API those headers declare.
log "Compiling jna core classes with Ant"
rm -rf "$JNA_SRC_DIR/build"
(cd "$JNA_SRC_DIR" && env JAVA_HOME="$JAVA_HOME_DETECTED" "$ANT_CMD" -Drelease=true -Dbuild-native=true javah)

JNI_PROPERTIES="$JNA_SRC_DIR/build/headers/jni.properties"
JNI_VERSION="$(sed -n 's/^version=//p' "$JNI_PROPERTIES")"
JNI_CHECKSUM="$(sed -n 's/^checksum=//p' "$JNI_PROPERTIES")"
EXPECTED_JNI_VERSION="$(jna_property jni.major).$(jna_property jni.minor).$(jna_property jni.revision)"
EXPECTED_JNI_CHECKSUM="$(jna_property jni.md5)"
# Native.java refuses a jnidispatch of another version, and the patch only adds Java code: neither may move.
if [ "$JNI_VERSION" != "$EXPECTED_JNI_VERSION" ] || [ "$JNI_CHECKSUM" != "$EXPECTED_JNI_CHECKSUM" ]; then
    echo "ERROR: jnidispatch API is $JNI_VERSION/$JNI_CHECKSUM, expected $EXPECTED_JNI_VERSION/$EXPECTED_JNI_CHECKSUM" >&2
    echo "(a native method was added or changed: jna.patch must keep JNA's native API as it is)" >&2
    exit 1
fi
log "jnidispatch native API $JNI_VERSION ($JNI_CHECKSUM)"

JAVAC_RELEASE_ARGS=(--release 8)
if ! javac --release 8 -version >/dev/null 2>&1; then
    JAVAC_RELEASE_ARGS=(-source 8 -target 8)
fi

log "Compiling jna-platform classes"
PLATFORM_CLASSES_DIR="$TMP_DIR/platform-classes"
mkdir -p "$PLATFORM_CLASSES_DIR"
find "$JNA_SRC_DIR/contrib/platform/src" -name '*.java' > "$TMP_DIR/platform-sources.txt"
"$JAVA_HOME_DETECTED/bin/javac" "${JAVAC_RELEASE_ARGS[@]}" -nowarn -encoding UTF-8 \
    -cp "$JNA_SRC_DIR/build/classes" -d "$PLATFORM_CLASSES_DIR" @"$TMP_DIR/platform-sources.txt"

# One jar, core and platform: the loader routes every com.sun.jna. class to one bundle (build-ikvmc.py).
JAR_STAGING_DIR="$TMP_DIR/jar-staging"
mkdir -p "$JAR_STAGING_DIR"
cp -a "$JNA_SRC_DIR/build/classes/." "$JAR_STAGING_DIR/"
cp -a "$PLATFORM_CLASSES_DIR/." "$JAR_STAGING_DIR/"
mkdir -p "$OUTPUT_DIR"
rm -f "$OUTPUT_DIR/jna.jar"
jar cf "$OUTPUT_DIR/jna.jar" -C "$JAR_STAGING_DIR" .

log "Compiling jnidispatch"
NATIVE_FLAGS=(
    -O2
    -fPIC
    -Wno-error
    -D_REENTRANT
    -DNO_JAWT
    -DJNA_JNI_VERSION="\"$JNI_VERSION\""
    -DCHECKSUM="\"$JNI_CHECKSUM\""
    # Each library's JNI_OnLoad gets a name of its own when linked statically; the registry (gen-static-libs.py)
    # exposes __lib<name>_JNI_OnLoad as that library's JNI_OnLoad.
    -DJNI_OnLoad=__libjnidispatch_JNI_OnLoad
    -DJNI_OnUnload=__libjnidispatch_JNI_OnUnload
    -I"$JNA_SRC_DIR/native"
    -I"$JNA_SRC_DIR/build/headers"
    -I"$LIBFFI_INCLUDE_DIR"
    -I"$JAVA_HOME_DETECTED/include"
    -I"$JAVA_HOME_DETECTED/include/linux"
)
NATIVE_OBJECTS=()
mkdir -p "$TMP_DIR/obj"
for src in dispatch.c callback.c; do
    obj="$TMP_DIR/obj/${src%.c}.o"
    emcc -c "$JNA_SRC_DIR/native/$src" -o "$obj" "${NATIVE_FLAGS[@]}" "${PTHREAD_FLAGS[@]}"
    NATIVE_OBJECTS+=("$obj")
done

rm -f "$OUTPUT_DIR/libjnidispatch.a"
emar rcs "$OUTPUT_DIR/libjnidispatch.a" "${NATIVE_OBJECTS[@]}"

log "Artifacts written to: $OUTPUT_DIR"
ls -lh "$OUTPUT_DIR/jna.jar" "$OUTPUT_DIR/libjnidispatch.a"
