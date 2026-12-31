# Overgrowth

Overgrowth is a self-generating nature-flight source for OBS. It flies you forward, forever, through
pixel-art landscapes: forests, meadows, rivers, deserts, coast and snow, each with its own horizon, sky and
light ahead. Every frame is drawn on the GPU at a low internal resolution through small colour ramps with
ordered dither, then scaled up to the output with crisp square pixels. It needs no input video: add the
source, pick a place, and point it at an audio source so the music steers the flight.

![The eighteen places at day](docs/looks.jpg)

*The eighteen places at day in summer, left to right and top to bottom, in the order below.*

## The places

| Place | What you fly through |
| --- | --- |
| Old-growth forest | tall brown trunks over ferns and boulders, along a dirt path |
| Birch grove | white birch trunks with black marks, over ferns and wildflowers |
| Pine ridge | dark pines and grey boulders, with a jagged ridge behind |
| Cypress river | cypresses hung with moss along a wide river that mirrors the sky |
| Fern gully | a creek between stepped rock walls thick with ferns |
| Tall-grass prairie | golden grass to a flat horizon, lone trees and a towering storm cloud |
| Wildflower meadow | a dense field of poppies, daisies, coneflowers, firewheels and bluebonnets |
| Poppy field | red poppies all the way to the horizon |
| Bluebonnet hill | rolling green hills of bluebonnets and paintbrush, with oaks on the crests |
| Snow forest | snowy pines and birches along a frozen creek |
| Hill Country oaks | live oaks and cedar over limestone ledges and dry gold grass |
| Limestone falls | water stepping down limestone ledges, with falls pouring off the banks |
| Desert bloom | prickly pear, ocotillo and yucca on red earth, with mesas behind |
| Coastal dunes | grassy dunes beside the sea, with waves breaking on the beach |
| Alpine lake | pines around a still lake below snowy peaks |
| Sunflower field | rows of tall sunflowers either side of a farm track |
| Redwood giants | enormous red trunks rising out of ferns |
| Mushroom hollow | giant spotted mushrooms among birches; they glow at night |

Birds cross the sky, butterflies find the flowers, and fireflies come out toward dusk and at night.

## Settings

Open the source's **Properties**:

- **Place**: one of the 18 places, or **Journey**. A change never cuts: the new place grows in object by
  object along the path ahead (trees, flowers, ground and horizon), over the **Grow-in** time, while the
  flight carries on. It starts 30 units ahead of the camera and fades in over about 4 s, so at Speed 1
  with the default Grow-in: the horizon, the light and the far edge of the view start to turn within about
  2 s (the new place's first trees and flowers dissolve in there over those 4 s); you fly into it after
  about 19 s, and it is all around you after about 38 s. Higher Speed shortens the flying part (at Speed 3:
  in it after about 6 s, all around you after about 25 s). A grow-in lasts until you are through the new
  place (about 42 s at Speed 1 with the default Grow-in): a change asked for during it waits for it to
  finish, then starts as above (the latest request wins). So a change shows in about 2 s unless the previous
  one was less than about 42 s ago.
- **Journey**: wanders on its own to a neighbouring place (from the forest to the birch grove, from the
  prairie to the meadow, and so on), so the flight travels through related landscapes. Each place grows in
  and then holds for about 48 s of flight: a new place about every 65 s at Speed 1 with the default
  Grow-in, sooner at higher Speed. Choosing a place (or a place hotkey) turns Journey off: in the first
  part of a hold (about 25 s at Speed 1), before Journey's next place has started to show, the chosen place
  starts at once (about 2 s); once Journey's next place is growing in, the chosen place follows when that
  grow-in finishes.
- **Time**: dawn, day, golden hour, dusk or night, or **Drift**, which moves slowly through the day (about
  70 s per step, night wrapping back to dawn). A change glides the light over about 3 s. A Time, Season or
  Weather change made during a glide follows right after it (the latest change wins).
- **Season**: spring blossom, summer green, autumn colour or winter snow, for every place. A change glides
  over about 3 s.
- **Weather**: clear, mist, rain, snow or drifting petals, over any place. A change glides over about 3 s.
- **Speed**: the base flight speed, 0.25 to 3 (1 by default).
- **Music amount**: how much the music pushes the flight, sways the grass and foliage and lifts the light on
  drum hits (0 to 100 %, 70 by default).
- **Hold**: keeps the flight at its base pace whatever the music does. The flight never stops.
- **Pixel size**: the size the scene is drawn at before it is scaled up: 320 x 180 (chunkiest, lightest),
  480 x 270 (the default) or 640 x 360 (finer, more GPU). Pair it with the Resolution for whole-number
  scaling, where every pixel is the same size: 480 x 270 with 1920 x 1080 (4x); 320 x 180 (4x) or
  640 x 360 (2x) with 1280 x 720.
- **Grow-in**: how long a new place takes to grow in at Speed 1, 4 to 30 s (19 by default). The length is
  fixed when the grow-in starts. A change asked for during a grow-in waits for it to finish; the latest
  request wins.
- **Resolution**: 1920 x 1080 (the default) or 1280 x 720.

A source saved by the previous version of Overgrowth opens on the place closest to its old look (or on
Journey if it auto-cycled). Its look hotkeys are gone: bind the place hotkeys again in Settings > Hotkeys.

## Hotkeys

In OBS **Settings > Hotkeys**, listed under the source's name:

- *Overgrowth: next place* and *Overgrowth: previous place*;
- one per place (*Overgrowth: Old-growth forest* and so on), so each song can map straight to a key;
- *Overgrowth: Journey on/off*.

A place chosen by hotkey shows up in the Place setting too. While Journey runs, the setting stays on Journey
(the places it picks are not written back). A hotkey place takes as long to arrive as a Place change (see
Place and Journey above: about 2 s, or after the grow-in already under way): bind keys a little ahead of the
song.

## Controller

A game controller can play Overgrowth. Every bend eases in and glides back when you let go, so nothing on
screen jumps. Hits only flash the light.

There are two ways the controller reaches Overgrowth:

- **On its own.** Overgrowth reads the controller itself (SDL3, built into the plugin, so there is nothing
  else to install). Plug in a controller any time, before or after OBS starts; the first one connected
  plays, and a second one takes over if the first is unplugged. Buttons are read by position, so the face
  buttons below are named by where they sit (the letters in brackets are the usual labels on a standard
  gamepad). SELECT and START act when you let go of them; pressed together they do nothing.
- **With Recur.** When Recur is loaded, Recur owns the controller and Overgrowth's own reader stays out of
  the way, so a press never acts twice. SELECT + START moves the controller between Recur, Text Animation
  and Overgrowth, and in Overgrowth's turn it plays Overgrowth with the same mapping. Driving Overgrowth
  with Recur installed needs a Recur with its Overgrowth mode (the controller hand-off). With an older Recur
  loaded, one without the hand-off, Overgrowth's own reader stays off and the controller plays Recur only.

The controller plays the Overgrowth source in the program scene (in Studio Mode as well), or else one that is
live inside a nested scene, or else the first Overgrowth source showing anywhere. When the controller is unplugged, when Recur takes it, or when the show
moves to another Overgrowth source, the source it was playing lets go and every bend glides home.

| Control | What it does |
| --- | --- |
| Left stick | **Steer**: the camera drifts sideways (up to about 2.5 units) and up or down (from just over the grass up to about 3 units), and eases home when you let go. It never flies into a tree trunk, a crown or a sunflower: where the trees stand close to the path it drifts less, and it glides in before a tree gets to it |
| Right stick ↔ | **Look**: the camera turns its head left or right, and springs back |
| Right stick ↕ | **Speed bend**: up flies faster (up to 2.5×), down slows nearly to a drift (0.25×), and it springs back |
| R2 (hold) | **Surge**: a forward burst that swells in and fades out like the music's push |
| L2 (hold) | **Mist**: fog swells in while held and eases out on release |
| D-pad ◀ ▶ | previous / next place (it grows in) |
| D-pad ▲ ▼ | next / previous season |
| L / R | previous / next weather |
| Right face (A) | **Flash**: a light hit, like a kick drum |
| Top face (X) | **Hold** on / off |
| Left face (Y) | **Light bloom**: the light shafts swell, then ease back over about a second |
| Bottom face (B) | **Home**: every bend glides back to rest (a control you are still holding waits until you let it go) |
| SELECT | a random place (never the one you are in) |
| START | Journey on / off |
| L3 click | next time of day: dawn → day → golden → dusk → night → drift → dawn |
| R3 click | **Keep speed**: the speed bend becomes the Speed setting |

Place, season, weather, time, Hold, Journey and Speed changes go through the source's settings, so the
Properties dialog follows them. They use the same eased paths as a typed change: a place grows in and the
others glide over 3 s. A change made while one is still under way waits for it to finish, and the latest
one wins.

Overgrowth takes controller input through two procs on the source. Recur's dock and Overgrowth's own
controller reader both use them, and a script can call them too:

- `void og_pad(in string json)`: the raw stick and trigger values as
  `{"lx":0,"ly":0,"rx":0,"ry":0,"surge":0,"mist":0}`. Sticks run from -1 to 1, with up and right positive
  (`lx`/`ly` steer, `rx` looks, `ry` bends the speed). Triggers run from 0 to 1 (`surge` is R2, `mist` is L2).
  A missing key reads as 0, and `{}` puts everything at rest. Send the raw values: Overgrowth applies the dead
  zone itself (0.12 on each stick's distance from centre, 0.05 on the triggers). Send it whenever the input
  changes, or every frame.
- `void og_cue(in string what)`: one press. `what` is one of `place_next`, `place_prev`, `place_random`,
  `season_next`, `season_prev`, `weather_next`, `weather_prev`, `time_next`, `flash`, `hold`, `bloom`,
  `home`, `journey` or `keep_speed`.

## Audio

Under **Audio** in the Properties, **Audio source** names the OBS audio source Overgrowth listens to
(Desktop Audio by default; pick a mic, a line input or any other source in the list, or None). The music
moves the picture only through smooth, eased signals:

- the low end pushes the flight speed, with momentum;
- the highs sway the grass and foliage, and the mids quicken the sway;
- drum hits briefly lift the light of the sky, sun and moon by one dithered step.

In silence the flight settles back to its base pace. **Sensitivity** scales the whole input, and **Bass**,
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

The first time an Overgrowth source loads on a Windows machine (after installing or updating the plugin),
Direct3D builds its shader once. That takes about 1 to 2 minutes, during which OBS waits. OBS then keeps
the compiled shader in its cache, so every later load starts at once. Open OBS with the source once before
the show.

## Building

macOS, with OBS installed in `/Applications`:

```sh
tools/fetch-deps.sh
cmake -S . -B build && cmake --build build -j2 && ctest --test-dir build
```

Quit OBS before running the tests: `host` renders on the GPU, so while OBS is open it skips itself (ctest shows
`Skipped`) and only the core tests run.

`ctest` runs the core tests and `host`, which loads the plugin into the real libobs headless and checks
it frame by frame: every place, time, season and weather, the grow-in, Drift, far flight and the audio
push, plus `glide` and `drift_rt` (named runs) that check setting changes and Drift for one-frame jumps per
8 x 8 tile of a pinned view (`build/og_host_test`; snapshots land in `build/host`, and `sh tools/contact.sh build/host` tiles
the places into a contact sheet). `sh tools/parity.sh` compares the plugin with the reference mockup
in headless Chrome and writes a side-by-side sheet to `out/parity.png`. `sh tools/golden.sh` redraws the
OpenGL golden frames in `tests/golden` that Windows CI compares its Direct3D frames with; run it after any
intended change to the picture. The core alone builds without OBS:
`cmake -S . -B build -DOVERGROWTH_BUILD_PLUGIN=OFF`.

The game controller reader links SDL3 statically (`tools/fetch-deps.sh` builds it into `deps/sdl3`, the same
SDL release as Recur) and obs-frontend-api. Without them, or with `-DOVERGROWTH_GAMEPAD=OFF`, the plugin
builds and runs with no reader of its own (Recur can still play it). `build/og_pad_probe --seconds 10` lists
the controllers SDL sees and prints their buttons and sticks, reading them off the main thread as the plugin
does.

`og_host_test <plugin> <out> budget` times the shader per place: the Draw alone at 480 x 270 and 640 x 360
(the best of 8 batches of 60 frames; it fails when a place is over 7.5 ms at 480 x 270), and the whole
source at 720p.
`OG_BUDGET_DRAW_ONLY=1` skips the source timing, `OG_BUDGET_PLACES=poppy,redwood` times only the places
listed, and `OG_BUDGET_WEATHER=4` times the Draw under that weather (0 clear to 4 petals). Other GPU work
on the machine skews the numbers, so time with OBS and browsers closed.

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
