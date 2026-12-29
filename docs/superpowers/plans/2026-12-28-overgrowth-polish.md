# Overgrowth v0.2.1 show polish: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close the open one-frame jumps left after v0.2.0, make a hotkey place change show much sooner, and win back GPU headroom, ahead of a live show on 2027-01-15 (usable by 2027-01-08).

**Architecture:** Changes stay inside the existing v0.2 structure: the glide logic in `src/obs/og_source.c`, the band/particle logic in `src/core/og_world.c`, the shader in `data/effects/pixel.effect`, and the headless host test `tools/og_host_test.c` with its worst-tile jump metric (`jumps`, `JUMP_SHARE` 0.20).

**Tech Stack:** C11, libobs 33, OBS effect files (GL on macOS, D3D11 on Windows), CMake, GitHub Actions windows-2022.

**Spec:** `docs/superpowers/specs/2026-12-20-overgrowth-pixel-design.md` (v0.2 design; this plan fixes its residuals). Reference look: `docs/superpowers/specs/pixel-reference.html`.

## Global Constraints

- No jolt: every visible change eases. Music eases motion; hits only flash light. The jump metric (`JUMP_SHARE` 0.20, worst tile's largest one-frame step as a share of its path) is the bar for every new case.
- The look at rest must not change: `tools/parity.sh` stays ≤ 0.02 on all combos and the 19 goldens in `tests/golden` stay as they are unless a task explicitly regenerates them with `tools/golden.sh` and says why.
- GPU budget: ≤ 8 ms per Draw at 480×270 on this Mac (host `budget` case). D3D11 first-load compile ≤ 180 s on CI.
- Effect rules: every HLSL local initialised; no uniform arrays (data textures only); no `[loop]`/`[branch]`; `pass` is a keyword; the GL-only `#ifdef _OPENGL` march must stay in sync with the D3D one (KEEP IN SYNC comment).
- Never launch or touch the user's OBS.app; never run GPU tests while OBS is open (`pgrep -x OBS`). Local builds -j2. Push with git, not gh. Public repo: no venue, band or device names. Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Full check before reporting: `cmake --build build -j2 && ctest --test-dir build` (host case is ~23 min; run it in the background and wait on its notification), `sh tools/install.sh`, then push the branch and run Windows CI (`gh workflow run build.yml --ref polish`, `gh run watch`), reporting run id and D3D compile time.

## Review Focus

1. Two or three settings changed within one 3 s glide (hotkeys mashed between songs). Expect each to land smoothly, the last one winning, never a snap. Owner: Task 1 `glide_chain`.
2. A setting changed while Drift is easing through dusk/dawn. Expect no first-frame jump in the sky. Owner: Task 1 `glide_drift`.
3. A hotkey place change during a Journey band or another grow-in. Expect it to queue and land as one band, still with no popped field. Owner: Task 2 (existing `band_spam`, `place_spam` must stay green).
4. Long show at high Speed (3) with music push. Expect the shorter lead not to show half-grown pop-in at the far edge. Owner: Task 2 `growin` at Speed 1 and 3.
5. Perf cuts that look identical in stills but shimmer in motion. Owner: Task 3 (parity + goldens + a `drift_rt`/`glide` rerun).

---

### Task 1: no snaps when changes overlap, Drift particles ease

**Files:**
- Modify: `src/obs/og_source.c` (glide start/chain, live frame_b night/azimuth), `src/core/og_world.c` (particle night/season gates), `tools/og_host_test.c` (new cases), `tests/test_world.c` (particle fade unit test)

**Interfaces:**
- Consumes: `og_glide_start`, `og_glide_take`, `f->night_e`, `f->az_e`, `og_particles_crossfade_ids`, `jumps_*`, `JUMP_SHARE`.
- Produces: host cases `glide_chain`, `glide_drift`, `drift_birds` registered in the case table; unchanged public settings.

- [ ] **Step 1: Write failing host cases.**
  - `glide_chain`: on old_growth, mushroom and cypress (ids 0, 17, 3), pinned `{"t":10}`, change season→winter, then 1.0 s later weather→snow, then 1.0 s later time→night; run 8 s. Worst share ≤ `JUMP_SHARE`. And the final frame equals (≤ 0.003 mean diff) a source set straight to winter/snow/night after it settles.
  - `glide_drift`: Drift on dunes and mushroom, start 0.05 before 3.5 and 4.5 (as `drift_rt`), and 1.0 s after crossing the midpoint change weather→rain; run 7 s. Worst share ≤ `JUMP_SHARE`.
  - `drift_birds`: Drift on meadow (6) with weather clear, unpinned flight at real speed through 3.5 and 4.5; the particle count used for birds and fireflies (exposed through the existing state/particle query the host test already reads, or a new `og_source` debug field the test reads) never changes by more than 25 % of its max in one frame.
  - Run them on the current code and record that `glide_chain` and `glide_drift` fail.
- [ ] **Step 2: Fix the chained glide.** A time/season/weather change arriving while `f->glide < 1` is stored as pending (latest wins) and starts when the current glide reaches 1, from the live old-settings frame as an idle start does. Remove the `from_frozen` path if nothing else needs it. Keep the latency: a pending change must start within one frame of the current glide ending.
- [ ] **Step 3: Fix the Drift first frame.** When the glide's live old frame (`frame_b`) is computed, set its `sun[0]` to `f->az_e`, `sun[2]` to `f->night_e`, and `xtra[2]` to `glow_w * f->night_e`, so the glide starts from what was on screen.
- [ ] **Step 4: Ease Drift particles.** Birds, fireflies and butterflies switch on `tp.night > .5` / season today (`og_world.c` particles). Make their counts follow a continuous weight (the eased night the source already keeps, passed into particle generation, or a per-particle hash against the weight, matching the `seaO` object-dissolve idea) so they thin out and fill in over ≥ 2 s. Fixed-state parity must not change (at night = 0 or 1 the set is identical to today). Add `tests/test_world.c::particles_night_fade`: at night weights 0, .5, 1 the bird count is max, between, 0 and fireflies the reverse.
- [ ] **Step 5:** Full check (Global Constraints). All three new cases pass, every existing case stays green, parity and goldens unchanged.
- [ ] **Step 6:** Commit and push.

### Task 2: hotkey place changes show sooner

**Files:**
- Modify: `src/core/og_world.c`, `src/core/og_world.h` (`OG_BAND_LEAD` and the blends it guards), `src/obs/og_source.c` if blends live there, `pixel.effect` only if a far-field blend must move to time-based easing, `tools/og_host_test.c`, `README.md`, `docs/show-checklist.md`

**Interfaces:**
- Consumes: `OG_BAND_LEAD` (70 u), `og_world_request_place`, `schedule_next`, growin's tile bound, `place_spam`, `band_spam`.
- Produces: a new `OG_BAND_LEAD` and new host case `hotkey_latency`.

- [ ] **Step 1: Write the failing case `hotkey_latency`:** at Speed 1, Grow-in 19, request a new place by hotkey/settings while idle; measure seconds until the first frame where the new place visibly differs (tile metric, any tile step > 0.02 attributable to the new band, or a flag the source exposes when the new band's first object is drawn). Bound: ≤ 8 s (today ~17.5 s). Record it failing.
- [ ] **Step 2: Shorten the lead.** The 70 u lead exists because some far lookups (backdrop at camZ+70, field to 42 u) read band weight at a distance and would pop if a band started closer. Make those far reads ease in over time from band start (e.g. multiply the far band weight by a 0→1 smoothstep over ~4 s of wall-time since band start) so the band can start at ≤ 30 u (first objects in ≤ 8 s at Speed 1). Choose the smallest lead the growin tile bound (Speed 1 enforced) and the new `glide`/`band` jump cases allow.
- [ ] **Step 3: Add a band jump case `band_rt`:** request a place change on old_growth→desert and meadow→snow at Speed 1 and Speed 3, unpinned flight, 40 s; worst share ≤ `JUMP_SHARE` at Speed 1 (warn only at Speed 3, matching growin's existing ruling).
- [ ] **Step 4: Fallback.** If no lead under 70 u passes `band_rt` and growin at Speed 1, keep 70 u, keep the cases, and report the measured numbers. Do not loosen `JUMP_SHARE`.
- [ ] **Step 5:** Update the README Place/Hotkeys timings and `docs/show-checklist.md` with the measured new numbers.
- [ ] **Step 6:** Full check. Commit and push.

### Task 3: GPU headroom

**Files:**
- Modify: `data/effects/pixel.effect`, possibly `src/obs/og_source.c` / `src/obs/og_pixel.h` (moving per-frame constants to the CPU), `tools/og_host_test.c` (budget bound)

**Interfaces:**
- Consumes: host `budget` case (per-place ms at 480×270), parity, goldens, `glide`, `drift_rt`, `glide_chain`.
- Produces: tightened budget assert.

- [ ] **Step 1:** Run `budget` and record per-place ms; profile the heaviest (redwood, meadow, sunflower) by disabling pieces in a scratch copy to find what costs most.
- [ ] **Step 2:** Cut cost without changing the image: hoist per-pixel work that is constant per frame or per column to the CPU or to the vertex stage, early-out march steps that cannot hit, cheaper hashes where parity shows no difference, skip object loops whose band weight is 0. Each cut keeps parity ≤ 0.02 and goldens within the CI limit 0.003.
- [ ] **Step 3:** Target worst place ≤ 7.0 ms average on this Mac. Tighten the `budget` case to fail above 7.5 ms (was 8). If 7.0 isn't reached, report the best reached and keep the bound at the measured worst + 0.3 ms.
- [ ] **Step 4:** Full check incl. Windows CI compile time (must stay ≤ 180 s; report it). Commit and push.
