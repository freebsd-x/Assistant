#!/bin/sh
# Put the built app into a clean bundle and install it for you (xpkg), or pack
# it for others:   ./bundle.sh          install (~/.local/share/freebsdx/apps)
#                  ./bundle.sh pack     write an .xpkg instead
set -eu
cd "$(dirname "$0")"
[ -x build/assistant ] || { echo "build it first: meson setup build && ninja -C build" >&2; exit 1; }
stage=build/stage/Assistant.xapp
rm -rf build/stage
mkdir -p "$stage/bin"
cp manifest.json LICENSE "$stage/"
cp -R Resources "$stage/"
cp build/assistant "$stage/bin/assistant"
if [ "${1:-}" = pack ]; then
    xpkg pack "$stage"
else
    xpkg install "$stage"
fi
