# Overgrowth Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A native OBS source that flies forever through a grown nature portal, in 12 looks, driven by the music and switched by hotkeys with an overgrow-in-place transition.

**Architecture:** Plain-C core (look table, flight/transition model, audio analysis), with unit tests and no OBS dependency. A thin OBS source wraps it: settings, hotkeys, audio hook, and two `gs_effect` passes per frame. The first pass, Flight, composites 7 layers plus feedback into a ping-pong texrender. The second, Output, adds light shafts, tone, grain and vignette. The shader is a faithful port of `docs/superpowers/specs/look-reference.html` into OBS's effect dialect. A headless libobs host test renders every look, checks motion, transitions and frame budget, and snaps frames for a contact sheet.

**Tech Stack:** C11, CMake ≥ 3.20, libobs 33.0.1 headers (deps/obs-studio), OBS effect files (HLSL dialect, compiled to GLSL on macOS and D3D11 on Windows), GitHub Actions (windows-latest).

**Spec:** `docs/superpowers/specs/2026-12-17-overgrowth-design.md`. The look source of truth is `docs/superpowers/specs/look-reference.html`.

**Reuse:** `~/dev/recur` is the sibling project. Copy its patterns; don't depend on it. These map directly:
- `CMakeLists.txt`: `rc_obs_module`, the Windows import libs, the `rc_test` pattern
- `tools/fetch-deps.sh`: without Qt and SDL
- `tools/install.sh` and `tools/install.ps1`
- `src/core/rc_audio.{c,h}` and `tests/test_audio.c`
- `src/obs/recur_listen.{c,h}`
- `tools/recur_host_test.c`: `main`, startup, video reset, graphics-thread task queue, the stagesurface snap, `run_patch` timing
- `tools/contact.sh`
- `.github/workflows/build.yml`: without the Qt, SDL and dock steps

## Global Constraints

- Names: plugin/target `overgrowth`; core prefix `og_`; log prefix `[overgrowth]`; bundle id `wtf.omigod.overgrowth`; source display name "Overgrowth".
- Frame budget: ≤ 8 ms per frame at 1280×720 on the Apple A18 Pro for every look in steady flight; ≤ 10 ms on frames during a look transition. Measure on a quiet machine with OBS closed and no other GPU jobs. `OG_NO_BUDGET=1` skips the budget (WARP, shared GPU).
- Never jolt. The flight never stops (phase rate > 0 at all times, including silence and Hold). Music changes speed, sway and light only through eased signals. Drum hits only lift the light.
- Every uniform must be set on every draw: libobs clears effect params at the end of a technique.
- No GLSL-only constructs in effect files: no `mat2*vec`, no `atan(y,x)` (use `atan2`), no array constructors. Avoid identifiers HLSL reserves (`line point sample triangle centroid precise snorm unorm`).
- Mac has 8 GB RAM: at most 3 parallel builders; build with `-j2`.
- Never commit device or LAN details; README describes behaviour, steering, outputs and setup (no "what it won't do" section).
- Commit attribution line: `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

1. **Hours of runtime**: flight phase and layer ids grow without bound. GPU `sin()` hashes lose precision on large ids, so seeds would go blocky or repeat. Expectation: frame 1,000,000 looks like frame 1,000. Test `test_flight.c: phase_hours_ids_wrap` (Task 2).
2. **Hotkey spam**: pressing next look 10 times in a second. Expectation: no flicker or hard cut, at most two looks in flight, settles on the last pick. Tests `test_flight.c: rapid_changes_two_looks` (Task 2) and host case `transition_spam` (Task 6).
3. **No or lost audio** (missing source name, device unplugged, long silence). Expectation: idle flight continues at base speed with its gentle swell. Test `test_flight.c: silence_never_stops` (Task 2) and host case `silent` (Task 6).
4. **Source hidden then shown, or resolution changed mid-show.** Expectation: no garbage or stale feedback smear on reappearance, and the right size after the switch. Host cases `resize` and `hide_show` (Task 6).
5. **Windows D3D11 effect compile** (`ddx` inside the layer loop, int uniforms, `atan2`). Expectation: same looks on Windows. Windows CI runs `looks_render` on WARP (Task 8).

---

### Task 1: Repo scaffold, look table, CMake and core tests

**Files:**
- Create: `CMakeLists.txt`, `tools/fetch-deps.sh`, `tests/check.h` (copy Recur's), `src/core/og_looks.h`, `src/core/og_looks.c`, `tests/test_looks.c`, `README.md` (stub: one paragraph + build/install lines)
- Spec docs already in `docs/superpowers/specs/`.

**Interfaces:**
- Produces:
```c
#define OG_NLOOKS 12
#define OG_NPROCS 18   /* process ids 0..17, numbered exactly as in look-reference.html */
typedef struct og_look {
	const char *id;      /* settings value + hotkey suffix */
	const char *name;    /* display name */
	int proc_a, proc_b;  /* KA[i], KB[i] */
	float prob_b;        /* PB[i] */
	float pal[4][3];     /* bg, c1, c2, light — PALS[i] / 255 */
	float sky, fall, feedback, bump, shafts; /* PAR[i] */
} og_look;
const og_look *og_look_get(int i);       /* NULL outside 0..OG_NLOOKS-1 */
int og_look_find(const char *id);        /* -1 when unknown */
```
Order and ids (index = mockup `data-look`): 0 `frost` Frost Hollow, 1 `lichen` Lichen Throat, 2 `roots` Root Choir, 3 `tide` Tide Glass, 4 `grass` Tall Grass, 5 `canopy` Canopy Light, 6 `fern` Fern Hollow, 7 `oldgrowth` Old Growth, 8 `meadow` Wildflower Meadow, 9 `poppy` Poppy Fall, 10 `iris` Iris Throat, 11 `bluebonnet` Bluebonnet Field. Copy every number verbatim from look-reference.html (`KA`, `KB`, `PB`, `PALS`, `PAR`).

- [ ] **Step 1: Copy Recur's CMake skeleton.** Keep: project `overgrowth` 0.1.0; `og_core` static lib from `src/core/*.c`; `og_test(name)` function; `og_obs_module`, guarded by `OVERGROWTH_BUILD_PLUGIN`, with the Windows `OBS_LIB`/`PTHREADS_LIB` variables. Drop Qt, the dock, SDL and the frontend API. Make `tools/fetch-deps.sh` fetch only obs-studio 33.0.1 (sparse: libobs, cmake, deps/w32-pthreads) and simde v0.8.2.
- [ ] **Step 2: Write `tests/test_looks.c`.** Asserts:
  - `og_look_get(0)->id` is `"frost"`, `og_look_get(11)->id` is `"bluebonnet"`, `og_look_get(12) == NULL`, `og_look_get(-1) == NULL`.
  - `og_look_find("poppy") == 9`, `og_look_find("nope") == -1`.
  - Spot values: canopy (5) `pal[3]` = {255,241,184}/255, `sky` 1.15, `shafts` 1.3; bluebonnet (11) `proc_a == 17 && proc_b == 17 && prob_b == 0`; grass (4) `feedback` 0.3; meadow (8) `proc_b == 13`, `prob_b` 0.55.
  - Every look: ids unique, procs in 0..17, `0 ≤ prob_b ≤ 1`, palette components in 0..1.
- [ ] **Step 3: Run it and see it fail** (`cmake -S . -B build -DOVERGROWTH_BUILD_PLUGIN=OFF && cmake --build build -j2 && ctest --test-dir build`). Expected: link failure (no og_looks.c).
- [ ] **Step 4: Implement `og_looks.c`** as a static const table.
- [ ] **Step 5: Run `ctest`.** Expected: `looks` passes.
- [ ] **Step 6: Commit** (`feat: scaffold, look table`).

### Task 2: Flight and transition model

**Files:**
- Create: `src/core/og_flight.h`, `src/core/og_flight.c`, `tests/test_flight.c`

**Interfaces:**
- Consumes: `OG_NLOOKS`.
- Produces:
```c
#define OG_NLAYERS 7
#define OG_BASE_RATE 0.11f   /* layers per second at speed 1 (mockup: ph = .11t + .07 sin(.37t)) */
typedef struct og_drive {
	float speed;   /* base speed multiplier, 0.25..3 */
	float music;   /* 0..1 music amount */
	float push;    /* 0..1 eased low-end/flow signal (rc_flow gust/flow) */
	int hold;      /* 1: idle rate only (base × swell), music ignored */
} og_drive;
typedef struct og_layer {
	float d;       /* depth 1 far .. 0 camera, (j + 1 - fract(phase)) / N */
	float seed_id; /* fmodf(id, 997.0f): the shader hashes this */
	float front;   /* 0..1: how far the NEW look has overgrown this layer (1 = fully new) */
} og_layer;
typedef struct og_flight {
	double phase, t;         /* t: seconds since init (swell clock) */
	int look_old, look_new;  /* equal when not transitioning */
	double change_phase;     /* phase at the last change */
	float since_change, trans_dur;
} og_flight;
void og_flight_init(og_flight *f, int look);
void og_flight_set_look(og_flight *f, int look, float trans_seconds); /* clamps trans to 2..8 s */
void og_flight_step(og_flight *f, float dt, const og_drive *in);      /* dt clamped to 0..0.1 */
void og_flight_layers(const og_flight *f, og_layer out[OG_NLAYERS]); /* out[j], j = 0 nearest */
float og_flight_mix(const og_flight *f);  /* global crossfade 0..1 = since_change / trans_dur, 1 when idle */
int og_flight_transitioning(const og_flight *f);
```

Rules (from the spec, decided here):
- **Rate:** `rate = OG_BASE_RATE * speed * (1 + 0.236*cos(0.37*t)) * (hold ? 1 : (1 + 1.5*music*push))`. 0.236 is the mockup's swell (.07·.37/.11). The rate is always > 0.
- **Layer slot j:** `id = j + floor(phase)` and `d = (j + 1 - fract(phase)) / 7`.
- **Front of a layer:** let `rank = id - floor(change_phase)`. If `rank > 6`, the layer was born after the change and `front = 1`. Otherwise `delay = rank/6 * 0.5*T` and `front = clamp((since_change - delay) / (0.5*T), 0, 1)`, so near layers go first.
- **End:** when `since_change ≥ T`, set `look_old = look_new` and every front is 1.
- **Change during a transition:** if `mix ≥ 0.5`, `look_old` becomes the current `look_new`, else `look_old` stays. Then `look_new` is the request, `since_change = 0` and `change_phase = phase`. A request equal to `look_new` is ignored.

- [ ] **Step 1: Write `tests/test_flight.c`:**
  - `layers_ordered`: after init plus 100 steps of 1/60, `out[0].d < out[1].d < … < out[6].d`, all in (0, 1].
  - `phase_advances_idle`: speed 1, music 0, 600 steps of 1/60 advance phase by 1.1 ± 0.2.
  - `silence_never_stops`: music 1, push 0, hold 0, then hold 1. Over 10,000 steps, phase strictly increases every step.
  - `music_pushes`: push 1, music 1 advances 2.0–3.0× more phase than push 0 over 600 steps.
  - `music_eased`: push jumps 0→1 in one step; the rate rises ≤ 5 % per 1/60 step. The model must ease push itself (one-pole, τ ≈ 0.4 s) on top of rc_flow, so a raw feed can't jolt it.
  - `transition_fronts`: set_look(5, 4.0). At t+0.1 s, out[0].front > 0 and out[6].front == 0. At t+2.2 s, out[0].front == 1. At t+4.01 s, not transitioning, look_old == 5.
  - `born_new`: during a transition, a layer whose id exceeds floor(change_phase)+6 reports front 1.
  - `rapid_changes_two_looks`: from look 0, call set_look 1, 2, 3, … 10 once each 0.1 s. At every step look_old and look_new are valid, and the end state is look_old == look_new == 10 within 8.1 s of the last call.
  - `same_look_ignored`: set_look(current) leaves since_change unchanged.
  - `phase_hours_ids_wrap`: run phase to 1e6; `seed_id` values are in [0, 997) and slot ordering holds.
  - `trans_clamped`: set_look(x, 0.5) gives trans_dur 2; set_look(x, 30) gives 8.
- [ ] **Step 2: Run them and see them fail.**
- [ ] **Step 3: Implement `og_flight.c`.**
- [ ] **Step 4: All `ctest` cases pass.**
- [ ] **Step 5: Commit** (`feat: flight + overgrow transition model`).

### Task 3: Audio analysis and listening

**Files:**
- Create: `src/core/og_audio.{c,h}` (from Recur's `rc_audio`, prefix renamed `rc_` → `og_`), `tests/test_audio.c` (from Recur's, renamed), `src/obs/og_listen.{c,h}` (from Recur's `recur_listen`)

**Interfaces:**
- Produces:
  - `og_analyzer`, `og_flow`, `og_audio` (same API as rc_audio).
  - `og_listen *og_listen_create(void)`, `og_listen_destroy`, `og_listen_defaults(obs_data_t*)`, `og_listen_properties(obs_properties_t*)`, `og_listen_settings(og_listen*, obs_data_t*)`, `og_listen_tick(og_listen*, float dt, og_listen_out*)`, `og_listen_feed(og_listen*, const char *pattern)` (`"kick120"` | `"off"`).
  - `og_listen_out`: `{ float level, bass, mid, high, kick, snare, hat, flow, gust, ripple, shimmer, active; }`.
- Drop from listen: the LFO header, the `src[4]` mod sources, rename handling beyond what hooking needs, and the status struct.

- [ ] **Step 1: Copy and rename;** keep the test assertions as they are.
- [ ] **Step 2: Run `ctest`.** Expected: `audio` passes (og_listen builds only with the plugin, in Task 5).
- [ ] **Step 3: Commit** (`feat: audio analysis (from recur)`).

### Task 4: The effect files (port of look-reference.html)

**Files:**
- Create: `data/effects/flight.effect`, `data/effects/output.effect`, `tools/effect_lint.sh` (greps for the forbidden constructs in Global Constraints; exits 1 on a hit)

**Interfaces (uniforms, set by Task 5 every draw):**
- `flight.effect`, technique `Draw`:
  - `uniform float4x4 ViewProj; uniform texture2d prevTex;`
  - `uniform float2 res; uniform float time; uniform float swayTime;`
  - `uniform float4 layer0 … layer6;`: `(d, seed_id, front, 0)`, j = 0 nearest
  - `uniform int procA_a, procB_a, procA_b, procB_b; uniform float probB_a, probB_b;`: `_a` is the old look, `_b` the new
  - `uniform float3 palA0..palA3, palB0..palB3;`
  - `uniform float lookMix;`: global crossfade for sky and fog
  - `uniform float sky, fall, fb, bump;`: already crossfaded on the CPU
  - `uniform float rimBoost;`: highs, 0..1
  - `uniform float flash;`: hit light, 0..1
- `output.effect`, technique `Draw`:
  - `uniform texture2d image; uniform float time; uniform float shafts; uniform float3 lightCol; uniform float flash;`

Port rules:
- Port the mockup `SIM` and `OUT` shaders line for line.
  - `vec*` → `float*`, `mix` → `lerp`, `fract` → `frac`, `atan(y,x)` → `atan2(y,x)`, `dFdx/dFdy` → `ddx/ddy`.
  - The `M*p` octave matrix becomes the explicit `float2(1.6*p.x - 1.2*p.y, 1.2*p.x + 1.6*p.y)` (GLSL `mat2(1.6,1.2,-1.2,1.6)` is column-major).
  - `rot(a)*q` becomes `float2(c*q.x - s*q.y, s*q.x + c*q.y)` with the mockup's `mat2(c,-s,s,c)` read column-major. Check it against the mockup visually.
- `process(k, q, s, t)` keeps the mockup's 18 branches and numbering. Grass, canopy and fern sway use `swayTime`; ripples use `time`.
- **Per layer:**
  - The layer hash is `h1(seed_id)`.
  - Old-look process: `k = h1(seed_id + .5) < 1 - probB_a ? procA_a : procB_a`; same for the new look with `_b`.
  - Evaluate the old look only if `front < 1` and the new look only if `front > 0` (uniform per layer).
  - New-look region: the mockup's growth-front formula with `front` in place of `g`: `ff = front*4.2 - .2; m = smoothstep(ff, ff - .35, (rho - R) + .9*fbm(q*1.2 + s*2. + 7.))`.
  - Layer value and coverage: `lerp(old, new, m)`.
  - Palette: lerp between the old and new palettes by `m`.
  - Sky and fog: lerp between the two palettes by `lookMix`.
- `rimBoost` scales the rim term: `0.3*(1 + 1.5*rimBoost)`.
- `flash` adds `pal[3] * flash * 0.15` at the sky glow only, the light at the end of the tunnel. It must not change geometry.
- Output: the mockup's 20-tap shafts, `c*1.12/(1+c*.22)`, film contrast `.25`, grain `.07`, vignette `.9`. Add `flash*0.08` to the shafts gain.
- Use `[unroll]` on the 7-layer loop if D3D11 rejects `ddx` inside it.

- [ ] **Step 1: Write `tools/effect_lint.sh`** and run it on an empty file (passes) and on a file with `atan(` (fails).
- [ ] **Step 2: Port `flight.effect` and `output.effect`.**
- [ ] **Step 3: `sh tools/effect_lint.sh data/effects/*.effect` passes.** The compile check happens in Task 6's host test.
- [ ] **Step 4: Commit** (`feat: flight + output effects ported from the look reference`).

### Task 5: The OBS source

**Files:**
- Create: `src/obs/og_module.c`, `src/obs/og_source.c`, `src/obs/Info.plist.in` (copy), `data/locale/en-US.ini`, `tools/install.sh`, `tools/install.ps1`
- Modify: `CMakeLists.txt` (plugin target `overgrowth` from `src/obs/*.c` + `og_core`)

**Interfaces:**
- Consumes: Tasks 1–4.
- Produces:
  - Source id `overgrowth_source`, `OBS_SOURCE_TYPE_INPUT`, flags `OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW`.
  - Settings keys: `look` (string id, default `grass`); `transition` (float s, 2–8, default 4); `autocycle_min` (int, 0 = off, 0–30); `speed` (float 0.25–3, default 1); `music` (int %, 0–100, default 70); `hold` (bool); `resolution` (string `720p` | `1080p`, default `720p`); plus the listen keys.
  - Hotkeys (registered per source): `overgrowth.next`, `overgrowth.prev`, and `overgrowth.look.<id>` × 12, with descriptions "Overgrowth: next look" and so on.
  - Proc handler `og_state(out string json)` returns `{"look_old":i,"look_new":i,"mix":f,"phase":f,"w":n,"h":n}`, and `og_feed(in string pattern)` calls og_listen_feed. Tests use them; users never see them.
  - Env `OG_FIXED_DT=<s>` (read at create): ticks use that dt (tests).

Behaviour:
- **Tick:**
  - `og_listen_tick`.
  - `push = max(out.gust, out.flow)`.
  - `og_drive{speed, music/100, push, hold}` into `og_flight_step`.
  - `rimBoost = out.shimmer * music`.
  - `flash`: decays ×0.85 per 1/60 s and jumps to `max(flash, out.kick*music*0.6)`.
  - `swayTime += dt*(1 + 1.2*out.ripple*music)`.
  - Auto-cycle: after `autocycle_min` minutes, pick a random look ≠ the current one.
- **Look change** (setting, hotkey or auto-cycle): `og_flight_set_look(f, i, transition)`.
- **Render:**
  - Make sure the ping-pong texrenders (GS_RGBA, linear clamp) are at the target size. Clear both on (re)create and on `show`/`activate`.
  - Draw Flight into `fb[1-i]`, reading `fb[i]`.
  - Draw Output to the source with the new texture as `image`.
  - Set every uniform on every draw. CPU-crossfade `sky fall fb bump shafts lightCol` between the old and new looks by `og_flight_mix`.
- **Size:** 1280×720 or 1920×1080 from `resolution`.
- **Effects:** load from `obs_module_file("effects/…")`. If compilation fails, log `[overgrowth] compile failed: <file>: <err>` and draw nothing. Never crash.

- [ ] **Step 1: Implement module and source.** Copy CMake/plist/install patterns from Recur, then `sh tools/fetch-deps.sh && cmake -S . -B build && cmake --build build -j2 --target overgrowth`. Expected: builds `build/overgrowth.plugin`.
- [ ] **Step 2: Commit** (`feat: overgrowth OBS source`). Rendering is verified in Task 6.

### Task 6: Headless host test and contact sheet

**Files:**
- Create: `tools/og_host_test.c` (skeleton from Recur's `recur_host_test.c`: startup with a throwaway config, 1280×720 video, graphics-thread queue, stagesurface snap to `.ppm`, CPU-timed frames), `tools/contact.sh` (from Recur's)
- Modify: `CMakeLists.txt` (`og_host_test` executable on macOS, linked to libobs like Recur's; ctest entry `host`, which runs all cases with `OG_NO_BUDGET=1`)

**Interfaces:**
- Usage: `og_host_test <overgrowth.plugin|dll> <out_dir> [case]`. It prints `PASS <case>` or `FAIL <case>: why`, and exits non-zero on any FAIL. `OG_FIXED_DT=0.0166667` for every case.

Cases (with assertions):
- `looks_render`: for each look, 240 frames.
  - No compile failure.
  - Frame 240 mean luma between 0.04 and 0.85, and luma stddev > 0.05 (not flat).
  - Mean abs difference between frames 200 and 240 > 0.004 (it moves).
  - Snap `look_<id>.ppm`.
- `looks_distinct`: the 12 mean RGB colours of frame 240 differ pairwise by > 0.02 (no two looks collapse into one).
- `transition`: from `grass` at frame 120, set `look=poppy` with `transition=4`.
  - Through the whole transition, mean abs diff between consecutive frames stays < 0.03 (no hard cut).
  - `og_state` shows `look_old == look_new == 9` by 4.2 s after the change.
  - Snap at +1, +2 and +3 s.
- `transition_spam`: 10 hotkey `next` presses 0.1 s apart. Consecutive-frame diff stays < 0.03 throughout, and the state settles on the 10th look within the remaining transition time plus T plus 0.2 s (changes during a transition are deferred, latest wins).
- `silent`: no audio source. `og_state.phase` strictly increases over 600 frames.
- `audio`: `og_feed kick120`, music 100. Phase advance over 600 frames is ≥ 1.4× the silent run's, and the consecutive-frame diff stays < 0.03.
- `resize`: switch `resolution` to 1080p. Within 2 frames, `obs_source_get_width` is 1920, and the next frame has no compile error and passes the luma check.
- `hide_show`: deactivate the source for 60 frames, then reactivate. The first frame back has mean luma < frame 240's + 0.1 (no stale burn-in) and no NaN pixels.
- `budget` (skipped with `OG_NO_BUDGET`): per look, the median CPU+flush time of frames 60–240 is ≤ 8 ms. During `transition`, the median is ≤ 10 ms. Print the per-look ms table.
- `long_run`: 20,000 frames of `meadow` with autocycle 1 min and audio fed. No bmem leak at shutdown (Recur's `HOST_BASE_ALLOCS` check). The last frame passes the luma and stddev checks.

- [ ] **Step 1: Write the harness and run it on the plugin**, with `OG_NO_BUDGET=1` for a first pass. Fix the effects and the source until every case except `budget` passes.
- [ ] **Step 2: Run `budget` on a quiet machine.** If any look is over 8 ms, the allowed fixes (in this order) are:
  1. Early-outs (skip a layer when `a < .002` across the layer: fade ends, hole-only ranges).
  2. Cheaper noise octaves on far layers (d > .6, 3 octaves).
  3. Cache each layer in its own texture, re-rendered only while it is growing or transitioning.

  Never change how a look looks to make budget.
- [ ] **Step 3: Contact sheet.** `sh tools/contact.sh out/` produces `out/contact.png` with all 12 looks plus the transition snaps.
- [ ] **Step 4: Commit** (`test: headless host test + contact sheet`).

### Task 7: Look review against the reference

**Files:** `data/effects/flight.effect` (tuning only)

- [ ] **Step 1: Screenshot the mockup.** Capture each look in look-reference.html at the same frame time (puppeteer, 1280×800 page, each canvas fullscreen) and lay the two side by side with `out/contact.png`.
- [ ] **Step 2: Fix every divergence.** Any mismatch in orientation, palette, density or a missing process is a port bug, so fix it to match the mockup.
- [ ] **Step 3: Apply the two tuning notes from the spec:**
  - **Meadow:** flowers must appear in ≥ 1 of the 7 layers in any 10-second window. Raise meadow's `prob_b` in og_looks only if needed, and update test_looks to match.
  - **Bluebonnet:** at speed 2 it must read as flowers, not a starfield. If it doesn't, lower the floret count per spike or raise the floret size; don't change the colours.
- [ ] **Step 4: Re-run the host test, `budget` included,** and regenerate the contact sheet. Commit (`tune: look parity with reference`).

### Task 8: Windows CI, release and README

**Files:**
- Create: `.github/workflows/build.yml`. Base it on Recur's minus Qt, SDL and the dock: core tests; plugin build against the OBS 33.0.1 import libs; a host test on WARP with `OG_NO_BUDGET=1` (cases `looks_render looks_distinct transition resize`); on a `v*` tag, attach `overgrowth-windows-x64.zip` (`overgrowth/{overgrowth.dll,data/}` + `install.ps1`).
- Modify: `README.md`. Cover: what it is; the 12 looks (one line each); controls and hotkeys; audio setup; install on macOS (`tools/install.sh`) and Windows (the `gh release download` one-liner, as in Recur's README); building.

- [ ] **Step 1: Create the GitHub repo `om-i-god/overgrowth` (public) and push main with git** (not gh, per the user's keychain setup).
- [ ] **Step 2: Push a CI run and wait for green.** Fix any D3D11 compile errors in the effects: `[unroll]`, reserved names, int-uniform branches.
- [ ] **Step 3: Tag `v0.1.0`** and confirm the release has the zip.
- [ ] **Step 4: Commit any README or workflow fixes.**

### Task 9: Install and hand over

- [ ] **Step 1: Install into OBS.** Run `sh tools/install.sh`. The user restarts OBS with Cmd-Q, then adds Sources → + → Overgrowth.
- [ ] **Step 2: Write `docs/show-checklist.md`** for the user to run on their own setup:
  - add the source and pick Desktop Audio (or the mixer input) as the audio source;
  - set hotkeys per look;
  - play a song and try a transition;
  - check on the projector at 720p.
- [ ] **Step 3: Update memory** (`project_overgrowth.md`) with status and commit.
