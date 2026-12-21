# Overgrowth v0.2 — pixel-art flight — design

Date: 2026-12-20. Status: direction approved by the user over three mockup rounds ("love it. lets do
more", then "lets get the plugin going").

## Intent

v0.1's smooth tunnel looks were rejected in OBS: "flying through a colon", "not detailed enough",
"cheap and vibecoded". The user approved a pixel-art replacement: an endless forward flight through
real landscapes, with a horizon, ground and sky and light ahead, rendered at low resolution through
small colour ramps with ordered dither. It must have "way more detail, way more options and way more
variation", and never the same horizon everywhere.

**The look's source of truth is `docs/superpowers/specs/pixel-reference.html`** (mockup v3). Port its
shader and its JS palette/grading tables verbatim; don't recompose them.

## Goals

- 18 places, as in the reference, each with its own horizon, layout and details: Old-growth forest,
  Birch grove, Pine ridge, Cypress river, Fern gully, Tall-grass prairie, Wildflower meadow, Poppy field,
  Bluebonnet hill, Snow forest, Hill Country oaks, Limestone falls, Desert bloom, Coastal dunes,
  Alpine lake, Sunflower field, Redwood giants, Mushroom hollow.
- Settings per source: **Place** (the 18, plus **Journey**: wanders the reference's neighbour graph
  about every 30 s of flight); **Time** (dawn, day, golden, dusk, night, plus **Drift**: slowly cycles);
  **Season** (spring, summer, autumn, winter); **Weather** (clear, mist, rain, snow, petals); Speed;
  Music; Hold; **Pixel size** (320×180, 480×270 default, 640×360 internal); the audio keys as v0.1.
- Changing place grows the new place in, object by object, along the flight path: the reference's
  Journey blend band, not a screen crossfade. Its length comes from the Transition setting. Changes
  to time, season and weather glide the palettes over about 3 s, interpolated on the CPU before
  upload.
- Audio, following the no-stutter rule. Music eases the flight speed (push, the v0.1 eased path, τ 0.6 s).
  The kick lifts the light: one eased ramp step brighter on sky and sun, about 40 ms attack. Shimmer
  strengthens the sway of grass and foliage. Ripple drives sway time, as in v0.1. Nothing cuts or shakes.
- Output: the internal frame is point-sampled up to the output (720p or 1080p, nearest neighbour,
  integer-aligned where it can be). No grain or tone pass on top of the dither.
- Budget: at most 8 ms GPU per frame at 480×270 on the show Mac (A18 Pro). D3D11 first-load
  compile under about 15 s on the CI runner (keep v0.1's lesson: uniform-bounded loops, no inlined
  per-place copies).
- Keep from v0.1: the source shell, og_audio and og_listen, settings writeback, hotkeys (next/prev
  place, per place), the procs, the host-test harness, Windows CI, the release zip.

## Non-goals

- The v0.1 tunnel looks are removed (the old effects stay in git history).
- No feedback/trails pass in v0.2.

## Anti-goals

- A dark centre, tube walls, wet or shiny relief, soft glow sprites, hairlines, or sub-pixel shimmer.
- The same horizon in two places.
- Any jolt: every change eases.

## Approaches

- **Port the mockup shader as one OBS effect (chosen).** The direction is approved and the reference
  is a single fragment shader with uniforms.
- Rewrite per place as separate effects: more files, more D3D compiles, and it drifts from the
  reference.
- Pre-rendered sprites/atlases: new art pipeline, against the procedural endless-variation goal.

## Game controller (phase 2, same release)

The approved controller design (`2026-12-19-overgrowth-controller-design.md`) carries over on top of
the pixel renderer, with these meanings:
- **Steer:** bends the path's meander. Camera x and heading follow the stick, then ease home.
- **Speed bend and Surge:** as designed.
- **Roll:** banks the camera.
- **Trails (L2):** becomes **Mist**, a fog bank swelling in while held.
- **Bloom (Y):** becomes a sun flare, the sky ramp stepped up and eased back.
- **D-pad ◀ ▶ and L / R:** step through places.
- **SELECT:** random place.
- **START:** Journey on or off.

Ownership, procs and the Recur hand-off are as designed. Phase 2 starts after phase 1 is reviewed.

## Left to the builder

- How the reference's per-place code is organised inside one effect (uniform switch tables, loops).
- Exact palette glide and kick constants within the ranges above.
- Host-test cases for the new renderer, covering every place, time, season and weather combination,
  distinctness, the place grow-in with no jolt, and budget.

## Builder-check answers (designer's calls)

1. **Verbatim vs budget.** Port it verbatim first. The mockup measured 3.3–8 ms at 480×270 on this Mac in
   Chrome. If the port is over budget, make only cuts that don't show: march steps, ranges, early-outs.
   Each cut is proven invisible by a side-by-side parity frame. A visible change goes to the user
   before it lands. The budget stays a WARN-level host case, as in v0.1.
2. **Place changes during a grow-in.** Use v0.1's rule: a request during an active band is deferred,
   and the latest request wins. A manual change with Journey off uses the same band ahead of the
   camera; it is never an instant swap. The controller's quick L/R uses the same band at a short
   length.
3. **Grow-in length is a distance.** The setting becomes **Grow-in**, 4–30 s, default 19 s. That is the
   mockup's 30 u band at base speed. Band length = setting × 1.6 u/s × the Speed setting, fixed when
   the band starts. Quick changes use 6 u. Journey's hold between changes stays the reference's 18 u.
4. **v0.1 compatibility.** The `look` setting migrates once to `place`:
   - frost → snow forest, lichen → mushroom hollow, roots → redwood giants, tide → coastal dunes
   - grass → tall-grass prairie, canopy → old-growth forest, fern → fern gully, oldgrowth → old-growth
     forest
   - meadow → wildflower meadow, poppy → poppy field, iris → wildflower meadow, bluebonnet →
     bluebonnet hill

   `autocycle_min` goes away: Journey replaces it, and a value above 0 migrates to Place = Journey.
   Hotkeys become `overgrowth.next` and `overgrowth.prev` (kept), `overgrowth.place.<id>` (new) and
   `overgrowth.journey`. Defaults follow the mockup: Old-growth forest, day, summer, clear.
5. **Host tests.** No full matrix. The cases:
   - every place renders non-blank at its default;
   - places are pairwise distinct;
   - each time, season and weather is exercised on 3 representative places;
   - grow-in and palette glides stay within the relative no-jolt bound (≤ 1.25 × the steady step, as
     v0.1);
   - budget is a WARN.

   **Parity:** headless Chrome renders the reference through `setView` at fixed parameters. The plugin
   renders the same parameters, and the mean absolute difference must be within a small threshold.
   It runs on the same Mac GPU, so the hashes agree. Spot-check about 12 combos.
6. **JS → C** is a verbatim translation. The shader's GLSL is the truth for terrain and path. The C
   `pathX` and `centerY` are checked against values dumped from the mockup within 1e-4. Particles are
   ported as written.
7. **Phase 2** is sketched only, and planned after phase 1's review. Roll rotates the view ray about
   the forward axis. Steer adds an eased offset to the camera's x and heading on top of `pathX`.
