#!/usr/bin/env bash
# build-sdl.sh - builds SDL3 for WASM with ikvm-wasm's patch (sdl.patch): GL and Vulkan on mesa-wink instead of
# WebGL, and every browser event delivered without the calling thread returning to the JavaScript event loop (the
# game thread never does). openal-soft's SDL3 audio backend links against the same archive.
#
# Outputs in out/<variant>/:
#   libSDL3.a        SDL3, emscripten video/audio/joystick, wink GL + Vulkan
#   SDL3-include/    SDL3's public headers
# (plus wink's archives, JS libraries and header, staged by build-wink.sh, which this runs first)
#
# The patch is downstream only: SDL does not take AI-assisted contributions upstream.
#
#   build-sdl.sh [--variant=mt|st] [--sdl-ref=<tag>] [--output-dir=<dir>] [--skip-wink-build] [--keep-tmp]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SDL_REPO="${SDL_REPO:-https://github.com/libsdl-org/SDL.git}"
# The SDL 3.4 release the patch is written against. LWJGL 3.4.2's org.lwjgl.sdl targets 3.4.12.
SDL_REF="${SDL_REF:-release-3.4.20}"
SDL_PATCH="${SDL_PATCH:-$SCRIPT_DIR/sdl.patch}"
SDL_SRC_DIR="${SDL_DIR:-$SCRIPT_DIR/sdl}"
VARIANT="${VARIANT:-mt}"
OUTPUT_DIR="${OUTPUT_DIR:-}"
KEEP_TMP=false
TMP_DIR=""
WINK_ARGS=()

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --sdl-ref=*) SDL_REF="${arg#*=}" ;;
        --output-dir=*) OUTPUT_DIR="${arg#*=}" ;;
        --tmp-dir=*) TMP_DIR="${arg#*=}" ;;
        --skip-wink-build) WINK_ARGS+=(--skip-build) ;;
        --keep-tmp) KEEP_TMP=true ;;
        -h|--help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "ERROR: unknown argument '$arg'" >&2; exit 1 ;;
    esac
done
case "$VARIANT" in
    mt) PTHREADS=ON ;;
    st) PTHREADS=OFF ;;
    *) echo "ERROR: --variant must be mt or st" >&2; exit 1 ;;
esac
OUTPUT_DIR="${OUTPUT_DIR:-$SCRIPT_DIR/out/$VARIANT}"

log() { echo "[build-sdl/$VARIANT] $*"; }
for c in git emcmake cmake emcc python3; do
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

# wink first: SDL compiles against its header.
VARIANT="$VARIANT" OUTPUT_DIR="$OUTPUT_DIR" bash "$SCRIPT_DIR/build-wink.sh" ${WINK_ARGS[@]+"${WINK_ARGS[@]}"}
WINK_INCLUDE="$OUTPUT_DIR/wink-include"

if [ ! -d "$SDL_SRC_DIR/.git" ]; then
    log "Cloning SDL @ $SDL_REF"
    git clone --depth 1 --branch "$SDL_REF" "$SDL_REPO" "$SDL_SRC_DIR"
else
    log "SDL source already present, using the working checkout."
fi
CHECKOUT_REF="$(git -C "$SDL_SRC_DIR" describe --tags --exact-match HEAD 2>/dev/null || git -C "$SDL_SRC_DIR" rev-parse --short HEAD)"
if [ "$CHECKOUT_REF" != "$SDL_REF" ]; then
    echo "ERROR: the SDL checkout is at '$CHECKOUT_REF', not '$SDL_REF' (git -C $SDL_SRC_DIR checkout $SDL_REF)" >&2
    exit 1
fi
if [ -f "$SDL_PATCH" ]; then
    apply_patch_once "$SDL_SRC_DIR" "$SDL_PATCH"
fi

if [ -n "$TMP_DIR" ]; then
    mkdir -p "$TMP_DIR"
else
    TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ikvm-sdl-build-${VARIANT}.XXXXXX")"
fi
cleanup() { if [ "$KEEP_TMP" = true ]; then log "Keeping $TMP_DIR"; else rm -rf "$TMP_DIR"; fi; }
trap cleanup EXIT
BUILD_DIR="$TMP_DIR/sdl-build"

log "Configuring SDL (pthreads $PTHREADS, wink $WINK_INCLUDE)"
# SDL_PTHREADS must be on with threads: off, SDL's mutexes are no-ops. No WebGL (SDL_OPENGLES), no SDL_GPU, camera,
# sensors or power: wink provides GL and Vulkan, and nothing else here needs them.
emcmake cmake -S "$SDL_SRC_DIR" -B "$BUILD_DIR" "${CMAKE_GENERATOR[@]}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL=OFF \
    -DSDL_PTHREADS="$PTHREADS" \
    -DSDL_OPENGLES=OFF -DSDL_GPU=OFF -DSDL_RENDER_GPU=OFF \
    -DSDL_CAMERA=OFF -DSDL_SENSOR=OFF -DSDL_POWER=OFF \
    -DSDL_EMSCRIPTEN_WINK_INCLUDE_DIR="$WINK_INCLUDE" \
    -DCMAKE_C_FLAGS="-fwasm-exceptions -sSUPPORT_LONGJMP=wasm" >"$TMP_DIR/configure.log" || { cat "$TMP_DIR/configure.log"; exit 1; }
log "Building"
cmake --build "$BUILD_DIR" -j"$(nproc)"

ARCHIVE="$BUILD_DIR/libSDL3.a"
[ -f "$ARCHIVE" ] || { echo "ERROR: $ARCHIVE not built" >&2; exit 1; }

# No WebGL in the archive (it would bring emscripten's own gl* symbols), and the exports the stack relies on.
NM="$(dirname "$(command -v emcc)")/../bin/llvm-nm"
[ -x "$NM" ] || NM="$(command -v llvm-nm || true)"
if [ -n "$NM" ]; then
    "$NM" "$ARCHIVE" 2>/dev/null > "$TMP_DIR/symbols.txt" || true
    if grep -qE ' U emscripten_webgl_' "$TMP_DIR/symbols.txt"; then
        echo "ERROR: libSDL3.a still references emscripten_webgl_*" >&2
        exit 1
    fi
    for sym in SDL_Emscripten_GetFrameCount glXGetProcAddress eglGetProcAddress vkGetInstanceProcAddr SDL_WaitEventTimeoutNS; do
        if ! grep -qE " T $sym\$" "$TMP_DIR/symbols.txt"; then
            echo "ERROR: libSDL3.a does not define $sym" >&2
            exit 1
        fi
    done
fi

mkdir -p "$OUTPUT_DIR"
rm -rf "$OUTPUT_DIR/libSDL3.a" "$OUTPUT_DIR/SDL3-include"
cp "$ARCHIVE" "$OUTPUT_DIR/libSDL3.a"
mkdir -p "$OUTPUT_DIR/SDL3-include"
cp -r "$SDL_SRC_DIR/include/SDL3" "$OUTPUT_DIR/SDL3-include/"
log "Artifacts written to $OUTPUT_DIR"
ls -lh "$OUTPUT_DIR/libSDL3.a"
