# Overgrowth game controller for the v0.2 pixel flight: design addendum

Date: 2026-12-29. This updates `2026-12-19-overgrowth-controller-design.md`, which was approved for v0.1's
tunnel. v0.2 replaced the tunnel with a pixel-art landscape flight: no feedback (so no Trails), no tunnel
(so no Roll), and places plus time, season and weather instead of looks and Auto-cycle. Everything in
the original design carries over except the mapping and the flight hooks below. Approach C, the
`pad_owner` hand-off, the own SDL3 reader thread, targeting, the Recur mode cycle and the constraints all
stand. The user said "just dive in" (2026-12-28), so the mapping changes are controller rulings, listed for the
user at the end.

## Mapping (v0.2)

| Control | Does to Overgrowth |
| --- | --- |
| Left stick | **Steer**: the camera drifts sideways and up/down (skim the grass, rise over the canopy), eases home on release |
| Right stick ↔ | **Look**: the camera turns its head left/right, springs back |
| Right stick ↕ | **Speed bend**: up faster, down slows nearly to a drift (springs back) |
| R2 (hold) | **Surge**: forward burst, swells in and fades out like the music push |
| L2 (hold) | **Mist**: fog swells in while held, eases out on release |
| D-pad ◀ ▶ | previous / next place (grow-in) |
| D-pad ▲ ▼ | next / previous season |
| L / R | previous / next weather |
| A (right face) | **Flash**: a light hit, like a kick |
| X (top face) | **Hold** on / off (the existing Hold, eased) |
| Y (left face) | **Light bloom**: light shafts swell, ease back over ~1 s |
| B (bottom face) | **Home**: every bend glides back to rest |
| SELECT | random place (never the current one) |
| START | Journey on / off |
| L3 click | next time of day (dawn → day → golden → dusk → night → drift → dawn) |
| R3 click | **Keep speed**: the speed bend becomes the Speed setting |

SELECT and START act on release; pressed together they are the hand-off chord (with Recur) and do nothing
alone (without). Place, season, weather, time, Hold, Journey and Speed changes go through the existing
settings writeback, so the properties dialog stays true and every change uses the existing eased paths
(grow-in bands, 3 s glides, deferred, latest wins).

## Flight hooks (v0.2)

- Steer: lateral offset added to the camera x, ±~2.5 u; height offset added to camera y, from just above the
  ground to about +3 u. Clamped so the camera never enters the ground or a trunk line at the path centre.
- Look: yaw offset ±~0.35 rad added to `og_cam.yaw`. The horizon and backdrop follow, as they do for path yaw.
- Speed bend multiplies the Speed setting (0.25×–2.5×). Effective rate is clamped to [0.1 × setting, 7.5 × base].
  The existing rate-step cap (OG_RATE_STEP, ≤ ~4.6 % per 1/60 s) applies, so the ≤ 5 %/step bound holds.
- Surge adds to the push input of `og_world_drive` (max with music push) through the existing eased path.
- Mist adds to the fog uniforms (both fog terms) up to a thick bank, eased (attack ~0.3 s, release ~0.8 s).
- Bloom adds to `ray` (light shafts), decays ~1 s.
- Flash feeds the existing kick lift (flash input), so it flashes light only.
- All offsets enter the camera that both the shader and particles use, so particles stay consistent.
- No new persisted settings. (The v0.1 design's `steer_x`/`steer_y` and stick Keep for steer are dropped.)

## Recur side (v0.2)

Same as the original design. Recur's dock is now the round-13 performance panel. Overgrowth mode relabels
that panel's pad readout and shows the strip tag `PORTAL`. Recur work goes on a branch from Recur's local
main (b716ded), in its own worktree.

## Rulings (controller's calls)

1. Trails → Mist (L2): v0.2 has no feedback. Fog is the closest held, eased "smear".
2. Roll → Look (right stick ↔): rotating a 480×270 point-sampled image crawls and aliases. A yaw turn keeps
   the pixel grid.
3. Looks → places; Auto-cycle → Journey.
4. D-pad ▲▼ and L/R move from Speed and quick looks to season and weather. L3 moves from Keep-steer to time.
   Time, season and weather are the main show controls in v0.2, and Speed is still reachable by the right
   stick plus R3.
5. Steer becomes a camera move rather than a vanishing-point shift, because v0.2 has a real camera.
