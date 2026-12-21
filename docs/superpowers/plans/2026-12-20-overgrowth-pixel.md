# Overgrowth v0.2 pixel-art flight: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace v0.1's tunnel renderer with a port of the approved pixel-art mockup: 18 places, time, season, weather, Journey and grow-in place changes. Keep audio, settings writeback, hotkeys, the host test and Windows CI.

**Architecture:** The mockup's CPU half (tables, palette grading, camera, particles, Journey) becomes plain C in `src/core/og_world.{c,h}`, unit-tested against values dumped from the mockup. Its fragment shader becomes `data/effects/pixel.effect`, rendered at the internal pixel size into a texrender, then point-sampled to the output by a second technique. Array data (palette, per-place params, particles) goes to the GPU as small RGBA32F data textures, never as uniform arrays. `og_source.c` is rewritten around og_world; og_flight, og_looks, flight.effect and output.effect are deleted.

**Tech Stack:** C11, libobs 33.0.1, OBS effect files (GL on macOS, D3D11 on Windows), CMake, headless Chrome via puppeteer (fixtures + parity only), GitHub Actions windows-2022.

**Spec:** `docs/superpowers/specs/2026-12-20-overgrowth-pixel-design.md`. The look is defined by `docs/superpowers/specs/pixel-reference.html`.

## Global Constraints

- Port verbatim: the shader, the palette tables (all `H([...])` ramps, `TIMES`, `PLACES`, `NEXT`) and the JS functions `seasonParams, pAt, ledge, centerY, camera, timeBlend, grader, seasonGrass, seasonGround, buildPalette, hsh, particles, scheduleNext, journeyTick`. Don't recompose them. A cut for speed must be proven invisible by a parity frame.
- Place order and ids (index = id): 0 old_growth, 1 birch, 2 pine, 3 cypress, 4 gully, 5 prairie, 6 meadow, 7 poppy, 8 bluebonnet, 9 snow, 10 hill_country, 11 falls, 12 desert, 13 dunes, 14 alpine, 15 sunflower, 16 redwood, 17 mushroom. Times: dawn, day, golden, dusk, night (+ drift). Seasons: spring, summer, autumn, winter. Weathers: clear, mist, rain, snow, petals.
- `BASE = 1.6` u/s flight at Speed 1. Grow-in band = Grow-in setting (4–30 s, default 19) × 1.6 × Speed, fixed at band start. Quick band = 6 u. Journey hold = 18 u.
- A change requested during an active band is deferred, and the latest request wins.
- No jolt: every change eases. Kick → light lift, ~40 ms eased attack. Music push τ 0.6 s (v0.1's og_audio path). Palette glide ~3 s.
- Budget ≤ 8 ms GPU at 480×270 (WARN-level host case). D3D11 first-load compile < 15 s on CI: uniform-bounded loops, no per-place inlined copies.
- Settings keys: `place` (string id or `journey`), `time` (string id or `drift`), `season`, `weather`, `speed` 0.25–3 (default 1), `music` 0–100 (70), `hold`, `pixel` (`320`/`480`/`640`, default `480`), `growin` 4–30 (19), `resolution` (`720p`/`1080p`), plus v0.1's audio keys unchanged. One-time migration from `look`/`autocycle_min` per the spec's table.
- Hotkeys: `overgrowth.next`, `overgrowth.prev`, `overgrowth.place.<id>`, `overgrowth.journey`.
- Public repo: no venue, band, device names, LAN IPs or emails. Local builds -j2. Never launch or touch the user's OBS.app. Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. Push with git, not gh.

## Review Focus

1. A place change spammed during a grow-in (hotkeys, Journey and settings all at once). Expect it to land as one deferred band, never an instant swap or a popped half-grown field. Owner: Task 3 `test_world.c::band_spam`, and Task 4 `place_spam`.
2. A 4-hour show. camZ reaches about 1e5 u, and float32 hashing in the shader and C could shimmer or tear. Expect it to look the same at camZ 1e5 as at 300. Owner: Task 4 `far_z`.
3. Pixel size or Resolution changed mid-run, or the source hidden and shown. Expect targets to reallocate with no black frame or crash. Owner: Task 4 `resize`, `hide_show` (ported).
4. Time = Drift across night ↔ dawn, where the reference snaps `night` to 0/1 and the sun elevation jumps. Expect no visible frame-to-frame jump beyond the no-jolt bound. Owner: Task 3 `drift_continuity`, Task 4 `drift`.
5. Silence or no audio source. Expect it to fly at base speed with no flicker, and the kick lift to rest at 0. Owner: Task 4 `silent` (ported).

---

### Task 1: og_world, the CPU half of the mockup

**Files:**
- Create: `src/core/og_world.h`, `src/core/og_world.c`, `tests/test_world.c`, `tools/dump_reference.mjs`, `tests/fixtures/reference.json`
- Modify: `CMakeLists.txt` (add og_world to the core lib, test_world to ctest)

**Interfaces:**
- Produces:
  - `#define OG_NPLACES 18`, `OG_NRAMPS 36`, `OG_RAMP 6`, `OG_NPARAM 11`, `OG_NPART 40`
  - `const char *og_place_id(int i); int og_place_find(const char *id);` with the same for times, seasons and weathers
  - `typedef struct { int place, placeB; float time; int season, weather; float speed; double camZ; float T; double band0, band1; int journey; unsigned rng; int recent[4]; } og_wstate;`
  - `typedef struct { float x, y, z, yaw, slope, hz; } og_cam;`
  - `void og_world_params(const og_wstate *s, float pa[OG_NPARAM][4], float pb[OG_NPARAM][4]);` (stateParams)
  - `float og_path_x(double z); float og_center_y(const og_wstate *s, double z, const float pa[][4], const float pb[][4]); og_cam og_camera(const og_wstate *s, ...);`
  - `void og_palette(const og_wstate *s, const og_cam *c, float out[OG_NRAMPS*OG_RAMP][3], float fog_col[3]);` (buildPalette, colours 0–1)
  - `typedef struct { float sun[4], cld[4], xtra[4], sea[4], wx[4], fog[2], ray, hz_px, bka[4], bkb[4], bka2[4], bkb2[4], seed[2]; } og_frame_uniforms;` and `void og_frame(const og_wstate *s, int w, int h, og_frame_uniforms *u, og_cam *cam);`, which covers everything `draw()` computes except arrays
  - `int og_particles(const og_wstate *s, const og_cam *c, int w, int h, float F, float hzp, float pt[OG_NPART][4], float pf[OG_NPART][4]);`
  - `void og_journey_tick(og_wstate *s, float dt);` and `void og_journey_set(og_wstate *s, int on);`, using a seeded xorshift in place of Math.random
  - `void og_world_request_place(og_wstate *s, int place, int quick, float growin_s);` (deferred, latest wins; adds `int pending` to og_wstate, -1 = none)

- [ ] **Step 1:** Write `tools/dump_reference.mjs`. It uses puppeteer, already in the user's MCP setup; or `npx puppeteer` with Chrome headless. It loads the reference with `setView` and dumps `pathX`, `Gz`, `centerY`, `camera`, `buildPalette().pal`, `timeBlend` and `particles` for 12 fixed states into `tests/fixtures/reference.json`. The states cover all 18 places across them, every time incl. fractional 3.5 and 4.5, every season and weather, one mid-band blend state, and camZ 300 and 1e5.
- [ ] **Step 2:** Write `tests/test_world.c` against the fixture. Use 1e-4 tolerance for floats and 1/255 for palette colours.
  - `path_matches`, `center_y_matches`, `camera_matches`, `palette_matches`, `time_blend_matches`
  - `particles_match`: same count, positions within 0.05 px
  - `ids_roundtrip`
  - `band_spam`: 10 `og_world_request_place` calls inside one band leave exactly one pending, the last
  - `drift_continuity`: stepping time 0→5 in 1/60 s × speed steps, no palette entry changes by more than 3/255 between steps, except where the reference snaps `night`; record that step's size in the test output
- [ ] **Step 3:** Run `ctest -R world`. Expect FAIL (no og_world).
- [ ] **Step 4:** Port the JS verbatim into og_world.c. Also add `og_world_request_place(og_wstate*, int place, int quick)`, which runs the deferred band state machine: start a band if idle, else store pending (latest wins), and apply the pending one when the band ends.
- [ ] **Step 5:** Run `ctest -R world`. Expect PASS. For `drift_continuity`, if the reference's snapping fails the 3/255 bound, ease `night` over 0.25 time units, record a ledger ruling, and show the difference in Task 5's parity.
- [ ] **Step 6:** Commit: `feat(core): og_world, the mockup's CPU half, verified against dumped reference values`.

### Task 2: pixel.effect, the shader port

**Files:**
- Create: `data/effects/pixel.effect`
- Modify: `tools/effect_lint.sh` (lint pixel.effect), `.github/workflows/build.yml` (the compile case runs pixel.effect)

**Interfaces:**
- Consumes: Task 1's `og_frame_uniforms` field meanings.
- Produces: technique `Draw` (the scene at internal res), and technique `Upscale` (`image` texture, point-sampled, `outSize`/`inSize` uniforms). Data textures: `palTex` (216×1 RGBA32F, rgb = P[i]), `parTex` (11×2: row 0 PA, row 1 PB), `ptTex` (40×2: row 0 PT, row 1 PF), sampled with `Load`/point sampling at texel centres. Scalar and vector uniforms use the reference's names: `R T CAM HZ CLD XTRA BKA BKB BKA2 BKB2 BAND SEED SUN SEA WX FOG RAY NP`.

- [ ] **Step 1:** Port the reference FS to the OBS effect dialect, line for line: vecN→floatN, `mix`→`lerp`, `fract`→`frac`, `mod` with the GLSL sign semantics (`x - y*floor(x/y)`, never `fmod`), const int arrays as `static const`, and `P[i]`, `PA`, `PB`, `PT`, `PF` reads as data-texture loads.
  - Every loop must be bounded by a constant or a uniform, never unrolled per place.
  - Keep derivative-free code; the reference uses no ddx/ddy.
- [ ] **Step 2:** Run `tools/effect_lint.sh` and the host test's `compile` case, which now loads pixel.effect. Expect a compile with no errors on GL.
- [ ] **Step 3:** Push the branch, then run CI's `compile` case on Windows (workflow_dispatch, `cases: compile`). Expect `[overgrowth] compiled pixel.effect in <N> ms` with N < 15000. If it's over, restructure (uniform-bounded loops, shared helpers) until it passes. Record the time in the report.
- [ ] **Step 4:** Commit: `feat(effects): pixel.effect, a port of the approved mockup shader, plus point upscale`.

### Task 3: source rewrite around og_world

**Files:**
- Modify: `src/obs/og_source.c` (rewrite render, tick, settings, hotkeys), `data/locale/en-US.ini`, `CMakeLists.txt`
- Delete: `src/core/og_flight.{c,h}`, `src/core/og_looks.{c,h}`, `tests/test_flight.c`, `tests/test_looks.c`, `data/effects/flight.effect`, `data/effects/output.effect`
- Test: `tests/test_world.c` (migration and audio mapping)

**Interfaces:**
- Consumes: Task 1 (og_world), Task 2 (pixel.effect techniques and data textures), og_audio (`push`, `flash`, `shimmer`, `ripple` as v0.1 used them).
- Produces:
  - Procs `og_state(out string json)`: place, placeB, band, pending, time, season, weather, camZ, speed_eff, lift.
  - Proc `og_feed` unchanged.
  - New proc `og_view(in string json)`, for tests and parity: sets place, time, season, weather and t, and freezes the clock while `"frozen":1`.

- [ ] **Step 1:** Test `migrate_look`. A settings blob with `look=tide, autocycle_min=3` migrates to `place=journey`. With `autocycle_min=0` it migrates to `place=dunes`. Every v0.1 look id maps per the spec table. Put `og_migrate(obs_data_t*)`'s pure mapping in og_world as `og_place_from_look(const char*)`.
- [ ] **Step 2:** Test `audio_mapping`, a pure function `og_world_drive(og_wstate*, float dt, float push, float flash, float shimmer, float music, int hold)`:
  - flight rate = BASE × Speed × (1 + 1.5 × music × push_eased), with Hold eased as in v0.1's fix (`music_gate`)
  - lift follows flash with a 40 ms attack
  - per-step rate change ≤ 5 % (1/60 s) under a square-wave push and Hold toggles
- [ ] **Step 3:** Run `ctest`. Expect FAIL.
- [ ] **Step 4:** Implement it:
  - Properties: Place list (18 + Journey), Time (5 + Drift), Season, Weather, Speed, Music, Hold, Pixel size, Grow-in, Resolution, plus the audio group.
  - `og_update` routes place changes through `og_world_request_place`; time, season and weather go through a 3 s palette glide. The glide interpolates the 216-colour palette between the old and new state's `og_palette` output.
  - Writeback over OBS_TASK_UI, as in v0.1.
  - Hotkeys per the constraints.
  - Render: `Draw` into a texrender at the pixel size (16:9), then `Upscale` to the output size.
  - The kick lift adds to the sky and sun ramp index in the shader through a `LIFT` uniform. Add that uniform to pixel.effect; it is the only addition to the reference shader.
  - Shimmer scales the sway amplitude through `SWAY`, the second addition, defaulting to 1.0 so it is reference-identical at rest.
- [ ] **Step 5:** Run `ctest` (world, audio) and `tools/effect_lint.sh`. Expect PASS. `sh tools/install.sh` must build.
- [ ] **Step 6:** Commit: `feat(source): pixel renderer, 18 places, time/season/weather, Journey, grow-in, migration`.

### Task 4: host tests for the new renderer

**Files:**
- Modify: `tools/og_host_test.c`. Delete the v0.1-only cases (`looks_*`, `earlyout_equiv`, `deriv_orient` stays). Add the new cases below; port `silent`, `audio`, `resize`, `hide_show`, `long_run`, `budget`, `compile` and `sweep` to the new settings.
- Create: `tools/parity.mjs` (renders the reference at given states to PNG) and `tools/parity.sh`, which runs both renderers and compares them.

- [ ] **Step 1:** Write the cases:
  - `places_render`: each of the 18 places at day/summer/clear, frozen t = 10. Mean luma 0.12–0.85, and at least 8 distinct quantised colours.
  - `places_distinct`: pairwise mean abs diff of 64×36 downsamples > 0.04.
  - `axes`: time × 5, season × 4 and weather × 5 on old_growth, dunes and bluebonnet. Each value changes the frame (diff > 0.02 against the default) and stays in the luma bounds.
  - `growin`: Journey off, request a place. During the band, max consecutive-frame diff ≤ 1.25 × the larger steady step of the two places. The band ends within its length / speed + 1 s.
  - `place_spam`: 20 requests in 2 s; og_state shows one band and the pending is the last request; there are no jumps over the bound.
  - `drift`: Drift for 5 time units at 60× clock (OG_FIXED_DT); max step ≤ 1.25 × the steady step.
  - `far_z`: camZ 1e5 vs 300, same place. The luma and colour-count bounds hold, and the frame-to-frame steady step at 1e5 is ≤ 1.25 × the step at 300 (no shimmer).
  - `budget`: WARN-level, 480×270 and 640×360, per place.
- [ ] **Step 2:** `tools/parity.sh`: for 12 combos (all 18 places across them, 3 times, 2 seasons, 2 weathers), render the reference via `parity.mjs` and the plugin via `og_view`. Expect mean abs diff ≤ 0.02 per combo. Put the side-by-side contact sheet in `out/parity.png`.
- [ ] **Step 3:** Run `OG_NO_BUDGET=1 build/og_host_test` with all cases, and `tools/parity.sh`. Expect PASS.
- [ ] **Step 4:** Update the CI host-test case list (`deriv_orient,places_render,places_distinct,growin,resize`). Push and wait for green.
- [ ] **Step 5:** Commit: `test: host cases and reference parity for the pixel renderer`.

### Task 5: look and perf review, docs, release prep

**Files:**
- Modify: `README.md` (18 places with a line each, settings, Journey, hotkeys; `docs/looks.jpg` regenerated from host snapshots), `docs/show-checklist.md`
- Possibly modify: `data/effects/pixel.effect` (invisible perf cuts only)

- [ ] **Step 1:** Render all 18 places fullscreen-size (1080p output, 480×270 internal) at day, golden and night, then judge them against the reference. Any visible difference is a port bug: fix it.
- [ ] **Step 2:** Budget. If any place is over 8 ms at 480×270, make only invisible cuts (parity diff unchanged ≤ 0.02) and log each one.
- [ ] **Step 3:** Update README and the checklist. The checklist adds: pick a place, try Journey, and try Drift at the projector.
- [ ] **Step 4:** Run `sh tools/install.sh`. Commit: `docs: v0.2 pixel README, looks sheet, checklist`.
