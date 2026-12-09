#!/usr/bin/env bash
# build-spirv-cross.sh - builds SPIRV-Cross for WASM with its C API and every backend, as one archive: the libspirv-cross
# that LWJGL's org.lwjgl.util.spvc binds through function pointers (no JNI of its own). Minecraft 26.2 loads it once a
# Vulkan loader is there; 26.3 always (renderpearl reflects every shader with it, and its OpenGL backend turns SPIR-V
# back into GLSL).
#
# Outputs in out/<variant>/:
#   libspirv-cross.a     spirv-cross-c, -core, -glsl, -hlsl, -msl, -cpp, -reflect, -util
#
#   build-spirv-cross.sh [--variant=mt|st] [--ref=<tag>] [--output-dir=<dir>] [--tmp-dir=<dir>] [--keep-tmp]
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SPVC_REPO="${SPVC_REPO:-https://github.com/KhronosGroup/SPIRV-Cross.git}"
SPVC_REF="${SPVC_REF:-vulkan-sdk-1.4.363.0}"
SPVC_SRC_DIR="${SPVC_DIR:-$SCRIPT_DIR/spirv-cross}"
VARIANT="${VARIANT:-mt}"
OUTPUT_DIR="${OUTPUT_DIR:-}"
KEEP_TMP=false
TMP_DIR=""

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --ref=*) SPVC_REF="${arg#*=}" ;;
        --output-dir=*) OUTPUT_DIR="${arg#*=}" ;;
        --tmp-dir=*) TMP_DIR="${arg#*=}" ;;
        --keep-tmp) KEEP_TMP=true ;;
        -h|--help) sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "ERROR: unknown argument '$arg'" >&2; exit 1 ;;
    esac
done
case "$VARIANT" in
    mt) THREAD_FLAGS="-pthread" ;;
    st) THREAD_FLAGS="" ;;
    *) echo "ERROR: --variant must be mt or st" >&2; exit 1 ;;
esac
OUTPUT_DIR="${OUTPUT_DIR:-$SCRIPT_DIR/out/$VARIANT}"

log() { echo "[build-spirv-cross/$VARIANT] $*"; }
for c in git emcmake cmake emcc emar; do
    command -v "$c" >/dev/null 2>&1 || { echo "ERROR: required command '$c' not found" >&2; exit 1; }
done
CMAKE_GENERATOR=()
command -v ninja >/dev/null 2>&1 && CMAKE_GENERATOR=(-GNinja)

if [ ! -d "$SPVC_SRC_DIR/.git" ]; then
    log "Cloning SPIRV-Cross @ $SPVC_REF"
    git clone --depth 1 --branch "$SPVC_REF" "$SPVC_REPO" "$SPVC_SRC_DIR"
else
    log "SPIRV-Cross source already present, using the working checkout."
fi
CHECKOUT_REF="$(git -C "$SPVC_SRC_DIR" describe --tags --exact-match HEAD 2>/dev/null || git -C "$SPVC_SRC_DIR" rev-parse --short HEAD)"
if [ "$CHECKOUT_REF" != "$SPVC_REF" ]; then
    echo "ERROR: the SPIRV-Cross checkout is at '$CHECKOUT_REF', not '$SPVC_REF'" >&2
    exit 1
fi

if [ -n "$TMP_DIR" ]; then
    mkdir -p "$TMP_DIR"
else
    mkdir -p "$SCRIPT_DIR/.cache"
    TMP_DIR="$(mktemp -d "$SCRIPT_DIR/.cache/spirv-cross-build-${VARIANT}.XXXXXX")"
fi
cleanup() { if [ "$KEEP_TMP" = true ]; then log "Keeping $TMP_DIR"; else rm -rf "$TMP_DIR"; fi; }
trap cleanup EXIT
BUILD_DIR="$TMP_DIR/build"

# SPIRV-Cross reports errors by throwing, and its C API catches them: real exceptions, in the exnref encoding every
# native the app links uses (emscripten 6 picks it when compiling; V8 refuses a module that mixes the two).
FLAGS="$THREAD_FLAGS -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=0"
log "Configuring SPIRV-Cross ($FLAGS)"
emcmake cmake -S "$SPVC_SRC_DIR" -B "$BUILD_DIR" "${CMAKE_GENERATOR[@]}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSPIRV_CROSS_STATIC=ON -DSPIRV_CROSS_SHARED=OFF -DSPIRV_CROSS_CLI=OFF -DSPIRV_CROSS_ENABLE_TESTS=OFF \
    -DSPIRV_CROSS_ENABLE_C_API=ON -DSPIRV_CROSS_SKIP_INSTALL=ON \
    -DCMAKE_C_FLAGS="$FLAGS" -DCMAKE_CXX_FLAGS="$FLAGS" >"$TMP_DIR/configure.log" 2>&1 || { tail -40 "$TMP_DIR/configure.log"; exit 1; }
log "Building"
cmake --build "$BUILD_DIR" -j"$(nproc)"

# One archive from the static libraries' objects (their object names do not collide)
mkdir -p "$TMP_DIR/objs" "$OUTPUT_DIR"
for a in "$BUILD_DIR"/libspirv-cross-*.a; do
    (cd "$TMP_DIR/objs" && emar x "$a")
done
rm -f "$OUTPUT_DIR/libspirv-cross.a"
emar rcs "$OUTPUT_DIR/libspirv-cross.a" "$TMP_DIR"/objs/*.o
NM="$(dirname "$(command -v emcc)")/../bin/llvm-nm"
[ -x "$NM" ] || NM=llvm-nm
log "libspirv-cross.a: $(du -h "$OUTPUT_DIR/libspirv-cross.a" | cut -f1), $("$NM" --defined-only --extern-only "$OUTPUT_DIR/libspirv-cross.a" 2>/dev/null | grep -c ' T spvc_') spvc_* functions"
