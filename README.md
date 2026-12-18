# Overgrowth

Overgrowth is an OBS source that opens a window onto a living, growing nature scene, drawn entirely on the GPU. Twelve looks (frost, lichen, roots, tide, grass, canopy, fern, old growth, meadow, poppy, iris, bluebonnet) each grow from a pair of procedures, with their own palette, light and feedback, and respond to audio.

## Build

    tools/fetch-deps.sh
    cmake -S . -B build && cmake --build build -j2 && ctest --test-dir build

Core logic only (no OBS headers needed): `cmake -S . -B build -DOVERGROWTH_BUILD_PLUGIN=OFF`.

## Install

Copy the built `overgrowth.plugin` into `~/Library/Application Support/obs-studio/plugins/` (macOS) and restart OBS fully.
