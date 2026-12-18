#!/usr/bin/env bash
# build-wink.sh - builds mesa-wink (Mesa's OpenGL and Vulkan on WebGPU) for one variant and stages its archives and
# JS libraries in out/<variant>/:
#
#   libwink.a libwink_webgpu.a libwink_tint.a   mesa-wink (st/mesa + gex_wgpu + wvk + Tint + emdawnwebgpu's webgpu.cpp);
#                                               libwink_tint.a has the link's SPIRV-Tools, at spirv-tools.env's revision
#   wink-js/NN-<name>.js                        wink's --js-library files, numbered in the order the link passes them
#   wink-include/                               wink.h (for SDL's wink backend)
#
# mesa-wink (https://github.com/MercuryWorkshop/mesa-wink, branch `wink`) is cloned at the pin, or an existing
# checkout ($MESA_WINK_DIR, default tools/native-deps/mesa-wink) is built as it stands, local edits included.
# Exports WINK_OUT for scripts that source it.
#
#   build-wink.sh [--variant=mt|st] [--wink-ref=<ref>] [--output-dir=<dir>]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MESA_WINK_REPO="${MESA_WINK_REPO:-https://github.com/MercuryWorkshop/mesa-wink.git}"
MESA_WINK_REF="${MESA_WINK_REF:-83a665eef4d10496044cdcc35fa69aa0b375e56e}"
WINK_SRC_DIR="${MESA_WINK_DIR:-$SCRIPT_DIR/mesa-wink}"
VARIANT="${VARIANT:-mt}"
OUTPUT_DIR="${OUTPUT_DIR:-}"
SKIP_BUILD="${WINK_SKIP_BUILD:-0}"

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --wink-ref=*) MESA_WINK_REF="${arg#*=}" ;;
        --output-dir=*) OUTPUT_DIR="${arg#*=}" ;;
        --skip-build) SKIP_BUILD=1 ;;
        -h|--help) sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "ERROR: unknown argument '$arg'" >&2; exit 1 ;;
    esac
done
case "$VARIANT" in mt|st) ;; *) echo "ERROR: --variant must be mt or st" >&2; exit 1 ;; esac
OUTPUT_DIR="${OUTPUT_DIR:-$SCRIPT_DIR/out/$VARIANT}"

log() { echo "[build-wink/$VARIANT] $*"; }

if [ ! -e "$WINK_SRC_DIR/.git" ]; then
    log "Cloning mesa-wink @ $MESA_WINK_REF"
    git clone --no-checkout --branch wink "$MESA_WINK_REPO" "$WINK_SRC_DIR"
    git -C "$WINK_SRC_DIR" checkout -B wink "$MESA_WINK_REF"
fi
log "mesa-wink working checkout @ $(git -C "$WINK_SRC_DIR" rev-parse --short=12 HEAD)$( [ -n "$(git -C "$WINK_SRC_DIR" status --porcelain --untracked-files=no)" ] && echo ' (with uncommitted changes)')"

# Tint's SPIRV-Tools is the link's only one (libshaderc.a has none): the revisions in spirv-tools.env, shaderc's.
# shellcheck source=spirv-tools.env
. "$SCRIPT_DIR/spirv-tools.env"
export WINK_SPIRV_TOOLS_REV="$SPIRV_TOOLS_REV" WINK_SPIRV_HEADERS_REV="$SPIRV_HEADERS_REV"

if [ "$SKIP_BUILD" != 1 ]; then
    bash "$WINK_SRC_DIR/wink/build.sh" --variant="$VARIANT"
fi
WINK_OUT="$WINK_SRC_DIR/build/wink/out/$VARIANT"
if [ ! -f "$WINK_OUT/manifest.json" ]; then
    echo "ERROR: no mesa-wink build at $WINK_OUT" >&2
    exit 1
fi
WINK_VARIANT="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("variant",""))' "$WINK_OUT/manifest.json")"
if [ -n "$WINK_VARIANT" ] && [ "$WINK_VARIANT" != "$VARIANT" ]; then
    echo "ERROR: $WINK_OUT is wink's '$WINK_VARIANT' build, not '$VARIANT'" >&2
    exit 1
fi
export WINK_OUT

mkdir -p "$OUTPUT_DIR"
rm -rf "$OUTPUT_DIR"/libwink*.a "$OUTPUT_DIR/wink-js" "$OUTPUT_DIR/wink-include"
for a in libwink.a libwink_webgpu.a libwink_tint.a; do
    cp "$WINK_OUT/lib/$a" "$OUTPUT_DIR/$a"
done
mkdir -p "$OUTPUT_DIR/wink-include"
cp "$WINK_OUT/include/wink.h" "$OUTPUT_DIR/wink-include/"
mkdir -p "$OUTPUT_DIR/wink-js"
python3 - "$WINK_OUT" "$OUTPUT_DIR/wink-js" <<'PY'
import json, os, shutil, sys
out, dest = sys.argv[1], sys.argv[2]
js = (json.load(open(os.path.join(out, "manifest.json"))).get("link") or {}).get("js_libraries")
if not js:
    sys.exit("manifest.json has no link.js_libraries")
for i, rel in enumerate(js):
    shutil.copy(os.path.join(out, rel), os.path.join(dest, "%02d-%s" % (i, os.path.basename(rel))))
PY
log "Staged wink into $OUTPUT_DIR"
