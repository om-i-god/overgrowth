#!/bin/sh
# Build Overgrowth and install it for the current user (macOS).
# Restart OBS afterwards (Cmd+Q, then reopen), then: Sources > + > Overgrowth.
set -e
cd "$(dirname "$0")/.."
{ [ -d deps/obs-studio ] && [ -d deps/simde ]; } || sh tools/fetch-deps.sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DOVERGROWTH_BUILD_PLUGIN=ON >/dev/null
cmake --build build -j2 --target overgrowth
# the bundle copies data files but never removes ones deleted from data/
rsync -a --delete data/ build/overgrowth.plugin/Contents/Resources/
DEST="$HOME/Library/Application Support/obs-studio/plugins"
mkdir -p "$DEST"
rm -rf "$DEST/overgrowth.plugin"
cp -R build/overgrowth.plugin "$DEST/"
codesign --force --deep --sign - "$DEST/overgrowth.plugin" >/dev/null 2>&1 || true
echo "installed -> $DEST/overgrowth.plugin  (restart OBS, then Sources > + > Overgrowth)"
