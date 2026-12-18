#!/usr/bin/env bash
# build-shaderc.sh - builds shaderc for WASM, with the glslang its DEPS file pins, as one archive: the libshaderc that
# LWJGL's org.lwjgl.util.shaderc binds through function pointers (no JNI of its own). Minecraft 26.2 loads it once a
# Vulkan loader is there; 26.3 always (renderpearl compiles every shader, GLSL to SPIR-V, for both backends).
#
# Outputs in out/<variant>/:
#   libshaderc.a     shaderc and glslang, without SPIRV-Tools: its spv* and spvtools:: references resolve to the one
#                    copy in the link, libwink_tint.a's (build-wink.sh). Both are built at spirv-tools.env's revisions,
#                    which have to be the ones shaderc's DEPS names.
#
#   build-shaderc.sh [--variant=mt|st] [--shaderc-ref=<tag>] [--output-dir=<dir>] [--tmp-dir=<dir>] [--keep-tmp]
#
# The build directory defaults to .cache/ beside this script, not /tmp: a RAM-backed /tmp holds the object files of
# three large C++ projects otherwise.
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SHADERC_REPO="${SHADERC_REPO:-https://github.com/google/shaderc.git}"
SHADERC_REF="${SHADERC_REF:-v2026.5}"
SHADERC_SRC_DIR="${SHADERC_DIR:-$SCRIPT_DIR/shaderc}"
VARIANT="${VARIANT:-mt}"
OUTPUT_DIR="${OUTPUT_DIR:-}"
KEEP_TMP=false
TMP_DIR=""

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --shaderc-ref=*) SHADERC_REF="${arg#*=}" ;;
        --output-dir=*) OUTPUT_DIR="${arg#*=}" ;;
        --tmp-dir=*) TMP_DIR="${arg#*=}" ;;
        --keep-tmp) KEEP_TMP=true ;;
        -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "ERROR: unknown argument '$arg'" >&2; exit 1 ;;
    esac
done
case "$VARIANT" in
    mt) THREAD_FLAGS="-pthread" ;;
    st) THREAD_FLAGS="" ;;
    *) echo "ERROR: --variant must be mt or st" >&2; exit 1 ;;
esac
OUTPUT_DIR="${OUTPUT_DIR:-$SCRIPT_DIR/out/$VARIANT}"

log() { echo "[build-shaderc/$VARIANT] $*"; }
for c in git emcmake cmake emcc emar python3; do
    command -v "$c" >/dev/null 2>&1 || { echo "ERROR: required command '$c' not found" >&2; exit 1; }
done
CMAKE_GENERATOR=()
command -v ninja >/dev/null 2>&1 && CMAKE_GENERATOR=(-GNinja)

if [ ! -d "$SHADERC_SRC_DIR/.git" ]; then
    log "Cloning shaderc @ $SHADERC_REF"
    git clone --depth 1 --branch "$SHADERC_REF" "$SHADERC_REPO" "$SHADERC_SRC_DIR"
else
    log "shaderc source already present, using the working checkout."
fi
CHECKOUT_REF="$(git -C "$SHADERC_SRC_DIR" describe --tags --exact-match HEAD 2>/dev/null || git -C "$SHADERC_SRC_DIR" rev-parse --short HEAD)"
if [ "$CHECKOUT_REF" != "$SHADERC_REF" ]; then
    echo "ERROR: the shaderc checkout is at '$CHECKOUT_REF', not '$SHADERC_REF'" >&2
    exit 1
fi
# glslang, SPIRV-Tools and SPIRV-Headers at the commits shaderc's DEPS names (third_party/)
if [ ! -d "$SHADERC_SRC_DIR/third_party/glslang" ] || [ ! -d "$SHADERC_SRC_DIR/third_party/spirv-tools" ]; then
    log "Fetching shaderc's dependencies (utils/git-sync-deps)"
    (cd "$SHADERC_SRC_DIR" && python3 utils/git-sync-deps)
fi
# shaderc and glslang compile against the SPIRV-Tools headers here and link against Tint's SPIRV-Tools (C++ classes
# included), so the two must be the same revision.
# shellcheck source=spirv-tools.env
. "$SCRIPT_DIR/spirv-tools.env"
for dep in spirv-tools:$SPIRV_TOOLS_REV spirv-headers:$SPIRV_HEADERS_REV; do
    have="$(git -C "$SHADERC_SRC_DIR/third_party/${dep%%:*}" rev-parse HEAD)"
    if [ "$have" != "${dep#*:}" ]; then
        echo "ERROR: shaderc $SHADERC_REF has ${dep%%:*} $have, but spirv-tools.env (Tint's, the link's only SPIRV-Tools)" \
            "pins ${dep#*:}: move spirv-tools.env to shaderc's DEPS revisions, which rebuilds Tint (build-wink.sh)" >&2
        exit 1
    fi
done

if [ -n "$TMP_DIR" ]; then
    mkdir -p "$TMP_DIR"
else
    mkdir -p "$SCRIPT_DIR/.cache"
    TMP_DIR="$(mktemp -d "$SCRIPT_DIR/.cache/shaderc-build-${VARIANT}.XXXXXX")"
fi
cleanup() { if [ "$KEEP_TMP" = true ]; then log "Keeping $TMP_DIR"; else rm -rf "$TMP_DIR"; fi; }
trap cleanup EXIT
BUILD_DIR="$TMP_DIR/build"

# Install rules stay on although nothing is installed: SHADERC_SKIP_INSTALL hands glslang a generator expression that
# CMake's if() reads as true, so glslang's export then names SPIRV-Tools-opt, which the skip took out of every export set
# (v2026.5: "install(EXPORT glslang-targets ...) includes target SPIRV which requires target SPIRV-Tools-opt").
# The app links every native with exnref EH (emscripten 6 picks the encoding when compiling, and V8 refuses a module that
# mixes the two): glslang's and SPIRV-Tools' throws, if any are compiled in, must use the same.
FLAGS="$THREAD_FLAGS -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0"
log "Configuring shaderc ($FLAGS)"
emcmake cmake -S "$SHADERC_SRC_DIR" -B "$BUILD_DIR" "${CMAKE_GENERATOR[@]}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON \
    -DSPIRV_SKIP_EXECUTABLES=ON -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF \
    -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_TESTS=OFF \
    -DCMAKE_C_FLAGS="$FLAGS" -DCMAKE_CXX_FLAGS="$FLAGS" >"$TMP_DIR/configure.log" 2>&1 || { tail -40 "$TMP_DIR/configure.log"; exit 1; }
log "Building shaderc_combined"
cmake --build "$BUILD_DIR" --target shaderc_combined -j"$(nproc)"

# shaderc_combined less SPIRV-Tools and SPIRV-Tools-opt: shaderc, shaderc_util, glslang and glslang's SPIR-V backend
# (its libSPIRV.a, not SPIRV-Tools), merged with an MRI script.
PARTS=(libshaderc/libshaderc.a libshaderc_util/libshaderc_util.a third_party/glslang/glslang/libglslang.a
    third_party/glslang/SPIRV/libSPIRV.a)
MRI="$TMP_DIR/libshaderc.mri"
echo "create $TMP_DIR/libshaderc.a" > "$MRI"
for part in "${PARTS[@]}"; do
    [ -f "$BUILD_DIR/$part" ] || { echo "ERROR: $part was not built" >&2; exit 1; }
    echo "addlib $BUILD_DIR/$part" >> "$MRI"
done
printf 'save\nend\n' >> "$MRI"
emar -M < "$MRI"
NM="$(dirname "$(command -v emcc)")/../bin/llvm-nm"
[ -x "$NM" ] || NM=llvm-nm
SPV_DEFS="$("$NM" --defined-only --extern-only "$TMP_DIR/libshaderc.a" 2>/dev/null | awk 'NF==3 && ($3 ~ /^spv[A-Z]/ || $3 ~ /^_ZN8spvtools/)' | wc -l)"
if [ "$SPV_DEFS" != 0 ]; then
    echo "ERROR: libshaderc.a defines $SPV_DEFS SPIRV-Tools symbols; shaderc_combined has a part this script does not know" >&2
    exit 1
fi
mkdir -p "$OUTPUT_DIR"
cp "$TMP_DIR/libshaderc.a" "$OUTPUT_DIR/libshaderc.a"
log "libshaderc.a: $(du -h "$OUTPUT_DIR/libshaderc.a" | cut -f1), $("$NM" --defined-only --extern-only "$OUTPUT_DIR/libshaderc.a" 2>/dev/null | grep -c ' T shaderc_') shaderc_* functions, SPIRV-Tools $SPIRV_TOOLS_REV from libwink_tint.a"
