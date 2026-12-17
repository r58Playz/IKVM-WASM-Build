#!/usr/bin/env bash
# install-graphics.sh - stages the locally built graphics stack (SDL3, GLFW on SDL3, mesa-wink) into a consumer
# project's statics/, under the names its Makefile downloads the release assets as:
#
#   out/<variant>/libSDL3.a          -> statics/SDL3.a
#   out/<variant>/libglfw3.a         -> statics/libglfw3.a        (GLFW on SDL3)
#   out/<variant>/libwink.a          -> statics/libwink.a
#   out/<variant>/libwink_webgpu.a   -> statics/libwink_webgpu.a
#   out/<variant>/libwink_tint.a     -> statics/libwink_tint.a
#   out/<variant>/wink-js/NN-*.js    -> statics/wink-js/          (numbered: the link passes them in that order)
#
# Build them first: build-wink.sh, build-sdl.sh --skip-wink-build, build-glfw.sh.
#
# Usage: install-graphics.sh [--variant=mt|st] [--dest=<consumer-repo-root>]
#   --variant   which out/ variant to copy (default: mt)
#   --dest      consumer project root that contains statics/ (default: ../../../ikvmcraft)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"

VARIANT="mt"
DEST=""

usage() {
    sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'
}

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --dest=*) DEST="${arg#*=}" ;;
        -h|--help) usage; exit 0 ;;
        *) echo "ERROR: unknown argument '$arg'" >&2; usage; exit 1 ;;
    esac
done

case "$VARIANT" in
    mt|st) ;;
    *) echo "ERROR: --variant must be mt or st (got '$VARIANT')" >&2; exit 1 ;;
esac

DEST="${DEST:-$SCRIPT_DIR/../../../ikvmcraft}"
SRC="$SCRIPT_DIR/out/$VARIANT"
STATICS="$DEST/statics"

if [ ! -d "$STATICS" ]; then
    echo "ERROR: consumer statics dir not found: $STATICS" >&2
    echo "       check --dest, or run 'make statics' in the consumer first." >&2
    exit 1
fi

# <file in out/<variant>>:<name in statics/>
FILES=(
    libSDL3.a:SDL3.a
    libglfw3.a:libglfw3.a
    libwink.a:libwink.a
    libwink_webgpu.a:libwink_webgpu.a
    libwink_tint.a:libwink_tint.a
)

for f in "${FILES[@]}"; do
    if [ ! -f "$SRC/${f%%:*}" ]; then
        echo "ERROR: expected artifact missing: $SRC/${f%%:*}" >&2
        echo "       build it: build-wink.sh, build-sdl.sh --skip-wink-build, build-glfw.sh (--variant=$VARIANT)." >&2
        exit 1
    fi
done
if ! ls "$SRC"/wink-js/*.js >/dev/null 2>&1; then
    echo "ERROR: no wink JS libraries in $SRC/wink-js; run build-wink.sh --variant=$VARIANT" >&2
    exit 1
fi

echo "Staging SDL3 + GLFW + wink ($VARIANT): $SRC -> $STATICS"
for f in "${FILES[@]}"; do
    cp -v "$SRC/${f%%:*}" "$STATICS/${f#*:}"
done
rm -rf "$STATICS/wink-js"
cp -rv "$SRC/wink-js" "$STATICS/wink-js"

echo
echo "Done. If the archives' exported symbols changed, regenerate the consumer's statics.c (gen-static-libs.py)"
echo "against them before linking."
