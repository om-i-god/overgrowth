# Overgrowth

Overgrowth is a self-generating nature-portal source for OBS. It flies you forward, forever, through a
tunnel of living growth (frost, lichen, roots, water, grass, leaves, ferns, bark and flowers) drawn
entirely on the GPU. Each layer of the tunnel grows open from its rim as it approaches, the previous
frame feeds back into the next, and light pours in from the far end. It needs no input video: add the
source, pick a look, and point it at an audio source so the music steers the flight.

![The twelve looks at their defaults](docs/looks.jpg)

*The twelve looks, left to right and top to bottom, in the order below.*

## The looks

| Look | What grows |
| --- | --- |
| Frost Hollow | frost feathers and leaf veins in teal and ice, with an ember at the far end |
| Lichen Throat | lichen crust and veins in chartreuse and rust over soot |
| Root Choir | mycelium and veins in oxblood and bone, lit amber |
| Tide Glass | ripples and erosion channels in ultramarine and foam, with a coral light |
| Tall Grass | grass blades and moss at dusk, against a low sun |
| Canopy Light | leaf clusters and boughs backlit by the sun |
| Fern Hollow | fern fronds and moss in emerald, under a pale light |
| Old Growth | a hollow trunk of bark, moss and lichen, with tree-ring slices |
| Wildflower Meadow | grass full of cream and gold wildflower heads |
| Poppy Fall | poppy petals and stamens in deep and poppy red |
| Iris Throat | violet iris petal walls with yellow stamens |
| Bluebonnet Field | bluebonnet spikes, blue and periwinkle on night blue |

## Controls

Open the source's **Properties**:

- **Look**: the look the portal grows. A change never cuts: the new look overgrows every layer in place,
  nearest layers first, while the flight carries on at the same speed.
- **Transition (s)**: how long a look change takes, from about 2 s (fast) to 8 s (gentle). A change asked
  for during a transition starts as soon as the current one finishes; the latest request wins.
- **Auto-cycle (minutes)**: change to a random look every N minutes, never the same one twice in a row.
  0 is off.
- **Speed**: the base flight speed.
- **Music amount**: how much the music pushes the flight, sways the growth and lifts the light (0 to 100 %).
- **Hold**: keeps the flight at its slow idle pace whatever the music does. The flight keeps moving.
- **Resolution**: 1280 x 720 or 1920 x 1080.
- **Detail**: how finely the flight is drawn before it is scaled to the output. Standard (half size) is the
  lightest on the GPU; High (3/4 size) and Full draw more pixels.

**Hotkeys** (OBS **Settings > Hotkeys**, listed under the source's name): *Overgrowth: next look*,
*Overgrowth: previous look*, and one per look (*Overgrowth: Frost Hollow* and so on), so each song can
map straight to a key. A look chosen by hotkey or auto-cycle shows up in the Look setting too.

## Audio

Under **Audio** in the Properties, **Audio source** names the OBS audio source Overgrowth listens to
(Desktop Audio by default; pick a mic, a line input or any other source in the list, or None). The music
moves the picture only through smooth, eased signals:

- the low end pushes the flight speed, with momentum;
- the mids sway the grass, fronds and leaves and speed up the growth;
- the highs brighten the rim light and the light shafts;
- drum hits briefly lift the light.

In silence the flight settles to a slow idle pace. **Sensitivity** scales the whole input, and **Bass**,
**Mid** and **High** scale each band.

## Install (macOS)

```sh
sh tools/install.sh
```

The script fetches the OBS headers on first run, builds the plugin and copies `overgrowth.plugin` to
`~/Library/Application Support/obs-studio/plugins`. Quit OBS fully (Cmd+Q) and reopen it, then
**Sources > + > Overgrowth**.

## Install (Windows x64)

Download `overgrowth-windows-x64.zip` from the
[latest release](https://github.com/om-i-god/overgrowth/releases/latest), unzip it, and run `install.ps1`
in an administrator PowerShell. With the GitHub CLI that is:

```powershell
gh release download -R om-i-god/overgrowth -p overgrowth-windows-x64.zip
Expand-Archive overgrowth-windows-x64.zip -DestinationPath overgrowth-windows-x64
cd overgrowth-windows-x64
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

It copies `overgrowth\` (the plugin and its effects) into
`C:\ProgramData\obs-studio\plugins\overgrowth`. Restart OBS, then **Sources > + > Overgrowth**. The
build targets OBS 33.

On Windows, Direct3D compiles Overgrowth's main shader the first time an Overgrowth source is created
after installing or updating the plugin; OBS waits for it, which took 8 to 11 s on a GitHub Actions
Windows runner. OBS keeps the compiled shader in its shader cache, so later loads start at once.

## Building

macOS, with OBS installed in `/Applications`:

```sh
tools/fetch-deps.sh
cmake -S . -B build && cmake --build build -j2 && ctest --test-dir build
```

`ctest` runs the core tests and `host`, which loads the plugin into the real libobs headless and checks
it frame by frame: every place, time, season and weather, the grow-in, Drift, far flight and the audio
push (`build/og_host_test`; snapshots land in `build/host`, and `sh tools/contact.sh build/host` tiles
the places into a contact sheet). `sh tools/parity.sh` compares the plugin with the reference mockup
in headless Chrome and writes a side-by-side sheet to `out/parity.png`. The core alone
builds without OBS: `cmake -S . -B build -DOVERGROWTH_BUILD_PLUGIN=OFF`.

Windows (MSVC, from a Developer PowerShell): `tools/fetch-deps.sh` for the headers, then make import
libraries from an installed OBS and point CMake at them:

```powershell
tools/make-obs-lib.ps1 -Dll "C:\Program Files\obs-studio\bin\64bit\obs.dll" -Out deps\obs.lib
tools/make-obs-lib.ps1 -Dll "C:\Program Files\obs-studio\bin\64bit\w32-pthreads.dll" -Out deps\w32-pthreads.lib -Library w32-pthreads
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DOBS_LIB="$PWD\deps\obs.lib" -DPTHREADS_LIB="$PWD\deps\w32-pthreads.lib"
cmake --build build --config Release
```

The plugin is staged in `build\stage\overgrowth`, ready for `tools\install.ps1`. GitHub Actions
(`.github/workflows/build.yml`) does the same on every push, runs the host test under D3D11 on a
software GPU, and attaches `overgrowth-windows-x64.zip` to the release for each `v*` tag.
