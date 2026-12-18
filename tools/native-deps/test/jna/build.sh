#!/usr/bin/env bash
# Builds jnatest.jar (src/JnaTest.java) against build-jna.sh's jna.jar. The jar does not contain JNA: in ikvmcraft the
# ikvmc_jna bundle supplies it. Copy it to ikvmcraft/frontend/public/ and open the client with ?bench&jar=jnatest.jar.
#
#   build.sh [--variant=mt|st] [--jna-jar=PATH] [--host]
#
# --host also runs it on this machine's JVM with that jna.jar, on upstream JNA's jnidispatch for this platform (from
# Maven Central): the Java-side patches (compat members, legacy field order) without the wasm parts.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NATIVE_DEPS="$(cd "$HERE/../.." && pwd)"
VARIANT=mt
JNA_JAR=""
HOST=0
UPSTREAM_VERSION=5.19.1

for arg in "$@"; do
    case "$arg" in
        --variant=*) VARIANT="${arg#*=}" ;;
        --jna-jar=*) JNA_JAR="${arg#*=}" ;;
        --host) HOST=1 ;;
        -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
        *) echo "unknown argument: $arg" >&2; exit 2 ;;
    esac
done
JNA_JAR="${JNA_JAR:-$NATIVE_DEPS/out/$VARIANT/jna.jar}"
[ -f "$JNA_JAR" ] || { echo "no jna.jar at $JNA_JAR (run build-jna.sh --variant=$VARIANT)" >&2; exit 1; }

BUILD="$HERE/build"
rm -rf "$BUILD/classes"
mkdir -p "$BUILD/classes"
if javac --release 8 -version >/dev/null 2>&1; then
    RELEASE=(--release 8)
else
    RELEASE=(-source 8 -target 8)
fi
javac "${RELEASE[@]}" -Xlint:-options -cp "$JNA_JAR" -d "$BUILD/classes" "$HERE/src/JnaTest.java"
printf 'Main-Class: JnaTest\n' > "$BUILD/manifest.txt"
jar cfm "$BUILD/jnatest.jar" "$BUILD/manifest.txt" -C "$BUILD/classes" .
echo "built $BUILD/jnatest.jar"

if [ "$HOST" = 1 ]; then
    # JNA's resource prefix for this machine, e.g. linux-x86-64, linux-aarch64
    case "$(uname -m)" in
        x86_64) PREFIX=linux-x86-64 ;;
        aarch64|arm64) PREFIX=linux-aarch64 ;;
        *) echo "no upstream jnidispatch prefix known for $(uname -m)" >&2; exit 1 ;;
    esac
    UPSTREAM="$BUILD/jna-$UPSTREAM_VERSION.jar"
    if [ ! -f "$UPSTREAM" ]; then
        curl -fsSL "https://repo1.maven.org/maven2/net/java/dev/jna/jna/$UPSTREAM_VERSION/jna-$UPSTREAM_VERSION.jar" -o "$UPSTREAM.tmp"
        mv "$UPSTREAM.tmp" "$UPSTREAM"
    fi
    rm -rf "$BUILD/host-native"
    mkdir -p "$BUILD/host-native"
    unzip -q -j -o "$UPSTREAM" "com/sun/jna/$PREFIX/libjnidispatch.so" -d "$BUILD/host-native"
    java -Djna.boot.library.path="$BUILD/host-native" -Djna.nounpack=true -Djna.nosys=true \
        -cp "$JNA_JAR:$BUILD/jnatest.jar" JnaTest
fi
