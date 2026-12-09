#!/usr/bin/env bash
# gen-patch.sh - writes a checkout's local changes (tracked edits and new files) as a patch the build scripts apply.
#
#   gen-patch.sh <repo-dir> <output.patch> [pathspec-excludes...]
#
#   gen-patch.sh sdl sdl.patch
#   gen-patch.sh glfw glfw.patch
#   gen-patch.sh lwjgl lwjgl2.patch ':(glob,exclude)src/generated/**'
set -euo pipefail

if [ $# -lt 2 ]; then
    sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
fi
REPO_DIR="$1"
OUTPUT_FILE="$2"
shift 2
if [ ! -d "$REPO_DIR/.git" ]; then
    echo "ERROR: not a git checkout: $REPO_DIR" >&2
    exit 1
fi
PATHSPECS=(. "$@")
TMP_PATCH="$(mktemp "${TMPDIR:-/tmp}/gen-patch.XXXXXX")"
trap 'rm -f "$TMP_PATCH"' EXIT

git -C "$REPO_DIR" diff -- "${PATHSPECS[@]}" > "$TMP_PATCH"
while IFS= read -r file_path; do
    [ -n "$file_path" ] || continue
    status=0
    (cd "$REPO_DIR" && git diff --no-index -- /dev/null "$file_path") >> "$TMP_PATCH" || status=$?
    if [ "$status" -gt 1 ]; then
        exit "$status"
    fi
done < <(git -C "$REPO_DIR" ls-files --others --exclude-standard -- "${PATHSPECS[@]}")

mkdir -p "$(dirname "$OUTPUT_FILE")"
mv "$TMP_PATCH" "$OUTPUT_FILE"
trap - EXIT
echo "[gen-patch] $REPO_DIR -> $OUTPUT_FILE ($(grep -c '^diff --git' "$OUTPUT_FILE") files)"
