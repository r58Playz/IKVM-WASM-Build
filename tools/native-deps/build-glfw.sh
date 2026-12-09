#!/usr/bin/env bash
# build-glfw.sh - builds GLFW for WASM on SDL3: upstream GLFW with ikvm-wasm's SDL3 platform (glfw.patch), so
# LWJGL 3's GLFW binding runs on the same patched SDL3 (and mesa-wink GL/Vulkan) as everything else.
#
# Outputs in out/<variant>/:
#   libglfw3.a      GLFW, SDL3 platform only (reports GLFW_PLATFORM_SDL3 = 0x60006, the emscripten port's value)
#   glfw-include/   GLFW's public headers (with LWJGL's IME API and fork constants)
#
# Needs out/<variant>/SDL3-include from build-sdl.sh (run it first, or pass --build-sdl).
#
#   build-glfw.sh [--variant=mt|st] [--glfw-ref=<commit>] [--output-dir=<dir>] [--build-sdl] [--keep-tmp]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
GLFW_REPO="${GLFW_REPO:-https://github.com/glfw/glfw.git}"
# The GLFW commit the patch is written against (3.6 development).
GLFW_REF="${GLFW_REF:-92dcf4ce}"
GLFW_PATCH="${GLFW_PATCH:-$SCRIPT_DIR/glfw.patch}"
GLFW_SRC_DIR="${GLFW_DIR:-$SCRIPT_DIR/glfw}"
VARIANT="${VARIANT:-mt}"
OUTPUT_DIR="${OUTPUT_DIR:-}"
BUILD_SDL=false
KEEP_TMP=false
TMP_DIR=""

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --glfw-ref=*) GLFW_REF="${arg#*=}" ;;
        --output-dir=*) OUTPUT_DIR="${arg#*=}" ;;
        --tmp-dir=*) TMP_DIR="${arg#*=}" ;;
        --build-sdl) BUILD_SDL=true ;;
        --keep-tmp) KEEP_TMP=true ;;
        -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "ERROR: unknown argument '$arg'" >&2; exit 1 ;;
    esac
done
case "$VARIANT" in
    mt) PTHREAD_FLAG=-pthread ;;
    st) PTHREAD_FLAG= ;;
    *) echo "ERROR: --variant must be mt or st" >&2; exit 1 ;;
esac
OUTPUT_DIR="${OUTPUT_DIR:-$SCRIPT_DIR/out/$VARIANT}"

log() { echo "[build-glfw/$VARIANT] $*"; }
for c in git emcmake cmake emcc; do
    command -v "$c" >/dev/null 2>&1 || { echo "ERROR: required command '$c' not found" >&2; exit 1; }
done
CMAKE_GENERATOR=()
command -v ninja >/dev/null 2>&1 && CMAKE_GENERATOR=(-GNinja)

apply_patch_once() {
    local repo_dir="$1" patch_file="$2"
    if git -C "$repo_dir" apply --check "$patch_file" >/dev/null 2>&1; then
        log "Applying $(basename "$patch_file")"
        git -C "$repo_dir" apply "$patch_file"
    elif git -C "$repo_dir" apply --reverse --check "$patch_file" >/dev/null 2>&1; then
        log "$(basename "$patch_file") already applied, skipping."
    else
        echo "ERROR: $(basename "$patch_file") cannot be applied cleanly in $repo_dir" >&2
        exit 1
    fi
}

if [ "$BUILD_SDL" = true ]; then
    VARIANT="$VARIANT" OUTPUT_DIR="$OUTPUT_DIR" bash "$SCRIPT_DIR/build-sdl.sh"
fi
SDL_INCLUDE="$OUTPUT_DIR/SDL3-include"
if [ ! -f "$SDL_INCLUDE/SDL3/SDL.h" ]; then
    echo "ERROR: no SDL3 headers at $SDL_INCLUDE: run build-sdl.sh --variant=$VARIANT first" >&2
    exit 1
fi

if [ ! -d "$GLFW_SRC_DIR/.git" ]; then
    log "Cloning GLFW @ $GLFW_REF"
    git clone "$GLFW_REPO" "$GLFW_SRC_DIR"
    git -C "$GLFW_SRC_DIR" checkout --detach "$GLFW_REF"
else
    log "GLFW source already present, using the working checkout."
fi
HEAD_REF="$(git -C "$GLFW_SRC_DIR" rev-parse HEAD)"
case "$HEAD_REF" in
    "$GLFW_REF"*) ;;
    *) echo "ERROR: the GLFW checkout is at ${HEAD_REF:0:12}, not $GLFW_REF" >&2; exit 1 ;;
esac
if [ -f "$GLFW_PATCH" ]; then
    apply_patch_once "$GLFW_SRC_DIR" "$GLFW_PATCH"
fi

if [ -n "$TMP_DIR" ]; then
    mkdir -p "$TMP_DIR"
else
    TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ikvm-glfw-build-${VARIANT}.XXXXXX")"
fi
cleanup() { if [ "$KEEP_TMP" = true ]; then log "Keeping $TMP_DIR"; else rm -rf "$TMP_DIR"; fi; }
trap cleanup EXIT
BUILD_DIR="$TMP_DIR/glfw-build"

log "Configuring GLFW (SDL3 platform, SDL headers $SDL_INCLUDE)"
emcmake cmake -S "$GLFW_SRC_DIR" -B "$BUILD_DIR" "${CMAKE_GENERATOR[@]}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF -DGLFW_BUILD_EXAMPLES=OFF -DGLFW_BUILD_TESTS=OFF -DGLFW_BUILD_DOCS=OFF \
    -DGLFW_INSTALL=OFF \
    -DGLFW_BUILD_X11=OFF -DGLFW_BUILD_WAYLAND=OFF -DGLFW_BUILD_SDL3=ON \
    -DGLFW_SDL3_INCLUDE_DIR="$SDL_INCLUDE" \
    -DCMAKE_C_FLAGS="$PTHREAD_FLAG -fwasm-exceptions -sSUPPORT_LONGJMP=wasm" >"$TMP_DIR/configure.log" || { cat "$TMP_DIR/configure.log"; exit 1; }
log "Building"
cmake --build "$BUILD_DIR" -j"$(nproc)"

ARCHIVE="$(find "$BUILD_DIR" -name libglfw3.a -print -quit)"
[ -n "$ARCHIVE" ] || { echo "ERROR: libglfw3.a not built" >&2; exit 1; }

mkdir -p "$OUTPUT_DIR"
rm -rf "$OUTPUT_DIR/libglfw3.a" "$OUTPUT_DIR/glfw-include" "$OUTPUT_DIR/lib_emscripten_glfw3.js"
cp "$ARCHIVE" "$OUTPUT_DIR/libglfw3.a"
mkdir -p "$OUTPUT_DIR/glfw-include"
cp -r "$GLFW_SRC_DIR/include/GLFW" "$OUTPUT_DIR/glfw-include/"
log "Artifacts written to $OUTPUT_DIR"
ls -lh "$OUTPUT_DIR/libglfw3.a"
