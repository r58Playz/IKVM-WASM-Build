#!/usr/bin/env bash
# build.sh - links mcsim against the patched SDL3 (and GLFW-on-SDL3, when built) and mesa-wink, with the flags
# ikvmcraft's .NET link uses, into out/<variant>/.
#
#   build.sh [--variant=mt] [--sdl=<libSDL3.a>] [--sdl-include=<dir>] [--glfw=<libglfw3.a>] [--glfw-include=<dir>]
#            [--wink=<wink out dir>] [--debug]
#
# Defaults: tools/native-deps/out/<variant>/{libSDL3.a,SDL3-include,libglfw3.a,glfw-include} and
# mesa-wink/build/wink/out/<variant>. Uses the emcc on PATH (source ikvmcraft's statics/emsdk/emsdk_env.sh).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
NATIVE_DEPS="$(cd "$HERE/../.." && pwd)"
VARIANT=mt
SDL_LIB="" SDL_INC="" GLFW_LIB="" GLFW_INC="" WINK="" DEBUG=0
for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --sdl=*) SDL_LIB="${arg#*=}" ;;
        --sdl-include=*) SDL_INC="${arg#*=}" ;;
        --glfw=*) GLFW_LIB="${arg#*=}" ;;
        --glfw-include=*) GLFW_INC="${arg#*=}" ;;
        --wink=*) WINK="${arg#*=}" ;;
        --debug) DEBUG=1 ;;
        -h|--help) sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $arg" >&2; exit 1 ;;
    esac
done
OUT_DEPS="$NATIVE_DEPS/out/$VARIANT"
SDL_LIB="${SDL_LIB:-$OUT_DEPS/libSDL3.a}"
SDL_INC="${SDL_INC:-$OUT_DEPS/SDL3-include}"
GLFW_LIB="${GLFW_LIB:-$OUT_DEPS/libglfw3.a}"
GLFW_INC="${GLFW_INC:-$OUT_DEPS/glfw-include}"
WINK="${WINK:-$NATIVE_DEPS/mesa-wink/build/wink/out/$VARIANT}"
OUT="$HERE/out/$VARIANT"
mkdir -p "$OUT"

sources=("$HERE/mcsim.c" "$HERE/mcsim_gl.c" "$HERE/mcsim_sdl.c")
defs=()
libs=()
if [ -f "$HERE/mcsim_vulkan.c" ]; then
    sources+=("$HERE/mcsim_vulkan.c")
    defs+=(-DMCSIM_HAVE_VULKAN)
fi
if [ -f "$GLFW_LIB" ] && [ -d "$GLFW_INC" ]; then
    sources+=("$HERE/mcsim_glfw.c")
    defs+=(-DMCSIM_HAVE_GLFW -I"$GLFW_INC")
    libs+=("$GLFW_LIB")
else
    echo "build.sh: no GLFW at $GLFW_LIB; building without the glfw mode" >&2
fi
libs+=("$SDL_LIB" "$WINK/lib/libwink.a" "$WINK/lib/libwink_webgpu.a" "$WINK/lib/libwink_tint.a")

opt=(-O2)
if [ "$DEBUG" = 1 ]; then
    opt=(-O1 -g -sASSERTIONS=1)
fi

wink_flags=()
while IFS= read -r line; do wink_flags+=("$line"); done < "$WINK/wink.rsp"

# ikvmcraft's link (loader/IkvmWasm.csproj): WasmFS, small stacks, dlmalloc, OffscreenCanvas support, wasm EH and
# longjmp; plus wink's required flags and JS libraries (wink.rsp).
# Vulkan's headers: SDL's copy of Khronos's.
emcc "${opt[@]}" -pthread -I"$SDL_INC" -I"$NATIVE_DEPS/sdl/src/video/khronos" "${defs[@]}" \
    "${sources[@]}" "${libs[@]}" \
    "${wink_flags[@]}" \
    -sWASMFS -sSTACK_SIZE=1MB -sDEFAULT_PTHREAD_STACK_SIZE=1MB -sMALLOC=dlmalloc -sOFFSCREENCANVAS_SUPPORT \
    -sPTHREAD_POOL_SIZE=4 -sENVIRONMENT=web,worker \
    -sEXPORTED_FUNCTIONS=_main,_mcsim_status,_mcsim_text,_mcsim_clipboard,_SDL_Emscripten_GetFrameCount,_malloc,_free \
    -sEXPORTED_RUNTIME_METHODS=UTF8ToString,ENV \
    --profiling-funcs \
    -o "$OUT/mcsim.js"
cp "$HERE/index.html" "$HERE/harness.js" "$OUT/"
echo "built $OUT/mcsim.js"
