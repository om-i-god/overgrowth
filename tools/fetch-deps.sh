#!/bin/sh
# Fetch build-time headers for the OBS plugin into deps/ (not committed).
# OBS_VERSION should match the OBS you run (OBS.app > About).
set -e
cd "$(dirname "$0")/.."
OBS_VERSION="${OBS_VERSION:-33.0.1}"
mkdir -p deps
if [ ! -d deps/obs-studio ]; then
  git clone -q --depth 1 --branch "$OBS_VERSION" --filter=blob:none --sparse https://github.com/obsproject/obs-studio.git deps/obs-studio
  git -C deps/obs-studio sparse-checkout set libobs cmake deps/w32-pthreads
fi
[ -d deps/simde ] || git clone -q --depth 1 --branch v0.8.2 https://github.com/simd-everywhere/simde.git deps/simde
# pthread.h for Windows (libobs's util/threading.h includes it; OBS ships w32-pthreads.dll)
if [ ! -f deps/obs-studio/deps/w32-pthreads/pthread.h ]; then
  if ! git -C deps/obs-studio sparse-checkout add deps/w32-pthreads; then
    echo "error: could not add deps/w32-pthreads to deps/obs-studio (delete deps/obs-studio and rerun)" >&2
    exit 1
  fi
fi
if [ ! -f deps/obs-studio/libobs/obs-module.h ]; then
  echo "error: deps/obs-studio lacks libobs/obs-module.h (delete deps/obs-studio and rerun)" >&2
  exit 1
fi
echo "deps ready (obs-studio $OBS_VERSION headers + simde)"
