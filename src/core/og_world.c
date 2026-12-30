/* og_world — the mockup's CPU half, a verbatim port of the JS in docs/superpowers/specs/pixel-reference.html
 * (tables generated from the reference's H([...]) ramps, TIMES and PLACES; functions ported line by line,
 * computed in double like the JS). See og_world.h. Deviations from the reference, all in the band/Journey
 * scheduling (see og_journey_tick and og_world_request_place):
 *  - Math.random -> a seeded xorshift32 in og_wstate.rng.
 *  - A band never starts closer than OG_BAND_LEAD (30 u) ahead of the camera, and every band weight is
 *    smoothstep(band0, band1, z) x og_band_ease: 0 when the band starts, rising to 1 over OG_BAND_EASE_S
 *    (4 s) of wall time. Several reads look past the band's start (the backdrop, the distant tint and the sea
 *    at cam.z+70, clouds at +40, the glow at +30, the field drawn out to ~42 u), so a band starting inside
 *    them would re-seed all of that in one frame; the ease fades it in instead. The reference's Journey
 *    starts the next band 12 u ahead (band[1]+18 when camZ passes band[1]+6) with no ease: that pop is what
 *    this replaces. (v0.2 kept the band 70 u out, past every read, so a request took ~17 s to show at
 *    Speed 1.) A band also ends only once its ease has been full for OG_BAND_SETTLE_S (1 s), so a short band
 *    at a high rate never steps, nor does the per-second cloud-cover dissolve (COVW) that follows its change.
 *    The lead grows at a high flight rate (rate x OG_BAND_EASE_S x 1.2: Speed 3 with the full music push), so
 *    the camera never reaches a band before its ease is full; at Speed 1 it is always OG_BAND_LEAD.
 *    Journey keeps v0.2's pace: it plans its next place at least OG_JOURNEY_LEAD (70 u) ahead, but starts that
 *    band only once it is a band's lead ahead (jnext / jnext_z), so until then a place key starts at once.
 *  - Band length is the Grow-in distance (growin_s * 1.6 * speed; the reference's fixed 30 u ~ 19 s).
 *  - journeyTick's time advance is og_time_drift (Time = Drift is its own setting in the plugin).
 *  - setJourney(false) lets the scheduled band finish instead of cancelling it (a pop).
 *  - A place request during a band is deferred (latest wins) and starts when the band ends; the reference
 *    swapped instantly with Journey off and re-scheduled 50 u ahead with it on. */
#include "og_world.h"
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef struct og_time_def {
	const char *n;
	uint32_t sky[6], cloud[6];
	float tint[3], lift[3];
	float sat, el, az, night, cov, ray, fog[2];
} og_time_def;

typedef struct og_place_def {
	const char *id, *n;
	float p[OG_NPARAM][4];
	float bk[4], bk2[4], hz;
	uint32_t tint[3];
	const uint32_t *ground, *grass, *water;
	float cl[4], cf, fb;
	int glow;
	float sea;
	int snow;
} og_place_def;

/* ---- tables (verbatim from the reference) -------------------------------------------------------- */
static const uint32_t G_FOREST[6] = {0x121a0e, 0x22301a, 0x3a4a24, 0x5a6a2e, 0x86913a, 0xb6b85a};
static const uint32_t G_MEADOW[6] = {0x14280f, 0x24441a, 0x3a6624, 0x5a8a2e, 0x86b03e, 0xbed664};
static const uint32_t G_PRAIRIE[6] = {0x2e2a10, 0x4e4618, 0x746a26, 0x9c8c36, 0xc4b04c, 0xe8d67e};
static const uint32_t G_BANK[6] = {0x14200f, 0x283618, 0x3e5222, 0x5e702c, 0x86923a, 0xb4b85a};
static const uint32_t G_PINE[6] = {0x1a160e, 0x30281a, 0x4a3e26, 0x6a5a32, 0x8e7c44, 0xb8a462};
static const uint32_t SNOW[6] = {0x4a5a8a, 0x7086b4, 0x9cb2d8, 0xc4d6f0, 0xe6f0fc, 0xffffff};
static const uint32_t GR_FOREST[6] = {0x0e2410, 0x1c4018, 0x2e6222, 0x4a8a2a, 0x7cb43a, 0xc0dc6a};
static const uint32_t GR_MEADOW[6] = {0x123a12, 0x22601c, 0x38862a, 0x5aac34, 0x90d048, 0xd0f07a};
static const uint32_t GR_PRAIRIE[6] = {0x2e3812, 0x506018, 0x7a8424, 0xa8a432, 0xd2c44c, 0xf2e68a};
static const uint32_t GR_GOLD[6] = {0x3a2a0e, 0x644818, 0x946c22, 0xc09432, 0xe4bc4c, 0xfae08a};
static const uint32_t GR_STRAW[6] = {0x3a3024, 0x5e4e38, 0x86724e, 0xac9a6c, 0xd0c094, 0xf0e6c4};
static const uint32_t GR_SPRING[6] = {0x1a4a14, 0x2e7420, 0x4a9e2a, 0x74c438, 0xa8e04e, 0xe0f88a};
static const uint32_t W_RIVER[6] = {0x082430, 0x0f4450, 0x1a6670, 0x2f8c90, 0x6ab8b0, 0xc8eee0};
static const uint32_t W_CREEK[6] = {0x0a2238, 0x12405a, 0x1e6480, 0x3a8ca8, 0x7cc0d4, 0xd4f2f8};
static const uint32_t ICE[6] = {0x2e4a74, 0x4a6e9c, 0x7496c4, 0xa2c0e0, 0xd0e4f6, 0xffffff};
static const uint32_t BARK[6] = {0x1f130e, 0x3a2316, 0x5c3a22, 0x85572f, 0xb07c44, 0xd6a868};
static const uint32_t BIRCH[6] = {0x2a2626, 0x5b5450, 0x9c958c, 0xcfcac0, 0xece8de, 0xffffff};
static const uint32_t LEAF[4][6] = {
 {0x1d3f1c, 0x2f6a24, 0x4f9a2c, 0x7dc23a, 0xb2e05a, 0xe4f59a},
 {0x0f2a17, 0x1d4a20, 0x2f6e28, 0x4f9a2e, 0x86c23a, 0xcde36a},
 {0x3a0f0c, 0x7a1e12, 0xb8401a, 0xe2721f, 0xf5a62b, 0xffd65a},
 {0x2a1810, 0x4a2a18, 0x6e4024, 0x8e5a32, 0xae7a48, 0xcca066}};
static const uint32_t PINE[6] = {0x081a17, 0x10302a, 0x1a4a3a, 0x2a6a4a, 0x4a8c58, 0x86b46a};
static const uint32_t CYP[4][6] = {
 {0x12301a, 0x22542a, 0x3c7a30, 0x64a03a, 0x96c852, 0xd0e888},
 {0x0e2a1a, 0x1c4a26, 0x356b2c, 0x5a8c34, 0x8cb44a, 0xc4d878},
 {0x3a160c, 0x6e2a12, 0xa3461c, 0xcc6a2a, 0xe89848, 0xf6c87a},
 {0x2a1a12, 0x4a2c1c, 0x6a3e26, 0x8a5636, 0xa8744c, 0xc69a6e}};
static const uint32_t MOSS[6] = {0x2c3428, 0x4a5642, 0x6e7a62, 0x949e84, 0xb9c0a6, 0xdde2cc};
static const uint32_t FERN[4][6] = {
 {0x123012, 0x1f5a20, 0x32862c, 0x52ae38, 0x88d44c, 0xc6f07a},
 {0x0c2612, 0x17461c, 0x26702a, 0x3f9a34, 0x70c444, 0xb6e66a},
 {0x3a1a0c, 0x6e3412, 0xa8581e, 0xd0862e, 0xe8b04a, 0xf6d880},
 {0x2a1a10, 0x4a2e18, 0x6e4626, 0x8e6236, 0xae844e, 0xccaa72}};
static const uint32_t POPPY[6] = {0x3a0610, 0x7a0e14, 0xc01a16, 0xec3a1a, 0xff7a2a, 0xffc070};
static const uint32_t BONNET[6] = {0x0e1450, 0x1f2e96, 0x3352d0, 0x5a80f0, 0xa8c4ff, 0xffffff};
static const uint32_t CONE[6] = {0x3a0c3a, 0x6e1a5e, 0xa8307e, 0xd8569c, 0xf08cbe, 0xffc8e0};
static const uint32_t DAISY[6] = {0x5a5a8a, 0x9a9ac0, 0xcfd0e6, 0xeeeef6, 0xffffff, 0xfffbe0};
static const uint32_t FIRE[6] = {0x4a0a0a, 0x961414, 0xd82a14, 0xf45a1a, 0xffa82a, 0xffe060};
static const uint32_t GOLD[6] = {0x2a1408, 0x5a2c0e, 0x8a4a14, 0xc47a1e, 0xf0b02a, 0xffe46a};
static const uint32_t BLOSSOM[6] = {0x5a1a3a, 0x9a2e62, 0xd0508e, 0xf07cb4, 0xffb0d4, 0xffe6f2};
static const uint32_t ROCK[6] = {0x1e1e24, 0x3a3a42, 0x5a5a62, 0x808088, 0xa8a8ae, 0xd0d0d4};
static const uint32_t DIRT[6] = {0x2a1a10, 0x4a2e18, 0x6e4626, 0x966236, 0xbc8a50, 0xe0b878};
static const uint32_t LIFE[6] = {0x141018, 0x3a2a30, 0xf07a10, 0x1a0e08, 0xfff27a, 0x9ad83a};
static const uint32_t LIME[6] = {0x3a3226, 0x6a5c44, 0x9c8a68, 0xc8b48c, 0xe6d6b0, 0xfbf0d6};
static const uint32_t SAND[6] = {0x5a4224, 0x8a6a3c, 0xb8945a, 0xdcb97c, 0xf0d6a0, 0xfff0cc};
static const uint32_t CACT[6] = {0x1a2e1a, 0x2e4a26, 0x4a6a32, 0x6e8c40, 0x9cb058, 0xcad488};
static const uint32_t SUNF[6] = {0x5a2a06, 0xa8520a, 0xe88a10, 0xffb81a, 0xffd84a, 0xfff08a};
static const uint32_t CAP[6] = {0x3a0a0e, 0x7a1418, 0xc02424, 0xe85a3a, 0xf4a07a, 0xfff0e0};
static const uint32_t GLOW[6] = {0x0a3a4a, 0x0e6a7a, 0x1aa8b0, 0x3ae0d0, 0x9affe8, 0xeafffa};
static const uint32_t REDW[6] = {0x2a0e08, 0x561c10, 0x86301a, 0xb04a26, 0xd4723e, 0xeea068};
static const uint32_t CEDAR[6] = {0x0a1e1c, 0x14342e, 0x20503e, 0x30684a, 0x4a8458, 0x78a870};
static const uint32_t FUNGI[6] = {0x2a1a0e, 0x5a3a1c, 0x8a6030, 0xb88a4a, 0xdcb470, 0xf6e0a8};
static const uint32_t W_CLEAR[6] = {0x0a2a22, 0x12483a, 0x1e6a52, 0x3a9478, 0x7ccaa8, 0xdcf8e8};
static const uint32_t W_SEA[6] = {0x08203e, 0x0e3a64, 0x165a8a, 0x2a82aa, 0x6ab8d0, 0xe8fbff};
static const uint32_t W_ALPINE[6] = {0x0a1e3a, 0x123a5e, 0x1e5a84, 0x3a80a8, 0x86b8d4, 0xe6f6ff};
static const uint32_t G_DESERT[6] = {0x3a2418, 0x6a4430, 0x9a6a48, 0xc49468, 0xe2bc8e, 0xf6e0bc};
static const uint32_t G_HILL[6] = {0x2a2414, 0x4a4022, 0x706234, 0x9a8a4a, 0xc4b268, 0xe6d89a};
static const uint32_t G_ALPINE[6] = {0x1e2228, 0x363c40, 0x545a58, 0x767c70, 0x9aa08c, 0xc8ccb4};
static const uint32_t G_RED[6] = {0x1a0e0a, 0x341a12, 0x52281a, 0x743a24, 0x985434, 0xbc7c52};
static const uint32_t G_MUSH[6] = {0x0c160c, 0x182a14, 0x26401c, 0x3a5a24, 0x56782e, 0x80a040};
static const uint32_t GR_SORREL[6] = {0x0e3014, 0x1a5a20, 0x2a8a2c, 0x48b43a, 0x80dc52, 0xc8f888};
static const uint32_t GR_DUNE[6] = {0x3a3a1e, 0x5e5a2e, 0x868040, 0xaca456, 0xd2c87a, 0xf0e8a8};
static const uint32_t GR_DESERT[6] = {0x3a3418, 0x5e5426, 0x847838, 0xaa9c4e, 0xcec070, 0xece0a0};
static const og_time_def TIMES[5] = {
 {"dawn", {0x2d3f7a, 0x5d5fa8, 0xb0729f, 0xf0948a, 0xffc98f, 0xfff1cf}, {0x6c5a8f, 0xa8739a, 0xe199a0, 0xf7c0a6, 0xffe0c4, 0xfff4e6}, {1.0f, 0.86f, 0.92f}, {0.03f, 0.0f, 0.05f}, 1.08f, 0.06f, -0.3f, 0.0f, 0.55f, 0.7f, {8.0f, 46.0f}},
 {"day", {0x2f6fd0, 0x4f93e6, 0x7db8f2, 0xaedaf7, 0xe3f4fb, 0xfffbe8}, {0x7d9cc4, 0xa7c0dc, 0xcfdeee, 0xeaf2f8, 0xffffff, 0xffffff}, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 1.06f, 0.34f, 0.28f, 0.0f, 0.45f, 0.45f, {10.0f, 46.0f}},
 {"golden", {0x3d5a9e, 0x7b79b8, 0xe0927a, 0xf7b25e, 0xffd77a, 0xfff4c2}, {0x8a6f8f, 0xc9888a, 0xf0ab84, 0xffd09a, 0xffe8bf, 0xfff6e0}, {1.12f, 0.93f, 0.7f}, {0.04f, 0.01f, 0.0f}, 1.16f, 0.1f, 0.12f, 0.0f, 0.5f, 1.0f, {8.0f, 46.0f}},
 {"dusk", {0x1d1d4f, 0x3f2c73, 0x82407f, 0xd0577a, 0xf6865f, 0xffd08a}, {0x3a2c5e, 0x6b3c70, 0xa3507a, 0xe0757a, 0xf7a684, 0xffd9a8}, {0.8f, 0.62f, 0.86f}, {0.03f, 0.0f, 0.07f}, 1.12f, 0.015f, -0.12f, 0.0f, 0.55f, 0.35f, {7.0f, 44.0f}},
 {"night", {0x070b24, 0x0f1a45, 0x1c2f6b, 0x2d4a86, 0x5672a8, 0xdfe8ff}, {0x141f45, 0x22305e, 0x33467a, 0x4a6194, 0x6a83b0, 0x9fb4d8}, {0.32f, 0.42f, 0.74f}, {0.015f, 0.03f, 0.08f}, 1.25f, 0.27f, 0.22f, 1.0f, 0.3f, 0.0f, {6.0f, 40.0f}},
};
static const og_place_def PLACES[OG_NPLACES] = {
 {"old_growth", "Old-growth forest",
  {{0.95f, 0.04f, 0.04f, 0.0f}, {0.75f, 0.35f, 0.25f, 0.12f}, {0.35f, 0.32f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.35f, 0.8f}, {1.3f, 1.15f, 0.5f, 0.0f}, {0.8f, 0.0f, 0.6f, 0.85f}, {0.4f, 0.3f, 0.15f, 0.15f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.05f, 0.06f, 0.0f, 0.06f}, {1.0f, 0.2f, 0.0f, 1.4f}, -0.09f, {0x7a9ac0, 0x3e6e64, 0x1f4a34}, G_FOREST, GR_FOREST, W_CREEK,
  {0.7f, 0.3f, 0.0f, 0.0f}, 0.2f, 0.0f, 0, 0.0f, 0},
 {"birch", "Birch grove",
  {{0.08f, 0.62f, 0.0f, 0.0f}, {0.45f, 0.25f, 0.1f, 0.3f}, {0.75f, 0.38f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.25f, 0.6f}, {1.2f, 1.15f, 0.3f, 0.0f}, {0.45f, 0.12f, 0.3f, 0.2f}, {0.2f, 0.5f, 0.15f, 0.15f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.07f, 0.035f, 0.0f, 0.03f}, {1.0f, 0.1f, 0.0f, 0.8f}, -0.02f, {0x8aa8c8, 0x5a8a7a, 0x3a6648}, G_FOREST, GR_FOREST, W_CREEK,
  {0.3f, 0.1f, 0.7f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"pine", "Pine ridge",
  {{0.0f, 0.04f, 0.85f, 0.0f}, {0.2f, 0.2f, 0.6f, 0.08f}, {0.4f, 0.28f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.5f, 1.5f}, {1.4f, 1.6f, 0.1f, 0.0f}, {0.6f, 0.0f, 0.0f, 0.3f}, {0.3f, 0.3f, 0.4f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.2f, 0.04f, 1.0f, 0.025f}, {0.0f, 0.15f, 0.0f, 1.0f}, 0.06f, {0x6a84b0, 0x3e6474, 0x1e4440}, G_PINE, GR_FOREST, W_CREEK,
  {0.8f, 0.4f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"cypress", "Cypress river",
  {{0.06f, 0.0f, 0.0f, 0.95f}, {0.3f, 0.3f, 0.05f, 0.12f}, {0.45f, 0.35f, 0.0f, 0.0f}, {1.0f, 2.6f, 0.45f, 0.15f}, {2.9f, 0.55f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.2f, 0.4f}, {0.4f, 0.3f, 0.1f, 0.2f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.0f, 0.012f, 2.0f, 0.035f}, {3.0f, 0.25f, 0.0f, 2.5f}, -0.05f, {0x88a8b8, 0x5a8470, 0x2e5a40}, G_BANK, GR_FOREST, W_RIVER,
  {0.6f, 0.0f, 0.0f, 0.0f}, 0.0f, 0.35f, 0, 0.0f, 0},
 {"gully", "Fern gully",
  {{0.5f, 0.06f, 0.0f, 0.0f}, {1.0f, 0.3f, 0.6f, 0.08f}, {0.3f, 0.28f, 0.0f, 0.0f}, {1.0f, 0.55f, 1.5f, 0.7f}, {1.2f, 0.95f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.3f, 1.0f}, {0.3f, 0.3f, 0.2f, 0.2f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.03f, 0.05f, 0.0f, 0.03f}, {2.0f, 0.3f, 0.0f, 1.0f}, -0.16f, {0x7a9ab8, 0x46746a, 0x24503a}, G_FOREST, GR_FOREST, W_CREEK,
  {0.3f, 0.6f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"prairie", "Tall-grass prairie",
  {{0.012f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.04f, 0.02f, 0.14f}, {1.0f, 1.1f, 0.0f, 0.1f}, {0.9f, 0.0f, 0.0f, 0.45f}, {0.0f, 1.45f, 0.0f, 0.0f}, {0.0f, 0.15f, 0.0f, 0.0f}, {0.35f, 0.15f, 0.2f, 0.3f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.75f, 0.0f, 0.0f, 0.0f}},
  {0.022f, 0.006f, 3.0f, 0.0f}, {2.0f, 0.1f, 0.0f, 0.6f}, -0.01f, {0x9ab4cc, 0xa8a060, 0x5a6a3a}, G_PRAIRIE, GR_PRAIRIE, W_CREEK,
  {0.5f, 0.0f, 0.0f, 0.85f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"meadow", "Wildflower meadow",
  {{0.018f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.05f, 0.03f, 0.95f}, {0.85f, 0.4f, 0.12f, 0.18f}, {0.7f, 0.0f, 0.35f, 1.1f}, {0.0f, 1.05f, 0.0f, 0.0f}, {0.0f, 0.95f, 0.0f, 0.0f}, {0.3f, 0.3f, 0.15f, 0.25f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.09f, 0.085f, 0.0f, 0.02f}, {1.0f, 0.12f, 0.0f, 1.6f}, -0.05f, {0x90acc8, 0x6a9458, 0x3a6a3a}, G_MEADOW, GR_MEADOW, W_CREEK,
  {0.95f, 0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"poppy", "Poppy field",
  {{0.008f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.03f, 0.02f, 1.0f}, {0.6f, 0.3f, 1.0f, 0.0f}, {0.07f, 0.0f, 0.0f, 0.5f}, {0.0f, 1.7f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.2f, 0.6f, 0.1f, 0.1f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.0f, 0.02f, 0.0f, 0.014f}, {3.0f, 0.15f, 0.0f, 0.5f}, 0.13f, {0x98b0c8, 0x7a9a5a, 0x4a6a3a}, G_MEADOW, GR_MEADOW, W_CREEK,
  {0.2f, 0.4f, 0.65f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"bluebonnet", "Bluebonnet hill",
  {{0.02f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.03f, 0.05f, 1.0f}, {0.6f, 0.3f, 0.0f, 1.0f}, {0.22f, 0.0f, 0.9f, 2.2f}, {0.0f, 1.1f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.1f, 0.9f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.045f, 0.05f, 0.0f, 0.02f}, {2.0f, 0.12f, 0.0f, 1.8f}, -0.04f, {0x8aaad0, 0x5a8a60, 0x36603a}, G_MEADOW, GR_MEADOW, W_CREEK,
  {0.75f, 0.2f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"snow", "Snow forest",
  {{0.0f, 0.3f, 0.8f, 0.0f}, {0.0f, 0.1f, 0.35f, 0.0f}, {0.25f, 0.22f, 0.0f, 0.0f}, {0.0f, 2.3f, 0.3f, 0.5f}, {2.5f, 1.2f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.15f, 0.05f, 1.0f, 0.03f}, {0.0f, 0.2f, 0.0f, 1.0f}, 0.03f, {0xc0d0e8, 0x8aa4c4, 0x4a6a7a}, SNOW, GR_STRAW, ICE,
  {0.2f, 0.7f, 0.3f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 1},
 {"hill_country", "Hill Country oaks",
  {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.1f, 0.55f, 0.25f}, {0.9f, 0.45f, 0.0f, 0.35f}, {0.5f, 0.0f, 0.2f, 1.6f}, {0.0f, 1.15f, 0.0f, 0.0f}, {0.0f, 0.4f, 0.0f, 0.0f}, {0.1f, 0.2f, 0.2f, 0.5f}, {0.4f, 0.32f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.4f, 1.0f, 0.0f, 0.0f}},
  {0.04f, 0.07f, 0.0f, 0.022f}, {1.0f, 0.15f, 0.0f, 2.2f}, 0.03f, {0x8aa4c8, 0x7a8a58, 0x2e4a30}, G_HILL, GR_PRAIRIE, W_CLEAR,
  {0.85f, 0.2f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"falls", "Limestone falls",
  {{0.15f, 0.0f, 0.0f, 0.5f}, {0.7f, 0.2f, 0.45f, 0.15f}, {0.3f, 0.3f, 0.0f, 0.0f}, {1.0f, 0.9f, 1.2f, 0.3f}, {1.4f, 0.95f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.2f, 0.7f}, {0.3f, 0.3f, 0.2f, 0.2f}, {0.0f, 0.12f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}},
  {0.03f, 0.05f, 0.0f, 0.03f}, {2.0f, 0.25f, 0.0f, 1.0f}, -0.12f, {0x88a8c0, 0x5a8070, 0x2e5a3a}, LIME, GR_FOREST, W_CLEAR,
  {0.5f, 0.3f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"desert", "Desert bloom",
  {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.02f, 0.1f, 0.3f}, {0.22f, 0.22f, 0.0f, 0.12f}, {0.65f, 0.0f, 0.15f, 0.9f}, {0.8f, 1.2f, 0.0f, 0.0f}, {0.0f, 0.3f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.3f, 0.5f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.3f, 0.1f, 0.18f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.2f, 0.0f, 0.0f, 0.0f}},
  {0.13f, 0.05f, 3.0f, 0.0f}, {0.0f, 0.08f, 1.0f, 0.8f}, 0.02f, {0x9a6ec0, 0xc47a5a, 0x7a6a3a}, G_DESERT, GR_DESERT, W_CLEAR,
  {0.0f, 0.85f, 0.0f, 0.45f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"dunes", "Coastal dunes",
  {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.04f, 0.0f, 0.1f}, {0.75f, 0.55f, 0.0f, 0.0f}, {0.3f, 0.0f, 0.0f, 0.35f}, {0.0f, 1.1f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.5f, 0.0f, 0.5f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, {0.8f, 0.0f, 0.0f, 0.0f}},
  {0.0f, 0.035f, 3.0f, 0.0f}, {3.0f, 0.2f, 0.0f, 0.6f}, 0.0f, {0xa8c4d8, 0xc8b88a, 0x7a8a5a}, SAND, GR_DUNE, W_SEA,
  {0.5f, 0.0f, 0.0f, 0.0f}, 0.0f, 0.55f, 0, 1.0f, 0},
 {"alpine", "Alpine lake",
  {{0.0f, 0.0f, 0.75f, 0.0f}, {0.0f, 0.15f, 0.8f, 0.5f}, {0.4f, 0.25f, 0.0f, 0.0f}, {1.0f, 5.0f, 0.6f, 0.6f}, {5.3f, 0.75f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.3f, 0.4f, 0.4f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}},
  {0.27f, 0.05f, 1.0f, 0.03f}, {0.0f, 0.1f, 0.0f, 1.2f}, -0.02f, {0x8aa0c8, 0x50707a, 0x1e4038}, G_ALPINE, GR_FOREST, W_ALPINE,
  {0.8f, 0.3f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"sunflower", "Sunflower field",
  {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.2f}, {0.6f, 0.35f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f, 0.5f}, {0.9f, 1.1f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f, 0.0f}, {0.2f, 0.4f, 0.0f, 0.4f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.03f, 0.03f, 0.0f, 0.015f}, {1.0f, 0.1f, 0.0f, 0.8f}, -0.14f, {0x98b4cc, 0x7a9a50, 0x4a6a30}, G_MEADOW, GR_MEADOW, W_CREEK,
  {0.9f, 0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, 0, 0.0f, 0},
 {"redwood", "Redwood giants",
  {{0.12f, 0.0f, 0.0f, 0.0f}, {0.9f, 0.15f, 0.2f, 0.05f}, {0.9f, 0.12f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.3f, 0.9f}, {1.6f, 1.2f, 0.0f, 0.0f}, {0.6f, 0.0f, 0.3f, 0.6f}, {0.2f, 0.6f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.9f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}},
  {0.0f, 0.0f, 3.0f, 0.0f}, {3.0f, 0.6f, 0.0f, 1.0f}, -0.18f, {0x7a90a0, 0x3e5a50, 0x1e3a2c}, G_RED, GR_SORREL, W_CREEK,
  {0.0f, 0.3f, 0.0f, 0.0f}, 0.42f, 0.8f, 0, 0.0f, 0},
 {"mushroom", "Mushroom hollow",
  {{0.55f, 0.05f, 0.0f, 0.0f}, {0.5f, 0.1f, 0.15f, 0.1f}, {0.4f, 0.2f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.3f, 0.5f}, {1.0f, 0.55f, 0.0f, 0.0f}, {0.3f, 0.0f, 0.6f, 1.0f}, {0.4f, 0.3f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 0.0f}},
  {0.03f, 0.06f, 0.0f, 0.05f}, {1.0f, 0.4f, 0.0f, 1.4f}, 0.08f, {0x6a7aa0, 0x3a5a4a, 0x1a3a24}, G_MUSH, GR_FOREST, W_CREEK,
  {0.2f, 0.0f, 0.5f, 0.0f}, 0.3f, 0.0f, 1, 0.0f, 0},
};

static const uint32_t GREY[6] = {0x3a4658, 0x56647a, 0x76849a, 0x98a4b6, 0xbcc6d2, 0xe2e8ee}; /* buildPalette's grey */

/* neighbours that make sense: meadow<->prairie<->bluebonnet<->poppy, forest<->redwood<->mushroom,
 * creek<->falls<->gully, desert<->hill country (-1 ends a row) */
static const int NEXT[OG_NPLACES][6] = {
	{1, 16, 17, 4, 2, -1}, {0, 2, 6, 9, -1},    {1, 9, 14, 0, -1}, {4, 11, 0, 10, 13, -1}, {11, 3, 0, 17, -1},
	{6, 8, 10, 15, -1},    {5, 7, 8, 1, 15, -1}, {6, 8, 15, -1},    {6, 7, 5, 10, -1},      {2, 14, 1, -1},
	{8, 5, 12, 11, 3, -1}, {4, 3, 10, -1},      {10, 13, -1},      {12, 3, 5, -1},         {2, 9, -1},
	{5, 6, 7, -1},         {0, 17, -1},         {0, 16, 4, -1}};

static const char *SEASONS[OG_NSEASONS] = {"spring", "summer", "autumn", "winter"};
static const char *WEATHERS[OG_NWEATHERS] = {"clear", "mist", "rain", "snow", "petals"};

/* ---- ids ------------------------------------------------------------------------------------------ */

const char *og_place_id(int i) { return i >= 0 && i < OG_NPLACES ? PLACES[i].id : NULL; }
const char *og_place_name(int i) { return i >= 0 && i < OG_NPLACES ? PLACES[i].n : NULL; }
const char *og_time_id(int i) { return i >= 0 && i < OG_NTIMES ? TIMES[i].n : NULL; }
const char *og_season_id(int i) { return i >= 0 && i < OG_NSEASONS ? SEASONS[i] : NULL; }
const char *og_weather_id(int i) { return i >= 0 && i < OG_NWEATHERS ? WEATHERS[i] : NULL; }

int og_place_find(const char *id)
{
	for (int i = 0; id && i < OG_NPLACES; i++)
		if (!strcmp(id, PLACES[i].id))
			return i;
	return -1;
}
int og_time_find(const char *id)
{
	for (int i = 0; id && i < OG_NTIMES; i++)
		if (!strcmp(id, TIMES[i].n))
			return i;
	return -1;
}
int og_season_find(const char *id)
{
	for (int i = 0; id && i < OG_NSEASONS; i++)
		if (!strcmp(id, SEASONS[i]))
			return i;
	return -1;
}
int og_weather_find(const char *id)
{
	for (int i = 0; id && i < OG_NWEATHERS; i++)
		if (!strcmp(id, WEATHERS[i]))
			return i;
	return -1;
}

/* ---- helpers -------------------------------------------------------------------------------------- */

static double clampd(double x, double lo, double hi) { return x >= lo ? (x <= hi ? x : hi) : (x < lo ? lo : 0); } /* NaN -> 0 */

static double ss(double a, double b, double x)
{
	double t = (x - a) / (b - a);
	t = t < 0 ? 0 : (t > 1 ? 1 : t);
	return t * t * (3 - 2 * t);
}

/* the band weight at world z: smoothstep across the band, eased in from the band's start (og_band_ease) */
static double band_w(const og_wstate *s, double z) { return ss(s->band0, s->band1, z) * og_band_ease(s); }
static void hexc(uint32_t v, double o[3])
{
	o[0] = ((v >> 16) & 255) / 255.0;
	o[1] = ((v >> 8) & 255) / 255.0;
	o[2] = (v & 255) / 255.0;
}
static void mixc(const double a[3], const double b[3], double t, double o[3])
{
	for (int i = 0; i < 3; i++)
		o[i] = a[i] + (b[i] - a[i]) * t;
}
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

float og_band_ease(const og_wstate *s)
{
	float t = s->band_age / OG_BAND_EASE_S;
	t = t < 0 ? 0 : (t > 1 ? 1 : t);
	return t * t * (3 - 2 * t);
}

void og_world_init(og_wstate *s, unsigned seed)
{
	memset(s, 0, sizeof(*s));
	s->place = s->placeB = 0;
	s->time = 1;
	s->season = 1;
	s->weather = 0;
	s->speed = 1;
	s->camZ = 300;
	s->T = 0;
	s->band0 = OG_BAND_NONE;
	s->band1 = OG_BAND_NONE + 1;
	s->rng = seed ? seed : 0x9e3779b9u;
	for (int i = 0; i < 4; i++)
		s->recent[i] = -1;
	s->pending = -1;
	s->jnext = -1;
	s->growin_s = 19;
	s->band_age = OG_BAND_EASE_S + OG_BAND_SETTLE_S;
	s->music_gate = 1;
	s->rate = (float)OG_BASE;
	s->sway = 1;
	s->pad.speed_mul = 1;
}

/* ---- params, path, terrain, camera ---------------------------------------------------------------- */

static void season_params(const og_place_def *pl, int season, float p[OG_NPARAM][4])
{
	memcpy(p, pl->p, sizeof(pl->p));
	if (season == 0)
		p[1][3] *= 1.25f;
	if (season == 2)
		p[1][3] *= .45f;
	if (season == 3) {
		p[1][3] *= .05f;
		p[1][0] *= .5f;
		p[2][1] *= .6f;
	}
}

static const og_place_def *place_a(const og_wstate *s) { return &PLACES[clampi(s->place, 0, OG_NPLACES - 1)]; }
static const og_place_def *place_b(const og_wstate *s) { return &PLACES[clampi(s->placeB, 0, OG_NPLACES - 1)]; }

void og_world_params(const og_wstate *s, float pa[OG_NPARAM][4], float pb[OG_NPARAM][4])
{
	season_params(place_a(s), s->season, pa);
	season_params(place_b(s), s->season, pb);
}

/* pAt: the params blended across the band at world z */
static void p_at(const og_wstate *s, double z, const float pa[][4], const float pb[][4], double p[OG_NPARAM][4])
{
	double w = band_w(s, z);
	for (int i = 0; i < OG_NPARAM; i++)
		for (int j = 0; j < 4; j++)
			p[i][j] = pa[i][j] + ((double)pb[i][j] - pa[i][j]) * w;
}

/* one entry of pAt (the same arithmetic as p_at, for the hot paths that read only a few) */
#define PV(i, j) (pa[i][j] + ((double)pb[i][j] - pa[i][j]) * w_)

static double path_x(double z) { return 2.2 * sin(z * .021) + 1.1 * sin(z * .047 + 1.3) + .5 * sin(z * .093 + 2.1); }
static double gz(double z) { return 1.3 * sin(z * .017 + .5) + .6 * sin(z * .041 + 2) + .25 * sin(z * .11 + 1); }
float og_path_x(double z) { return (float)path_x(z); }
float og_gz(double z) { return (float)gz(z); }

static double ledge(double z)
{
	double u = z / 7, k = floor(u), f = u - k, c = fmod(fmod(k, 6) + 6, 6);
	return c < 4.5 ? (c + ss(.9, .97, f)) * .26 : 1.3 * (1 - ss(0, 1, f));
}

static double center_y(const og_wstate *s, double z, const float pa[][4], const float pb[][4])
{
	double p[OG_NPARAM][4];
	p_at(s, z, pa, pb, p);
	/* the water/sea drop (.08) is a step in the reference, decided on the blended params: across a band
	 * between a place with water and one without it snapped at the band's end and jolted the horizon. Here it
	 * is each place's own step blended by the band weight, so it is identical outside a band and continuous
	 * inside one (ruling: no-jolt outranks the verbatim port). */
	double step;
	if (s->ref_water_step) {
		step = (p[3][1] > .01 || p[9][0] > 0) ? .08 : 0;
	} else {
		double w = band_w(s, z);
		double da = (pa[3][1] > .01 || pa[9][0] > 0) ? .08 : 0, db = (pb[3][1] > .01 || pb[9][0] > 0) ? .08 : 0;
		step = da + (db - da) * w;
	}
	return gz(z) * p[3][3] + (p[9][2] > 0 ? ledge(z) * p[9][2] : 0) - step;
}
float og_center_y(const og_wstate *s, double z, const float pa[][4], const float pb[][4])
{
	return (float)center_y(s, z, pa, pb);
}

static double cor_reach(const float *l, const float *r, double h0, double cref, int dir, double far);

/* the rest camera's height at z (og_camera without the pad) */
static double rest_y(const og_wstate *s, double z, const float pa[][4], const float pb[][4])
{
	double y = 0;
	for (int k = 0; k < 4; k++)
		y += center_y(s, z + k * 1.5, pa, pb);
	double p[OG_NPARAM][4];
	p_at(s, z, pa, pb, p);
	return y / 4 + p[4][1];
}

/* sideways: full stick reaches the corridor's edge on that side. Where the path centre itself is blocked at a height
 * by a shape on the other side (only ever at the rest camera's own height: up / down never go there), the reach
 * shrinks by the blockage, so it eases rather than snapping */
static double pad_lat(const float *cl, const float *cr, double sx, double h)
{
	return fmax(0.0, fmin((double)OG_PAD_STEER_X, og_pad_corridor_at(sx < 0 ? cl : cr, (float)h) -
								  fmax(0.0, -fmin(og_pad_corridor_at(cl, (float)h),
										  og_pad_corridor_at(cr, (float)h)))));
}

/* the shader's terr() bounded from above: its noise terms at their largest (n2 = 1, the sea's far edge at its
 * farthest, the falls on both sides), the creek's cut left out, never below the water level (th_x of th_at). th_at
 * holds what depends on z only, so a row of x at one z (floor_reach) reuses it */
typedef struct {
	double pc, b, rw, bh, sea, fz;
} terr_row;
static void th_at(const og_wstate *s, double z, const float pa[][4], const float pb[][4], terr_row *r)
{
	double w_ = band_w(s, z);
	double p33 = PV(3, 3), p92 = PV(9, 2), p91 = PV(9, 1);
	r->pc = path_x(z);
	r->b = gz(z) * p33 + (p92 > 0 ? ledge(z) * p92 : 0);
	r->rw = PV(3, 1);
	r->bh = PV(3, 2);
	r->sea = PV(9, 0);
	r->fz = 0;
	if (p91 > 0) {
		double zf = (floor(z / 110) + .5) * 110, zm = 1 - ss(5, 13, fabs(z - zf));
		r->fz = p91 * zm * 3.4;
	}
}
static double th_x(const terr_row *r, double x)
{
	double dx = fabs(x - r->pc), rw = r->rw, bh = r->bh;
	double sm = ss(rw, rw + 1.3, dx);
	double g = r->b + bh * sm + .16 * bh * fmax(0, dx - rw - 1.6) + .22 * .5 * sm;
	if (rw > .01)
		g -= .3 * (1 - sm);
	if (r->sea > 0) {
		double ds = x - r->pc, sx = 2.6 + 1.2;
		g += r->sea * (1.3 * ss(1, 4.5, -ds) - 1.5 * ss(sx - 1, sx + 2.5, ds));
	}
	if (r->fz != 0)
		g += r->fz * ss(rw + .5, rw + 1.2, dx);
	double wl = r->b - .08;
	return g > wl ? g : wl;
}

/* og_pad_floor's four rows (z .. z + 1.5) */
typedef struct {
	terr_row r[4];
} floor_rows;
static void floor_rows_at(const og_wstate *s, double z, const float pa[][4], const float pb[][4], floor_rows *f)
{
	for (int k = 0; k < 4; k++)
		th_at(s, z + k * .5, pa, pb, &f->r[k]);
}
static double floor_x(const floor_rows *f, double x)
{
	double g = -1e9;
	for (int k = 0; k < 4; k++) {
		double t = th_x(&f->r[k], x);
		g = t > g ? t : g;
	}
	return g + OG_PAD_CLEAR;
}

float og_pad_floor(const og_wstate *s, float x, double z, const float pa[][4], const float pb[][4])
{
	floor_rows f;
	floor_rows_at(s, z, pa, pb, &f);
	return (float)floor_x(&f, x);
}

/* the farthest offset (0 .. cap, on the side of sgn) with og_pad_floor <= F all the way out from the path centre (to
 * 0.25 / 1024 u; 0 when the centre itself is over F) */
static double floor_reach(const og_wstate *s, double z, double sgn, double F, double cap, const float pa[][4],
			  const float pb[][4])
{
	const double STEP = 0.25;
	floor_rows fr;
	floor_rows_at(s, z, pa, pb, &fr);
	double pc = path_x(z), o = 0;
	if ((float)floor_x(&fr, (float)pc) > F)
		return 0;
	while (o < cap) {
		double o1 = o + STEP < cap ? o + STEP : cap;
		if ((float)floor_x(&fr, (float)(pc + sgn * o1)) > F) {
			/* the crossing, by bisection: the floor is not linear inside a step (the falls' smoothstep) */
			for (int i = 0; i < 10; i++) {
				double om = (o + o1) * 0.5;
				if ((float)floor_x(&fr, (float)(pc + sgn * om)) > F)
					o1 = om;
				else
					o = om;
			}
			return o;
		}
		o = o1;
	}
	return cap;
}

/* og_camera; with the drive on (pad_cor_on), *hfl gets the height the sideways reach is bounded at: the ground may
 * rise to it under the camera (the camera's height, or its floor when a part stick holds it under the floor) */
static og_cam camera_at(const og_wstate *s, const float pa[][4], const float pb[][4], double *hfl)
{
	double z = s->camZ;
	double y = 0;
	for (int k = 0; k < 4; k++)
		y += center_y(s, z + k * 1.5, pa, pb);
	y /= 4;
	double p[OG_NPARAM][4];
	p_at(s, z, pa, pb, p);
	double eye = p[4][1];
	double dp = (path_x(z + 4) - path_x(z + 2)) / 2;
	double yaw = atan(dp) * .85;
	yaw = yaw < -.3 ? -.3 : (yaw > .3 ? .3 : yaw);
	/* pitch follows the terrain ahead: cresting a hill looks down into the valley, a dip looks up */
	double ahead = (center_y(s, z + 9, pa, pb) - center_y(s, z + 1, pa, pb)) / 8;
	double pw = band_w(s, z + 10);
	double ha = place_a(s)->hz, hb = place_b(s)->hz;
	og_cam c;
	c.x = (float)path_x(z);
	c.y = (float)(y + eye);
	c.z = z;
	c.yaw = (float)yaw;
	c.slope = (float)ahead;
	c.hz = (float)(ha + (hb - ha) * pw);
	const og_pad_out *pd = &s->pad;
	if (pd->steer_x != 0.0f || pd->steer_y != 0.0f || pd->look != 0.0f) {
		/* the controller: sideways and up / down inside the clear corridor (og_world.h, OG_PAD_COR_*), down to the
		 * floor over the ground, and a yaw turn */
		double sx = clampd(pd->steer_x, -1, 1), sy = clampd(pd->steer_y, -1, 1);
		float tl[OG_PAD_COR_NB], tr[OG_PAD_COR_NB];
		const float *cl = s->pad_cor_l, *cr = s->pad_cor_r;
		if (!s->pad_cor_on) {
			og_pad_corridor(s, pa, pb, tl, tr);
			cl = tl;
			cr = tr;
		}
		double y0 = y + eye, bz = gz(z) * p[3][3] + (p[9][2] > 0 ? ledge(z) * p[9][2] : 0), hb0 = y0 - bz;
		/* up / down stop before any height where the path centre is less clear than it is at rest (cref) */
		double cref = fmin(0.0, fmin(og_pad_corridor_at(cl, (float)hb0), og_pad_corridor_at(cr, (float)hb0)));
		double up = cor_reach(cl, cr, hb0, cref, 1, OG_PAD_STEER_UP), dn = cor_reach(cl, cr, hb0, cref, -1, 1e3);
		/* the reach at the rest height (lat_a) puts the floor under x_a; then the height; then the reach at
		 * that height (lat_b). The camera takes the smaller: the ground bound only rises outward within the
		 * steer's reach (og_pad_floor), so the nearer x is never under the floor the height was built on */
		double lat_a = pad_lat(cl, cr, sx, hb0), fl;
		double sdn = sy < 0 ? -sy : 0, ww = sqrt(sx * sx + sdn * sdn), side_frac = ww > 0 ? fabs(sx) / ww : 0;
		if (s->pad_cor_on) {
			/* with the drive: the floor is its eased lift (pad_lift over the rest height), which looked ahead
			 * along the flight and to where the corridor's glide is going and rose early on a curve; never
			 * under the ground at the path centre. Sideways the camera goes no farther than pad_omax_l / _r
			 * (how far the ground stays under it, eased): so a cliff the steer or the glide meets lifts the
			 * camera on the lift's curve, and the glide waits for the height instead of the ground snapping
			 * the camera up */
			double fc = og_pad_floor(s, (float)path_x(z), z, pa, pb);
			/* the lift's margin is for the sideways reach (pad_omax); full down still reaches the ground bound */
			fl = y0 + s->pad_lift - OG_PAD_LIFT_MARGIN * (1 - side_frac);
			fl = fl > fc ? fl : fc;
		} else {
			fl = og_pad_floor(s, (float)(path_x(z) + sx * lat_a), z, pa, pb);
		}
		/* the floor is a bound: the reference's own camera can sit under it (it never meets the ground). So
		 * when it does, the floor rises from the camera's height to the bound with the steer down / sideways
		 * (w), and the pad never steps the camera at its first touch; full steer meets the bound. w is the
		 * stick's reach sideways / down (og_pad's radial dead zone puts a held corner on the unit circle, so a full
		 * corner is full steer too). */
		double sd = sy < 0 ? -sy : 0, w = fmin(1.0, sqrt(sx * sx + sd * sd)), fe = fl > y0 ? y0 + (fl - y0) * w : fl;
		double lo = fl > y0 - dn ? fl : y0 - dn;
		double cy = sy >= 0 ? y0 + sy * up : y0 + ((lo < y0 ? lo : y0) - y0) * -sy;
		double ch = cy > fe ? cy : fe;
		if (s->pad_cor_on) {
			/* where the stick's height and the lift cross, a rounded corner (never under either, the same
			 * outside OG_PAD_LIFT_ROUND x the stick's sideways reach): the lift takes the camera over without a
			 * kink in its speed. Straight down the two are one height (the floor), with no corner to round */
			double k = OG_PAD_LIFT_ROUND * w * side_frac, d = fabs(cy - fe);
			if (d < k)
				ch += (k - d) * (k - d) / (4 * k);
		}
		c.y = (float)ch;
		double lat_b = pad_lat(cl, cr, sx, c.y - bz), off = fabs(sx) * (lat_a < lat_b ? lat_a : lat_b);
		if (s->pad_cor_on) {
			double om = sx < 0 ? s->pad_omax_l : s->pad_omax_r;
			if (hfl)
				*hfl = fl > c.y ? fl : c.y;
			off = off < om ? off : om;
			/* the ground under the camera's own x stays a hard bound (w as above): with the lift ahead of it
			 * and the eased sideways bound it is already under the camera; if not, it lifts the camera by
			 * the little it is over, rather than moving it sideways. Then the corridor's reach at that
			 * height bounds x again (nearer x: never higher ground) */
			double g = og_pad_floor(s, (float)(path_x(z) + (sx < 0 ? -off : off)), z, pa, pb);
			double ge = g > y0 ? y0 + (g - y0) * w : g;
			if (ge > c.y) {
				c.y = (float)ge;
				double lat_c = fabs(sx) * pad_lat(cl, cr, sx, c.y - bz);
				off = off < lat_c ? off : lat_c;
			}
		}
		c.x = (float)(path_x(z) + (sx < 0 ? -off : off));
		c.yaw = (float)(yaw + clampd(pd->look, -1, 1) * OG_PAD_LOOK);
	}
	return c;
}

og_cam og_camera(const og_wstate *s, const float pa[][4], const float pb[][4]) { return camera_at(s, pa, pb, NULL); }

/* the floor's lift target for og_world_drive: the highest og_pad_floor over the rest camera the camera will meet
 * with the stick as it is, at the corridor's current reach, over the next og_pad_lift_ahead(rate) units of flight */
static double pad_lift_target(const og_wstate *s, const float tl[], const float tr[], const float pa[][4],
			      const float pb[][4])
{
	double z = s->camZ, sx = clampd(s->pad.steer_x, -1, 1), y0 = rest_y(s, z, pa, pb);
	double p[OG_NPARAM][4];
	p_at(s, z, pa, pb, p);
	double bz = gz(z) * p[3][3] + (p[9][2] > 0 ? ledge(z) * p[9][2] : 0);
	/* the farther of where the camera is (the eased corridor) and where the corridor's glide is going (tl / tr,
	 * this frame's corridor): the ground bound only rises outward within the steer's reach (og_pad_floor) */
	double la = pad_lat(s->pad_cor_l, s->pad_cor_r, sx, y0 - bz), lb = pad_lat(tl, tr, sx, y0 - bz);
	double off = sx * (la > lb ? la : lb);
	/* og_pad_floor every 1.5 u over the window (each covers its next 1.5 u, so together they cover the window
	 * without a gap) against the rest camera's height there (rest_y's four centre heights 1.5 u apart, shared
	 * between samples) */
	enum { NS = (int)(OG_PAD_LIFT_AHEAD_MAX / 1.5f) + 2 };
	double cyv[NS + 3], best = -1e9;
	int n = (int)ceil(og_pad_lift_ahead(s->rate) / 1.5) + 1;
	n = n < NS ? n : NS;
	for (int m = 0; m < n + 3; m++)
		cyv[m] = center_y(s, z + m * 1.5, pa, pb);
	for (int j = 0; j < n; j++) {
		double zz = z + j * 1.5, w_ = band_w(s, zz);
		double yr = j ? (cyv[j] + cyv[j + 1] + cyv[j + 2] + cyv[j + 3]) / 4 + PV(4, 1) : y0;
		double f = og_pad_floor(s, (float)(path_x(zz) + off), zz, pa, pb) - yr;
		best = f > best ? f : best;
	}
	return best + OG_PAD_LIFT_MARGIN;
}

float og_pad_lift_ahead(float rate)
{
	float a = 1.0f + OG_PAD_LIFT_AHEAD_S * (rate > 0 ? rate : 0);
	return a < OG_PAD_LIFT_AHEAD_MAX ? a : OG_PAD_LIFT_AHEAD_MAX;
}

/* ---- the controller's clear corridor (og_world.h: OG_PAD_COR_*) -----------------------------------
 *
 * KEEP IN SYNC with data/effects/pixel.effect. The corridor is built from the very shapes the shader will draw on the
 * slices ahead: their places, kinds and sizes come from the shader's own hashes, and only their outlines are
 * bounded. Mirrored, line for line in float as the shader computes them:
 *  - hu, hs2, u01, rk, hh, n1, n2, pathX, Gz, creek, ledge, fallsZ, terr, comp's density (cmx);
 *  - trees(): cards on slices zi % 4 == 0 (march()'s lv == 2), cells of 2 u, the seed pick (rk 15 against Wb, SEED),
 *    the clearing |cx - pc| >= ph = max(max(Pm4.x, Pm3.y + .35), 1) + .7 n1(zw .09 + 3), the density draw (rk 1
 *    against min(tot cmx, .97)), the species draw (rk 2), water (only cypress stands in it), sc (rk 3), terr(cx),
 *    nothing past |lx| 2.25 or outside ly -.1 .. 8;
 *  - redwoods(): cells of 5.5 u, the density draw against dn min(cmx + .35, 1), W (rk 3), cx (rk 0), the clearing
 *    1.5 W + 1, the trunk's width w(ly) exactly, its branch crowns (from ly 6) within w + 1.42;
 *  - sunflowers(): even slices, rows of .62 u outside pw = .5 + 1.4 ss(.3, .7, n1(zw .04 + 2)), the density draw
 *    (rk 0 against dn .92), H (rk 2).
 * The outlines: PAD_TREE_R holds, per species, the farthest any part of a tree of size 1 reaches sideways from its
 * trunk line, by height over its ground (h = -0.1 + 0.1 k); a tree of size sc is that table scaled by sc (every
 * length in oak() .. cedar(), crown() and bare() is a multiple of sc; live oak's of min(sc, 1)). Measured over
 * 5000 trees a species in both seasons (crowns and bare branches) with tests/og_shapes.h, the mirror of those shader
 * functions; each entry is the largest of its neighbours plus 0.03. PAD_SUN_R: the farthest any part of a
 * sunflower reaches from its row's x, by height over its ground (6000 x 4 sunflowers, plus 0.06). A change to any
 * of these shader functions must be mirrored here and in tests/og_shapes.h, and the tables measured again: test_world's
 * pad_corridor flies the mirror and fails when the camera enters a shape.
 *
 * Not in the corridor: under()'s understory (the same lv 2 slices, cells of .95 u outside its own clearing
 * max(Pm4.x .6, Pm3.y + .1, .5), size sc .7 .. 1.3). Every one of its plants can reach the camera's lowest height,
 * og_pad_floor's OG_PAD_CLEAR (.35 u) over the ground bound, and the rest camera's eye (.55 .. 1.7 u) in the
 * places that grow them; the tallest each draws (at sc 1.3; objectsPre() calls under() only where ly < 1.4, or
 * 2.9 where ocotillo or yucca grow; under() itself stops at ly 1.3, 2.8 ocotillo, 2.4 yucca):
 *  - fern(): ly <= .8 sc (1.04), |lx| <= sc;
 *  - the bush (sp 1, crown() / bare() centred .32 sc up): held to 1.3 by under();
 *  - rock(): limestone .3 sc x 1.06 (.41), the others rh = rw (.55 .. .85) x 1.06 (up to .67);
 *  - pear(): 1.1 sc, held to 1.3;
 *  - ocotillo(): 2.7 sc, held to 2.8 (stems .016 sc wide, the fire tips);
 *  - yucca(): the rosette .67 sc (.87), the flower stalk to 2.3 sc, held to 2.4;
 *  - fungi(): logs and caps about 1.0 .. 1.2.
 * So steer (down, or sideways past the clearing) can pass through them, as the rest camera can where its eye is
 * low (cypress and mushroom: .55). Mirroring them would take seven more shape mirrors in tests/og_shapes.h and
 * their tables, the season key (keyNew / spOld picks the fern density per pixel during a season glide), and it
 * would close most of the open-ground reach (the desert's cacti and rocks stand in about 40 .. 90 % of its
 * cells). They are small next to a trunk or crown at the camera, and the host's pad_steer_sweep judges what they
 * do to the picture. */
#define PAD_NH 109
#define PAD_H0 (-0.1)
#define PAD_DH 0.1
static const float PAD_TREE_R[7][PAD_NH] = {
	/* oak */
	{0.47f, 0.47f, 0.47f, 0.43f, 0.40f, 0.39f, 0.38f, 0.37f, 0.37f, 0.38f, 0.38f, 0.39f, 0.40f, 0.41f, 0.74f,
	 1.03f, 1.24f, 1.42f, 1.53f, 1.60f, 1.71f, 1.76f, 1.95f, 2.04f, 2.08f, 2.13f, 2.31f, 2.37f, 2.39f, 2.41f,
	 2.42f, 2.42f, 2.43f, 2.43f, 2.46f, 2.46f, 2.46f, 2.45f, 2.41f, 2.33f, 2.30f, 2.24f, 2.11f, 2.02f, 1.97f,
	 1.87f, 1.81f, 1.81f, 1.58f, 1.46f, 1.35f, 1.21f, 0.71f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
	/* birch */
	{0.50f, 0.51f, 0.52f, 0.53f, 0.54f, 0.55f, 0.56f, 0.57f, 0.58f, 0.59f, 0.60f, 0.61f, 0.62f, 0.63f, 0.64f,
	 0.65f, 0.66f, 0.67f, 0.67f, 0.68f, 0.69f, 0.70f, 0.71f, 0.72f, 0.73f, 0.77f, 0.95f, 1.09f, 1.20f, 1.25f,
	 1.31f, 1.34f, 1.35f, 1.37f, 1.37f, 1.37f, 1.36f, 1.36f, 1.37f, 1.37f, 1.37f, 1.37f, 1.37f, 1.36f, 1.36f,
	 1.37f, 1.37f, 1.37f, 1.36f, 1.23f, 1.23f, 1.06f, 1.01f, 1.01f, 1.01f, 0.94f, 0.81f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
	/* pine */
	{0.11f, 0.11f, 0.11f, 0.11f, 0.11f, 1.37f, 1.37f, 1.37f, 1.29f, 1.21f, 1.14f, 1.15f, 1.15f, 1.15f, 1.14f,
	 1.14f, 1.11f, 1.09f, 1.06f, 1.01f, 0.99f, 0.99f, 0.97f, 0.92f, 0.89f, 0.89f, 0.83f, 0.83f, 0.83f, 0.78f,
	 0.76f, 0.72f, 0.69f, 0.69f, 0.66f, 0.62f, 0.60f, 0.60f, 0.56f, 0.56f, 0.50f, 0.49f, 0.49f, 0.45f, 0.42f,
	 0.42f, 0.37f, 0.34f, 0.32f, 0.32f, 0.29f, 0.27f, 0.25f, 0.23f, 0.20f, 0.17f, 0.15f, 0.13f, 0.11f, 0.10f,
	 0.09f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
	/* cypress */
	{1.28f, 1.28f, 1.28f, 1.26f, 1.24f, 0.46f, 0.42f, 0.38f, 0.35f, 0.32f, 0.30f, 0.29f, 0.28f, 0.27f, 1.12f,
	 1.21f, 1.22f, 1.22f, 1.22f, 1.22f, 1.22f, 1.22f, 1.22f, 1.30f, 1.81f, 1.97f, 2.08f, 2.11f, 2.15f, 2.16f,
	 2.16f, 2.16f, 2.17f, 2.18f, 2.18f, 2.18f, 2.18f, 2.19f, 2.20f, 2.20f, 2.20f, 2.20f, 2.25f, 2.25f, 2.36f,
	 2.44f, 2.44f, 2.44f, 2.37f, 2.36f, 2.40f, 2.40f, 2.40f, 2.38f, 2.41f, 2.41f, 2.41f, 2.38f, 2.38f, 2.29f,
	 2.29f, 2.29f, 2.10f, 2.05f, 1.99f, 1.69f, 1.21f, 0.77f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
	/* live oak */
	{0.59f, 0.59f, 0.59f, 0.55f, 0.52f, 0.80f, 1.19f, 1.46f, 1.58f, 1.78f, 1.86f, 1.96f, 2.03f, 2.07f, 2.10f,
	 2.10f, 2.12f, 2.15f, 2.16f, 2.19f, 2.19f, 2.19f, 2.16f, 2.11f, 2.03f, 1.93f, 1.88f, 1.79f, 1.59f, 1.44f,
	 0.87f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
	/* cedar */
	{1.44f, 1.49f, 1.52f, 1.55f, 1.57f, 1.61f, 1.66f, 1.66f, 1.66f, 1.66f, 1.70f, 1.70f, 1.70f, 1.69f, 1.69f,
	 1.67f, 1.66f, 1.65f, 1.65f, 1.64f, 1.63f, 1.55f, 1.51f, 1.50f, 1.50f, 1.43f, 1.37f, 1.32f, 1.26f, 1.20f,
	 1.12f, 1.03f, 0.91f, 0.81f, 0.61f, 0.44f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
	/* oak with fungus brackets (Pm8.w > .2) */
	{0.47f, 0.47f, 0.47f, 0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.52f, 0.52f, 0.53f, 0.81f,
	 0.96f, 1.23f, 1.42f, 1.53f, 1.67f, 1.80f, 1.83f, 2.03f, 2.03f, 2.06f, 2.15f, 2.32f, 2.38f, 2.38f, 2.41f,
	 2.42f, 2.42f, 2.43f, 2.45f, 2.46f, 2.46f, 2.46f, 2.43f, 2.39f, 2.38f, 2.34f, 2.16f, 2.06f, 2.06f, 2.04f,
	 1.97f, 1.77f, 1.77f, 1.57f, 1.51f, 1.25f, 1.09f, 0.89f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	 0.00f, 0.00f, 0.00f, 0.00f},
};
static const float PAD_SUN_R[PAD_NH] = {0.18f, 0.18f, 0.18f, 0.33f, 0.42f, 0.43f, 0.43f, 0.43f, 0.43f, 0.43f,
	0.42f, 0.42f, 0.42f, 0.42f, 0.44f, 0.46f, 0.46f, 0.46f, 0.46f, 0.46f, 0.46f, 0.46f, 0.46f, 0.45f, 0.46f,
	0.46f, 0.46f, 0.44f, 0.40f, 0.34f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f,
	0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f, 0.00f};
static int band_exists(const og_wstate *s);

/* the shader's hash and noise, in its float arithmetic */
static uint32_t sh_hu(uint32_t x)
{
	x ^= x >> 16;
	x *= 0x7feb352du;
	x ^= x >> 15;
	x *= 0x846ca68bu;
	x ^= x >> 16;
	return x;
}
static uint32_t sh_hs2(int a, int b) { return sh_hu((uint32_t)a * 0x8da6b343u ^ sh_hu((uint32_t)b * 0xd8163841u + 0x9e3779b9u)); }
static float sh_u01(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }
static float sh_rk(uint32_t s, int k) { return sh_u01(sh_hu(s + (uint32_t)k * 0x9e3779b9u)); }
static float sh_hh(int a, int b) { return sh_u01(sh_hs2(a, b)); }
static float sh_mix(float a, float b, float t) { return a + (b - a) * t; }
static float sh_ss(float a, float b, float x)
{
	float t = (x - a) / (b - a);
	t = t < 0 ? 0 : (t > 1 ? 1 : t);
	return t * t * (3.0f - 2.0f * t);
}
static float sh_n1(float x)
{
	float i = floorf(x), f = x - i;
	f = f * f * (3.0f - 2.0f * f);
	int c = (int)i;
	return sh_mix(sh_hh(c, 7), sh_hh(c + 1, 7), f);
}
static float sh_n2(float px, float py)
{
	float ix = floorf(px), iy = floorf(py), fx = px - ix, fy = py - iy;
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	int cx = (int)ix, cy = (int)iy;
	return sh_mix(sh_mix(sh_hh(cx, cy), sh_hh(cx + 1, cy), fx), sh_mix(sh_hh(cx, cy + 1), sh_hh(cx + 1, cy + 1), fx), fy);
}
static float sh_pathx(float z) { return 2.2f * sinf(z * .021f) + 1.1f * sinf(z * .047f + 1.3f) + .5f * sinf(z * .093f + 2.1f); }
static float sh_gz(float z) { return 1.3f * sinf(z * .017f + .5f) + .6f * sinf(z * .041f + 2.0f) + .25f * sinf(z * .11f + 1.0f); }
static float sh_ledge(float z)
{
	float u = z / 7.0f, k = floorf(u), f = u - k, c = k - 6.0f * floorf(k / 6.0f);
	return c < 4.5f ? (c + sh_ss(.9f, .97f, f)) * .26f : 1.3f * (1.0f - sh_ss(0.0f, 1.0f, f));
}
/* terr(): the ground at (x, z) for params P; *water = its water level is above the ground (-1e4: no water) */
static float sh_terr(const float P[OG_NPARAM][4], float x, float z, int *water)
{
	float pc = sh_pathx(z), dx = fabsf(x - pc), b = sh_gz(z) * P[3][3] + (P[9][2] > 0 ? sh_ledge(z) * P[9][2] : 0);
	float rw = P[3][1], bh = P[3][2];
	float sm = sh_ss(rw, rw + 1.3f, dx);
	float g = b + bh * sm + .16f * bh * fmaxf(0.0f, dx - rw - 1.6f) + .22f * (sh_n2(x * .42f, z * .42f) - .5f) * sm;
	float k = floorf(z / 90.0f);
	int ki = (int)k;
	float zc = (k + .3f + .4f * sh_hh(ki, 77)) * 90.0f;
	float cr = (P[4][2] >= sh_hh(ki, 78) ? 1.0f : 0.0f) * (1.0f - sh_ss(.8f, 1.7f, fabsf(z - zc)));
	g -= .45f * cr;
	if (rw > .01f)
		g -= .3f * (1.0f - sm);
	float sea = P[9][0];
	if (sea > 0) {
		float sx = 2.6f + 1.2f * sh_n1(z * .031f), ds = x - pc;
		g += sea * (1.3f * sh_ss(1.0f, 4.5f, -ds) * (.4f + .6f * sh_n2(x * .35f, z * .22f)) - 1.5f * sh_ss(sx - 1.0f, sx + 2.5f, ds));
	}
	if (P[9][1] > 0) {
		float kf = floorf(z / 110.0f), fs = sh_hh((int)kf, 55) < .5f ? -1.0f : 1.0f, zf = (kf + .5f) * 110.0f;
		float zm = 1.0f - sh_ss(5.0f, 13.0f, fabsf(z - zf));
		g += P[9][1] * zm * 3.4f * sh_ss(rw + .5f, rw + 1.2f, dx) * ((x - pc) * fs >= 0 ? 1.0f : 0.0f);
	}
	float wl = (rw > .01f || cr > .01f || sea > 0) ? b - .08f : -1e4f;
	if (water)
		*water = g < wl - .01f; /* a hair of slack: a tree the shader keeps is never dropped here */
	return fmaxf(g, wl);
}

/* the largest of a table over heights lo .. hi (linear between entries; 0 outside the table) */
static double tab_max(const float *t, double lo, double hi)
{
	double top = PAD_H0 + (PAD_NH - 1) * PAD_DH;
	if (hi < lo || hi < PAD_H0 || lo > top)
		return 0;
	lo = lo < PAD_H0 ? PAD_H0 : lo;
	hi = hi > top ? top : hi;
	double fl = (lo - PAD_H0) / PAD_DH, fh = (hi - PAD_H0) / PAD_DH, m = 0;
	for (int i = (int)floor(fl) + 1; i <= (int)floor(fh) && i < PAD_NH; i++)
		m = t[i] > m ? t[i] : m;
	for (int e = 0; e < 2; e++) { /* the two ends, interpolated */
		double f = e ? fh : fl;
		int i = (int)floor(f);
		i = i < 0 ? 0 : (i > PAD_NH - 2 ? PAD_NH - 2 : i);
		double u = f - i, v = t[i] + (t[i + 1] - t[i]) * (u < 0 ? 0 : (u > 1 ? 1 : u));
		m = v > m ? v : m;
	}
	return m;
}

/* the corridor's per-slice bounds: the camera's offset from the path centre must stay in [lo, hi] at each height bin */
typedef struct {
	double lo[OG_PAD_COR_NB], hi[OG_PAD_COR_NB];
} pad_bounds;

/* a shape at lateral position cx (pc = the path centre) reaching r sideways at bin i: the side of the path it
 * stands on cannot be crossed within r + the margin */
static void bound_add(pad_bounds *b, int i, double cx, double pc, double r)
{
	if (!(r > 0))
		return;
	double m = OG_PAD_COR_MARGIN;
	if (cx < pc) {
		double v = cx + r + m - pc;
		b->lo[i] = v > b->lo[i] ? v : b->lo[i];
	} else {
		double v = cx - r - m - pc;
		b->hi[i] = v < b->hi[i] ? v : b->hi[i];
	}
}

/* a tree of species sp and size sc whose ground is gy: its reach at bin heights y - my .. y + my (camera y absolute) */
static double tree_reach(int sp, int brackets, float sc, double ly)
{
	const float *t = sp == 0 ? (brackets ? PAD_TREE_R[6] : PAD_TREE_R[0]) : PAD_TREE_R[sp];
	double s = sp == 4 ? (sc < 1.0f ? sc : 1.0f) : sc, my = OG_PAD_COR_MARGIN_Y;
	double lo = ly - my, hi = ly + my;
	lo = lo < -.1 ? -.1 : lo; /* trees(): nothing under ly -.1 or over 8 */
	hi = hi > 8.0 ? 8.0 : hi;
	if (hi < lo)
		return 0;
	/* a small tree's ground-level ly -.1 is under the table's first height (-.1 at size 1): the first entry holds
	 * there (the outlines are at their widest or steady at the ground) */
	double r = s * tab_max(t, fmax(lo / s, PAD_H0), fmax(hi / s, PAD_H0));
	return r < 2.25 ? r : 2.25; /* trees(): nothing past |lx| 2.25 */
}
float og_pad_reach(int kind, int brackets, float size, float ly)
{
	if (kind == 6) /* sunflowers: the table is absolute (from the row's x) */
		return (float)tab_max(PAD_SUN_R, ly, ly);
	if (kind < 0 || kind > 5 || ly < -.1f || ly > 8.0f)
		return 0;
	const float *t = kind == 0 ? (brackets ? PAD_TREE_R[6] : PAD_TREE_R[0]) : PAD_TREE_R[kind];
	double sz = kind == 4 ? (size < 1.0f ? size : 1.0f) : size, h = fmax(ly / sz, PAD_H0), r = sz * tab_max(t, h, h);
	return (float)(r < 2.25 ? r : 2.25);
}

static double red_w(double W, double ly) { return W * (1 + .55 * exp(-ly * .9)) * (1 - (ly < 40 ? ly : 40) * .006); }
static double red_reach(double W, double ly)
{
	double my = OG_PAD_COR_MARGIN_Y, lo = ly - my, hi = ly + my;
	if (hi < -.1)
		return 0;
	lo = lo < -.1 ? -.1 : lo;
	double r = red_w(W, lo); /* w only narrows with height */
	if (hi > 6.0) {          /* the branch crowns: crown(.55, sc .8) beside the trunk at w + .55 */
		double b = red_w(W, lo > 6.0 ? lo : 6.0) + 1.42;
		r = b > r ? b : r;
	}
	return r;
}

/* one slice (zi) of one param set (P, its band weight wb and the two seeds): every shape it can draw near the path
 * narrows the bounds at the bin heights (over this slice's base) */
static void slice_bounds(const float P[OG_NPARAM][4], float wb, const float seed[2], int zi, pad_bounds *b)
{
	const float EPS = 0.002f; /* float slack against the GPU's arithmetic: keep, never drop, a borderline shape */
	float zw = (float)zi * 0.3f, pc = sh_pathx(zw);
	double base = sh_gz(zw) * P[3][3] + (P[9][2] > 0 ? sh_ledge(zw) * P[9][2] : 0);
	double xr = OG_PAD_STEER_X + OG_PAD_COR_MARGIN + 2.3; /* the farthest a shape can matter, sideways */
	if (zi % 4 == 0) {
		float cz = zw + sh_mix(seed[0], seed[1], wb) * .37f;
		float cmx = sh_mix(.08f, 1.45f, sh_ss(.22f, .78f, sh_n1(cz * .022f + 3.1f)));
		float t0 = P[0][0], t1 = P[0][1], t2 = P[0][2], t3 = P[0][3], t7x = P[7][0], t7y = P[7][1];
		float tot = t0 + t1 + t2 + t3 + t7x + t7y;
		if (tot >= .001f) {
			float ph = fmaxf(fmaxf(P[4][0], P[3][1] + .35f), 1.0f) + .7f * sh_n1(zw * .09f + 3.0f);
			int brackets = P[8][3] > .2f;
			for (int ci = (int)floorf((float)(pc - xr) / 2.0f); ci <= (int)floorf((float)(pc + xr) / 2.0f); ci++) {
				uint32_t s = sh_hs2(ci, zi * 7 + 13);
				s = sh_hu(s ^ (uint32_t)(sh_rk(s, 15) < wb ? seed[1] : seed[0]));
				float cx = ((float)ci + .15f + .7f * sh_rk(s, 0)) * 2.0f;
				if (fabsf(cx - pc) < ph - EPS || sh_rk(s, 1) > fminf(tot * cmx, .97f) + EPS)
					continue;
				float r = sh_rk(s, 2) * tot, a2 = t0 + t1 + t2, a3 = a2 + t3;
				const float edge[5] = {t0, t0 + t1, a2, a3, a3 + t7x};
				int sp = r < t0 ? 0 : r < t0 + t1 ? 1 : r < a2 ? 2 : r < a3 ? 3 : r < a3 + t7x ? 4 : 5;
				int sp2 = sp; /* a draw on a species boundary: both species count */
				for (int k = 0; k < 5; k++)
					if (fabsf(r - edge[k]) < EPS * tot)
						sp2 = r < edge[k] ? k + 1 : k;
				sp2 = sp2 > 5 ? 5 : sp2;
				int water = 0;
				float gy = sh_terr(P, cx, zw, &water);
				if (water && sp != 3 && sp2 != 3)
					continue;
				float sc = .75f + .55f * sh_rk(s, 3);
				for (int i = 0; i < OG_PAD_COR_NB; i++) {
					double ly = base + OG_PAD_COR_H0 + i * OG_PAD_COR_DH - gy;
					double rr = tree_reach(sp, brackets, sc, ly), r2 = tree_reach(sp2, brackets, sc, ly);
					bound_add(b, i, cx, pc, rr > r2 ? rr : r2);
				}
			}
		}
		float dn = P[7][2];
		if (dn >= .01f)
			for (int ci = (int)floorf((float)(pc - xr - 3.0) / 5.5f); ci <= (int)floorf((float)(pc + xr + 3.0) / 5.5f); ci++) {
				uint32_t s = sh_hs2(ci, zi * 13 + 29);
				s = sh_hu(s ^ (uint32_t)(sh_rk(s, 15) < wb ? seed[1] : seed[0]));
				if (sh_rk(s, 1) > dn * fminf(cmx + .35f, 1.0f) + EPS)
					continue;
				float W = .7f + 1.1f * sh_rk(s, 3);
				float cx = ((float)ci + .5f + (sh_rk(s, 0) - .5f) * .5f) * 5.5f;
				if (fabsf(cx - pc) < W * 1.5f + 1.0f - EPS)
					continue;
				float gy = sh_terr(P, cx, zw, NULL);
				for (int i = 0; i < OG_PAD_COR_NB; i++)
					bound_add(b, i, cx, pc, red_reach(W, base + OG_PAD_COR_H0 + i * OG_PAD_COR_DH - gy));
			}
	}
	float sdn = P[7][3];
	if (zi % 2 == 0 && sdn >= .01f) {
		float pw = .5f + 1.4f * sh_ss(.3f, .7f, sh_n1(zw * .04f + 2.0f));
		for (int c = (int)floorf((float)-xr / .62f) - 1; c <= (int)floorf((float)xr / .62f) + 1; c++) {
			float rx = ((float)c + .5f) * .62f;
			if (fabsf(rx) < pw - EPS)
				continue;
			uint32_t s = sh_hs2(c, zi * 17 + 3);
			if (sh_rk(s, 0) > sdn * .92f + EPS)
				continue;
			float fx = rx + (sh_rk(s, 1) - .5f) * .18f, H = 1.45f + 1.1f * sh_rk(s, 2);
			float gy = sh_terr(P, pc + fx, zw, NULL);
			for (int i = 0; i < OG_PAD_COR_NB; i++) {
				double ly = base + OG_PAD_COR_H0 + i * OG_PAD_COR_DH - gy, my = OG_PAD_COR_MARGIN_Y;
				double hi = ly + my < H + .4 ? ly + my : H + .4; /* sunflowers(): nothing over H + .4 */
				bound_add(b, i, pc + rx, pc, tab_max(PAD_SUN_R, ly - my, hi));
			}
		}
	}
}

float og_pad_corridor_ahead(float rate)
{
	float a = OG_PAD_COR_AHEAD_MIN + OG_PAD_COR_AHEAD_S * (rate > 0 ? rate : 0);
	return a < OG_PAD_COR_AHEAD_MAX ? a : OG_PAD_COR_AHEAD_MAX;
}

float og_path_base(const og_wstate *s, double z, const float pa[][4], const float pb[][4])
{
	double P[OG_NPARAM][4];
	p_at(s, z, pa, pb, P);
	return (float)(gz(z) * P[3][3] + (P[9][2] > 0 ? ledge(z) * P[9][2] : 0));
}

void og_pad_corridor(const og_wstate *s, const float pa[][4], const float pb[][4], float left[OG_PAD_COR_NB],
		     float right[OG_PAD_COR_NB])
{
	pad_bounds acc;
	for (int i = 0; i < OG_PAD_COR_NB; i++) {
		acc.lo[i] = -9;
		acc.hi[i] = 9;
	}
	const float seed[2] = {(float)(1 + clampi(s->place, 0, OG_NPLACES - 1) * 7919),
			       (float)(1 + clampi(s->placeB, 0, OG_NPLACES - 1) * 7919)}; /* og_frame's SEED */
	/* each pixel shows the band (its ease reached it: Wb = the band weight) or the place behind it (Wb = 0); while
	 * the band eases in, a slice can show either */
	int band = band_exists(s), both = band && og_band_ease(s) < 1.0f;
	int z0 = (int)floor(s->camZ / 0.3), z1 = (int)ceil((s->camZ + og_pad_corridor_ahead(s->rate)) / 0.3);
	for (int zi = z0; zi <= z1; zi++) {
		if (zi % 2)
			continue;
		float zw = (float)zi * 0.3f;
		for (int e = 0; e < 1 + both; e++) {
			float wb = (band && !e) ? sh_ss((float)s->band0, (float)s->band1, zw) : 0.0f, P[OG_NPARAM][4];
			for (int i = 0; i < OG_NPARAM; i++)
				for (int j = 0; j < 4; j++)
					P[i][j] = sh_mix(pa[i][j], pb[i][j], wb);
			/* heights over the slice's own base: the camera follows the terrain, so when it reaches the slice its
			 * height over that base is what the bins are read with (its height over the base at camZ) */
			slice_bounds(P, wb, seed, zi, &acc);
		}
	}
	/* a reach that changes with height eases with it (at most 1 u sideways per 1 u of height): the narrower value
	 * spreads to its neighbours, never the wider */
	double l[OG_PAD_COR_NB], r[OG_PAD_COR_NB];
	for (int i = 0; i < OG_PAD_COR_NB; i++) {
		l[i] = -acc.lo[i];
		r[i] = acc.hi[i];
	}
	for (int i = 1; i < OG_PAD_COR_NB; i++) {
		l[i] = fmin(l[i], l[i - 1] + OG_PAD_COR_DH);
		r[i] = fmin(r[i], r[i - 1] + OG_PAD_COR_DH);
	}
	for (int i = OG_PAD_COR_NB - 2; i >= 0; i--) {
		l[i] = fmin(l[i], l[i + 1] + OG_PAD_COR_DH);
		r[i] = fmin(r[i], r[i + 1] + OG_PAD_COR_DH);
	}
	/* only 0 .. OG_PAD_STEER_X is ever used (and how far under 0 the path centre is blocked): clamping keeps the
	 * time ease's steps the size of what the camera does */
	for (int i = 0; i < OG_PAD_COR_NB; i++) {
		left[i] = (float)fmax(-OG_PAD_STEER_X, fmin(OG_PAD_STEER_X, l[i]));
		right[i] = (float)fmax(-OG_PAD_STEER_X, fmin(OG_PAD_STEER_X, r[i]));
	}
}

float og_pad_corridor_at(const float cor[OG_PAD_COR_NB], float h)
{
	float f = (h - OG_PAD_COR_H0) / OG_PAD_COR_DH;
	if (!(f > 0))
		return cor[0];
	if (f >= OG_PAD_COR_NB - 1)
		return cor[OG_PAD_COR_NB - 1];
	int i = (int)f;
	return cor[i] + (cor[i + 1] - cor[i]) * (f - i);
}

/* how far the camera may move up (dir 1) or down (-1) from height h0 at the path centre before it is less clear
 * than cref there (C = min of the two sides): the least of |h - h0| + K max(0, C(h) - cref) over h that way. It is
 * continuous in C: a dip toward cref pulls the limit in gradually, a dip under it stops the camera short of it. */
static double cor_reach(const float *l, const float *r, double h0, double cref, int dir, double far)
{
	const double K = 1.5;
	double best = far;
	for (int i = 0; i < OG_PAD_COR_NB - 1; i++) {
		double ha = OG_PAD_COR_H0 + i * OG_PAD_COR_DH, hb = ha + OG_PAD_COR_DH;
		double a = dir > 0 ? fmax(ha, h0) : ha, b = dir > 0 ? hb : fmin(hb, h0);
		if (b <= a || (dir > 0 ? a - h0 : h0 - b) > far)
			continue;
		/* C is piecewise linear (the least of two linear pieces) on [a, b]: try the ends, where the two sides cross
		 * and where C crosses cref */
		double pts[6] = {a, b};
		int n = 2;
		double la = og_pad_corridor_at(l, (float)a), lb = og_pad_corridor_at(l, (float)b);
		double ra = og_pad_corridor_at(r, (float)a), rb = og_pad_corridor_at(r, (float)b);
		if ((la - ra) * (lb - rb) < 0)
			pts[n++] = a + (b - a) * (la - ra) / ((la - ra) - (lb - rb));
		for (int k = 0; k < 2; k++) {
			double ca = (k ? ra : la) - cref, cb = (k ? rb : lb) - cref;
			if (ca * cb < 0)
				pts[n++] = a + (b - a) * ca / (ca - cb);
		}
		for (int k = 0; k < n; k++) {
			double h = pts[k], d = dir > 0 ? h - h0 : h0 - h;
			double c = fmin(og_pad_corridor_at(l, (float)h), og_pad_corridor_at(r, (float)h));
			double f = (d > 0 ? d : 0) + K * fmax(0, c - cref);
			best = f < best ? f : best;
		}
	}
	return best > 0 ? best : 0;
}

/* ---- time of day, grading, palette ---------------------------------------------------------------- */

typedef struct tblend_d {
	double sky[6][3], cloud[6][3], tint[3], lift[3];
	double sat, el, az, night, cov, ray, fog[2];
} tblend_d;

static void time_blend(double t, tblend_d *r)
{
	int i0 = ((int)floor(t) % 5 + 5) % 5, i1 = (i0 + 1) % 5;
	double f = t - floor(t);
	f = f * f * (3 - 2 * f);
	const og_time_def *A = &TIMES[i0], *B = &TIMES[i1];
#define L(a, b) ((a) + ((b) - (a)) * f)
	for (int i = 0; i < 6; i++) {
		double ca[3], cb[3];
		hexc(A->sky[i], ca);
		hexc(B->sky[i], cb);
		mixc(ca, cb, f, r->sky[i]);
		hexc(A->cloud[i], ca);
		hexc(B->cloud[i], cb);
		mixc(ca, cb, f, r->cloud[i]);
	}
	for (int i = 0; i < 3; i++) {
		r->tint[i] = L((double)A->tint[i], (double)B->tint[i]);
		r->lift[i] = L((double)A->lift[i], (double)B->lift[i]);
	}
	r->sat = L((double)A->sat, (double)B->sat);
	r->el = L((double)A->el, (double)B->el);
	r->az = L((double)A->az, (double)B->az);
	r->night = L((double)A->night, (double)B->night);
	r->cov = L((double)A->cov, (double)B->cov);
	r->ray = L((double)A->ray, (double)B->ray);
	r->fog[0] = L((double)A->fog[0], (double)B->fog[0]);
	r->fog[1] = L((double)A->fog[1], (double)B->fog[1]);
#undef L
	if (i0 == 3) {
		r->el = f < .5 ? .015 + (-.08 - .015) * f * 2 : -.08 + (.27 + .08) * (f - .5) * 2;
		r->az = f < .5 ? A->az : B->az;
	}
	if (i0 == 4) {
		r->el = f < .5 ? .27 + (-.08 - .27) * f * 2 : -.08 + (.06 + .08) * (f - .5) * 2;
		r->az = f < .5 ? A->az : B->az;
	}
	r->night = r->night > .5 ? 1 : 0;
	if (i0 == 3)
		r->night = f > .5 ? 1 : 0;
	if (i0 == 4)
		r->night = f < .5 ? 1 : 0;
}

void og_time_blend(float t, og_tblend *o)
{
	tblend_d r;
	time_blend(t, &r);
	for (int i = 0; i < 6; i++)
		for (int c = 0; c < 3; c++) {
			o->sky[i][c] = (float)r.sky[i][c];
			o->cloud[i][c] = (float)r.cloud[i][c];
		}
	for (int c = 0; c < 3; c++) {
		o->tint[c] = (float)r.tint[c];
		o->lift[c] = (float)r.lift[c];
	}
	o->sat = (float)r.sat;
	o->el = (float)r.el;
	o->az = (float)r.az;
	o->night = (float)r.night;
	o->cov = (float)r.cov;
	o->ray = (float)r.ray;
	o->fog[0] = (float)r.fog[0];
	o->fog[1] = (float)r.fog[1];
}

typedef struct grader {
	double tint[3], lift[3], sat;
} grader;

static grader make_grader(const tblend_d *tp, int weather)
{
	grader g;
	memcpy(g.tint, tp->tint, sizeof(g.tint));
	memcpy(g.lift, tp->lift, sizeof(g.lift));
	g.sat = tp->sat;
	if (weather == 2) {
		for (int i = 0; i < 3; i++)
			g.tint[i] *= .86;
		g.sat *= .85;
	}
	if (weather == 1) {
		for (int i = 0; i < 3; i++)
			g.lift[i] += .03;
		g.sat *= .92;
	}
	return g;
}
static void grade(const grader *g, const double c[3], double o[3])
{
	double v[3];
	for (int i = 0; i < 3; i++)
		v[i] = c[i] * g->tint[i] + g->lift[i];
	double l = .3 * v[0] + .55 * v[1] + .15 * v[2];
	for (int i = 0; i < 3; i++) {
		double x = l + (v[i] - l) * g->sat;
		o[i] = x < 0 ? 0 : (x > 1 ? 1 : x);
	}
}
static void ramp_d(const uint32_t r[6], double o[6][3])
{
	for (int i = 0; i < 6; i++)
		hexc(r[i], o[i]);
}
static void ramp_mix(double r[6][3], const uint32_t with[6], double t)
{
	for (int i = 0; i < 6; i++) {
		double c[3];
		hexc(with[i], c);
		mixc(r[i], c, t, r[i]);
	}
}
static void season_grass(const uint32_t base[6], int season, double o[6][3])
{
	ramp_d(base, o);
	if (season == 0)
		ramp_mix(o, GR_SPRING, .3);
	if (season == 2)
		ramp_mix(o, GR_GOLD, .5);
	if (season == 3)
		ramp_mix(o, GR_STRAW, .75);
}
static void season_ground(const uint32_t base[6], int season, double o[6][3])
{
	ramp_d(base, o);
	if (season == 2)
		ramp_mix(o, DIRT, .25);
	if (season == 3)
		ramp_mix(o, GR_STRAW, .4);
}

void og_palette(const og_wstate *s, const og_cam *cam, float out[OG_NRAMPS * OG_RAMP][3], float fog_col[3])
{
	tblend_d tp;
	time_blend(s->time, &tp);
	grader g = make_grader(&tp, s->weather);
	const og_place_def *A = place_a(s), *B = place_b(s);
	int se = clampi(s->season, 0, 3);
	double sky[6][3], cloud[6][3], c[3];
	memcpy(sky, tp.sky, sizeof(sky));
	memcpy(cloud, tp.cloud, sizeof(cloud));
	if (s->weather == 2)
		for (int i = 0; i < 6; i++) {
			hexc(GREY[i], c);
			grade(&g, c, c);
			mixc(sky[i], c, .5, sky[i]);
			mixc(cloud[i], c, .55, cloud[i]);
		}
	if (s->weather == 3 || s->weather == 1)
		for (int i = 0; i < 6; i++) {
			hexc(GREY[i + 1 < 5 ? i + 1 : 5], c);
			grade(&g, c, c);
			mixc(sky[i], c, .3, sky[i]);
		}
	double wb = band_w(s, cam->z + 70);
	double tint[3][3];
	for (int i = 0; i < 3; i++) {
		double a[3], b[3];
		hexc(A->tint[i], a);
		hexc(B->tint[i], b);
		mixc(a, b, wb, tint[i]);
		grade(&g, tint[i], tint[i]);
	}
	const double *sh = sky[3];
	double dist[6][3];
	mixc(sh, tint[0], .45, dist[0]);
	mixc(sh, tint[0], .7, dist[1]);
	mixc(sh, tint[1], .55, dist[2]);
	mixc(sh, tint[1], .8, dist[3]);
	mixc(sh, tint[2], .8, dist[4]);
	mixc(sh, tint[2], .38, dist[5]);
	double gA[6][3], gB[6][3], grA[6][3], grB[6][3];
	if (A->snow)
		ramp_d(A->grass, gA);
	else
		season_grass(A->grass, se, gA);
	if (B->snow)
		ramp_d(B->grass, gB);
	else
		season_grass(B->grass, se, gB);
	if (A->snow)
		ramp_d(A->ground, grA);
	else
		season_ground(A->ground, se, grA);
	if (B->snow)
		ramp_d(B->ground, grB);
	else
		season_ground(B->ground, se, grB);
	double ww = band_w(s, cam->z + 8);
	const uint32_t *water = (ww > .5 ? B : A)->water;

	/* R: [sky, dist, grA, grB, gA, gB, BARK, BIRCH, LEAF, PINE, CYP, MOSS, FERN, water, POPPY, BONNET, CONE, DAISY,
	 *     FIRE, GOLD, SNOW, BLOSSOM, ROCK, life, cloud, DIRT, LIME, SAND, W_SEA, CACT, SUNF, CAP, GLOW, REDW, CEDAR,
	 *     FUNGI]; graded unless noted */
	enum { K_D, K_DG, K_H, K_HG, K_LIFE }; /* doubles as-is, doubles graded, hex as-is, hex graded, life */
	struct {
		int kind;
		const double (*d)[3];
		const uint32_t *h;
	} R[OG_NRAMPS] = {
		{K_D, (const double(*)[3])sky, 0},    {K_D, (const double(*)[3])dist, 0},  {K_DG, (const double(*)[3])grA, 0},
		{K_DG, (const double(*)[3])grB, 0},   {K_DG, (const double(*)[3])gA, 0},   {K_DG, (const double(*)[3])gB, 0},
		{K_HG, 0, BARK},                      {K_HG, 0, BIRCH},                    {K_HG, 0, LEAF[se]},
		{K_HG, 0, PINE},                      {K_HG, 0, CYP[se]},                  {K_HG, 0, MOSS},
		{K_HG, 0, FERN[se]},                  {K_HG, 0, water},                    {K_HG, 0, POPPY},
		{K_HG, 0, BONNET},                    {K_HG, 0, CONE},                     {K_HG, 0, DAISY},
		{K_HG, 0, FIRE},                      {K_HG, 0, GOLD},                     {K_HG, 0, SNOW},
		{K_HG, 0, BLOSSOM},                   {K_HG, 0, ROCK},                     {K_LIFE, 0, LIFE},
		{K_D, (const double(*)[3])cloud, 0},  {K_HG, 0, DIRT},                     {K_HG, 0, LIME},
		{K_HG, 0, SAND},                      {K_HG, 0, W_SEA},                    {K_HG, 0, CACT},
		{K_HG, 0, SUNF},                      {K_HG, 0, CAP},                      {K_H, 0, GLOW},
		{K_HG, 0, REDW},                      {K_HG, 0, CEDAR},                    {K_HG, 0, FUNGI},
	};
	for (int r = 0; r < OG_NRAMPS; r++)
		for (int i = 0; i < OG_RAMP; i++) {
			double v[3];
			if (R[r].d)
				memcpy(v, R[r].d[i], sizeof(v));
			else
				hexc(R[r].h[i], v);
			int graded = R[r].kind == K_DG || R[r].kind == K_HG || (R[r].kind == K_LIFE && i < 4);
			if (graded)
				grade(&g, v, v);
			for (int k = 0; k < 3; k++)
				out[r * OG_RAMP + i][k] = (float)v[k];
		}
	for (int k = 0; k < 3; k++)
		fog_col[k] = (float)dist[5][k];
}

/* ---- draw()'s uniforms ---------------------------------------------------------------------------- */

void og_frame(const og_wstate *s, int w, int h, og_frame_uniforms *u, og_cam *cam_out)
{
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	og_world_params(s, pa, pb);
	og_cam cam = og_camera(s, pa, pb);
	tblend_d tp;
	time_blend(s->time, &tp);
	double F = h * .9;
	/* horizon: per-place offset plus terrain-following pitch (eased because centerY is smooth) */
	u->hz_px = (float)((double)cam.hz * h - (double)cam.slope * F * 1.1);
	const og_place_def *A = place_a(s), *B = place_b(s);
	memcpy(u->bka, A->bk, sizeof(u->bka));
	memcpy(u->bkb, B->bk, sizeof(u->bkb));
	memcpy(u->bka2, A->bk2, sizeof(u->bka2));
	memcpy(u->bkb2, B->bk2, sizeof(u->bkb2));
	u->seed[0] = (float)(1 + s->place * 7919);
	u->seed[1] = (float)(1 + s->placeB * 7919);
	int wx = s->weather;
	double cov = tp.cov;
	if (wx == 2)
		cov = .92;
	if (wx == 1 || wx == 3)
		cov = cov > .65 ? cov : .65;
	u->sun[0] = (float)tp.az;
	u->sun[1] = (float)tp.el;
	u->sun[2] = (float)tp.night;
	u->sun[3] = (float)cov;
	double wc = band_w(s, cam.z + 40);
#define L(a, b) ((double)(a) + ((double)(b) - (double)(a)) * wc)
	for (int i = 0; i < 4; i++)
		u->cld[i] = (float)L(A->cl[i], B->cl[i]);
	if (wx == 2) {
		static const float c2[4] = {1, 0, 0, .95f};
		memcpy(u->cld, c2, sizeof(c2));
	}
	if (wx == 3) {
		static const float c3[4] = {.6f, .2f, .5f, 0};
		memcpy(u->cld, c3, sizeof(c3));
	}
	double fb = L(A->fb, B->fb);
	if (wx == 1)
		fb = fb > .8 ? fb : .8;
	u->xtra[0] = (float)L(A->cf, B->cf);
#undef L
	u->xtra[1] = (float)fb;
	/* plugin: the reference flips the glow on for both places of a band ((A || B) && night) and the sea
	 * backdrop at the band's middle (camZ + 70); here both are weights the shader dissolves per object / per
	 * pixel: the glow follows the band at camZ + 30, the sea the band at camZ + 70. Without a band (and at
	 * the band's ends) they are the reference's 0 / 1. */
	double gw = A->glow + (double)(B->glow - A->glow) * band_w(s, cam.z + 30);
	u->glow_w = (float)gw;
	u->xtra[2] = (float)(gw * (tp.night > .5 ? 1 : 0));
	u->xtra[3] = (float)(A->sea + ((double)B->sea - A->sea) * band_w(s, cam.z + 70));
	double snow_cover = (s->season == 3 ? .7 : 0) + (wx == 3 ? .35 : 0);
	if (snow_cover > 1)
		snow_cover = 1;
	u->sea[0] = (float)s->season;
	u->sea[1] = (float)snow_cover;
	u->sea[2] = s->season == 3 ? 1.0f : 0.0f;
	u->sea[3] = s->season == 0 ? .4f : 0.0f;
	u->wx[0] = wx == 2 ? 1.0f : 0.0f;
	u->wx[1] = wx == 3 ? .8f : 0.0f;
	u->wx[2] = wx == 1 ? 1.0f : (wx == 2 ? .3f : 0.0f);
	u->wx[3] = wx == 4 ? 1.0f : 0.0f;
	double fog0 = tp.fog[0], fog1 = tp.fog[1];
	if (wx == 1)
		fog0 = 1.5, fog1 = 24;
	if (wx == 2)
		fog0 = 4, fog1 = 34;
	if (wx == 3)
		fog0 = 4, fog1 = 32;
	u->fog[0] = (float)fog0;
	u->fog[1] = (float)(fog1 < 42 ? fog1 : 42);
	double tree_amt = (double)pa[0][0] + pa[0][1] + pa[0][2] + pa[0][3] + pa[7][0] + pa[7][2] * 1.5;
	if (tree_amt > 1)
		tree_amt = 1;
	u->ray = (float)(tp.ray * tree_amt * (wx == 2 ? 0 : wx == 1 ? 1.3 : 1));
	/* the controller: mist eases the fog toward a thick bank (never thinner), bloom adds to the shafts */
	if (s->pad.mist > 0.0f) {
		float m = s->pad.mist < 1.0f ? s->pad.mist : 1.0f;
		m = m * m * (3.0f - 2.0f * m); /* flat at both ends: the bank starts and leaves gently */
		u->fog[0] += fminf(0.0f, OG_PAD_FOG0 - u->fog[0]) * m;
		u->fog[1] += fminf(0.0f, OG_PAD_FOG1 - u->fog[1]) * m;
	}
	if (s->pad.bloom > 0.0f)
		u->ray += s->pad.bloom;
	if (cam_out)
		*cam_out = cam;
}

/* ---- particles (analytic in time -> reproducible) ------------------------------------------------- */

/* hsh, with the JS number semantics: the first products are exact (small integers), |0 wraps to int32;
 * the second multiply happens in doubles (an int32 times 1274126177 exceeds 2^53, so it rounds) before
 * |0 takes the low 32 bits of the rounded value. */
static double hsh(double a, double b)
{
	int64_t s = (int64_t)a * 374761393LL + (int64_t)b * 668265263LL;
	int32_t h = (int32_t)(uint32_t)(uint64_t)s;
	int32_t x = h ^ (int32_t)((uint32_t)h >> 13);
	double prod = (double)x * 1274126177.0; /* rounded like JS */
	h = (int32_t)(uint32_t)(uint64_t)(int64_t)prod;
	uint32_t r = (uint32_t)(h ^ (int32_t)((uint32_t)h >> 16));
	return r / 4294967296.0;
}

/* a particle's place in the night thin-out / fill-in order (golden-ratio keys over its spawn id, [0, 1)) */
static double night_key(int id) { return fmod((id + 1) * 0.6180339887498949 + .5, 1.0); }

typedef struct pctx {
	const og_cam *cam;
	double cy, sy, F, w, h, hzp;
	int n;
	float (*pt)[4], (*pf)[4];
	int *ids; /* NULL or each particle's spawn id */
} pctx;

static int proj(const pctx *c, double x, double y, double z, double o[3])
{
	double rx = x - c->cam->x, ry = y - c->cam->y, rz = z - c->cam->z;
	double dz = rx * c->sy + rz * c->cy;
	if (dz < .4)
		return 0;
	double dx = rx * c->cy - rz * c->sy;
	o[0] = dx / dz * c->F + c->w / 2;
	o[1] = ry / dz * c->F + c->hzp + c->h / 2;
	o[2] = dz;
	return 1;
}
static void push_id(pctx *c, int id, double x, double y, double z, double type, double fr, double rm, double ri,
		    double scl)
{
	if (c->n >= OG_NPART) /* out.slice(0,40) */
		return;
	if (c->ids)
		c->ids[c->n] = id;
	float *t = c->pt[c->n], *f = c->pf[c->n];
	t[0] = (float)x, t[1] = (float)y, t[2] = (float)z, t[3] = (float)type;
	f[0] = (float)fr, f[1] = (float)rm, f[2] = (float)ri, f[3] = (float)scl;
	c->n++;
}

int og_particles(const og_wstate *st, const og_cam *cam, int w, int h, float F, float hzp, float pt[OG_NPART][4],
		 float pf[OG_NPART][4])
{
	return og_particles_ids(st, cam, w, h, F, hzp, pt, pf, NULL);
}

int og_particles_ids(const og_wstate *st, const og_cam *cam, int w, int h, float F, float hzp, float pt[OG_NPART][4],
		     float pf[OG_NPART][4], int ids[OG_NPART])
{
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	og_world_params(st, pa, pb);
	tblend_d tp;
	time_blend(st->time, &tp);
	pctx C = {cam, cos(cam->yaw), sin(cam->yaw), F, w, h, hzp, 0, pt, pf, ids};
	const double T = st->T;
	double p[OG_NPARAM][4];
	p_at(st, cam->z + 8, pa, pb, p);
	/* the night weight: the reference's snapped flag, or the plugin's eased night (Drift), against which each
	 * bird and butterfly thins out (its key < nw: gone) and each firefly fills in (key < nw: there). At 0 or
	 * 1 the set is the reference's. */
	double nw = st->pnight_on ? (st->pnight > 1 ? 1 : (st->pnight > 0 ? st->pnight : 0)) : (tp.night > .5 ? 1 : 0);
	/* fireflies also come out at dusk (2.6..3.9); with the eased night that window's edges ease too (over 0.05
	 * of time, 3.5 s of Drift) */
	double dusk = st->time > 2.6 && st->time < 3.9 ? 1 : 0;
	if (st->pnight_on) {
		double a = (st->time - 2.6) / .05, b = (3.9 - st->time) / .05;
		a = a < 0 ? 0 : (a > 1 ? 1 : a);
		b = b < 0 ? 0 : (b > 1 ? 1 : b);
		dusk = a < b ? a : b;
	}
	double ffw = nw > dusk ? nw : dusk;
	double scl = og_particle_scl(h);
	/* Petals: butterflies and fireflies leave OG_PETAL_RESERVE slots for the petals pushed last */
	int lim = st->weather == 4 ? OG_NPART - OG_PETAL_RESERVE : OG_NPART;
	double pr[3];
	/* birds: flocks crossing the sky */
	if (nw < 1 && st->weather != 2) {
		for (int f = 0; f < 2; f++) {
			double per = 34 + f * 13, ph = (T + f * 17) / per, n = floor(ph), q = ph - n;
			if (hsh(n, f) < .75) {
				double dir = hsh(n, f + 9) < .5 ? 1 : -1, el = .12 + .2 * hsh(n, f + 3);
				int big = hsh(n, f + 5) < .5;
				for (int k = 0; k < 4; k++) {
					double ax = dir * (-.9 + 1.8 * q) - k * .018 * dir + cam->yaw * 0;
					double ey = el + (k % 2 ? 1 : -1) * k * .008 + .006 * sin(T * .6 + k);
					double sx = tan(ax - cam->yaw) * F + w / 2.0, syy = ey * F + hzp + h / 2.0;
					static const int frs[4] = {0, 1, 2, 1};
					int fr = frs[(int)fmod(floor(T * 7 + k * 1.3), 4)];
					int gull = p[9][0] > .5;
					if (night_key(f * 4 + k) < nw)
						continue;
					push_id(&C, f * 4 + k, sx, syy, 1e8, 0, fr, gull ? 20 : 23, gull ? 5 : 0, big ? scl : 1);
				}
			}
		}
	}
	const double span = 24;
	/* butterflies near flowers */
	double flw = p[1][3];
	if (nw < 1 && st->season != 3 && st->weather != 2 && flw > .2) {
		for (int k = 0; k < 8; k++) {
			double base = hsh(k, 1) * span;
			double m = floor((cam->z + 1.5 - base) / span);
			double z0 = base + (m + 1) * span;
			double z = z0 + .3 * sin(T * .5 + k);
			double side = hsh(m, k) < .5 ? -1 : 1;
			double x = path_x(z) + side * (.5 + 2.5 * hsh(m, k + 20)) + .3 * sin(T * .7 + k);
			double y = center_y(st, z, pa, pb) + .25 + .5 * hsh(m, k + 40) + .12 * sin(T * 2.3 + k) +
				   .05 * sin(T * 9 + k);
			if (night_key(100 + k) < nw)
				continue;
			if (proj(&C, x, y, z, pr) && pr[2] < 18 && C.n < lim)
				push_id(&C, 100 + k, pr[0], pr[1], pr[2], 1, fmod(floor(T * 8 + k), 2), 0, 0, pr[2] < 4 ? 2 * scl : scl);
		}
	}
	/* fireflies */
	if (ffw > 0) {
		for (int k = 0; k < 16; k++) {
			if (!(night_key(200 + k) < ffw))
				continue;
			double sp2 = 18, base = hsh(k, 2) * sp2;
			double m = floor((cam->z + 1 - base) / sp2);
			double z = base + (m + 1) * sp2 + .4 * sin(T * .3 + k);
			double x = path_x(z) + (hsh(m, k + 60) - .5) * 6 + .4 * sin(T * .4 + k * 2);
			double y = center_y(st, z, pa, pb) + .2 + 1.4 * hsh(m, k + 70) + .2 * sin(T * .5 + k);
			double pulse = sin(T * 1.3 * (.6 + hsh(k, 3)) + k * 2.1) * .5 + .5;
			if (pulse < .35)
				continue;
			if (proj(&C, x, y, z, pr) && pr[2] < 22 && C.n < lim)
				push_id(&C, 200 + k, pr[0], pr[1], pr[2], 2, pulse > .75 ? 1 : 0, 0, 0, scl);
		}
	}
	/* falling leaves / petals */
	int autumn = st->season == 2, spring = st->season == 0;
	if (st->weather == 4) {
		/* the Petals weather: the plugin's one deliberate change from the reference, where its 14 petals
		 * (up to 16 u ahead, falling from 6.5 u up) touch ~0.01 % of the frame. Here 36 petals drift
		 * within 9 u and about 3.5 u either side of the path, tumble (the three sprite frames) and sway
		 * in the wind as they fall past eye height into the grass, take the bright pinks of the blossom
		 * ramp (poppy reds where poppies grow) and draw at 2x, or OG_PETAL_MAX_SCALE (3x) within 5 u: a
		 * 6x3 px petal at 480x270, 24x12 at 1080p. The leaves of spring and autumn without
		 * Petals are the reference's (below). */
		for (int k = 0; k < OG_PETAL_COUNT; k++) {
			double sp2 = 8, base = hsh(k, 4) * sp2;
			double m = floor((cam->z + 1 - base) / sp2);
			double z = base + (m + 1) * sp2;
			/* falling from 1.8 u over the eye to 0.35 u over the ground (into the grass and flowers), so
			 * they cross the view in front of the ground rather than behind it */
			double top = p[4][1] + 1.8, bot = .35, rg = top - bot;
			double fall = .25 + .15 * hsh(k, 5);
			double yy = fmod(T * fall + hsh(k, 6) * rg, rg);
			double y = center_y(st, z, pa, pb) + top - yy;
			double x = path_x(z) + (hsh(m, k + 80) - .5) * 7 + .6 * sin(T * .9 + k * 1.7) + .25 * sin(T * 2.3 + k);
			double rm = 8, ri = 2 + floor(hsh(m, k) * 4);
			if (!autumn) {
				rm = p[2][2] > .5 ? 14 : 21;
				ri = 3 + floor(hsh(m, k) * 2);
			}
			if (proj(&C, x, y, z, pr) && pr[2] < 13)
				push_id(&C, 300 + k, pr[0], pr[1], pr[2], 3, fmod(floor(T * 3 + k), 3), rm, ri,
				     (pr[2] < 5 ? OG_PETAL_MAX_SCALE : 2) * scl);
		}
	} else if (autumn || spring) {
		for (int k = 0; k < 7; k++) {
			double sp2 = 16, base = hsh(k, 4) * sp2;
			double m = floor((cam->z + 1 - base) / sp2);
			double z = base + (m + 1) * sp2;
			double fall = .35 + .25 * hsh(k, 5);
			double yy = fmod(T * fall + hsh(k, 6) * 7, 7);
			double y = center_y(st, z, pa, pb) + 6.5 - yy;
			double x = path_x(z) + (hsh(m, k + 80) - .5) * 5 + .35 * sin(T * 1.7 + k);
			double rm = 8, ri = 2 + floor(hsh(m, k) * 4);
			if (spring) {
				rm = p[2][2] > .5 ? 14 : 21;
				ri = 3 + floor(hsh(m, k) * 3);
			}
			if (proj(&C, x, y, z, pr) && pr[2] < 20)
				push_id(&C, 400 + k, pr[0], pr[1], pr[2], 3, fmod(floor(T * 3 + k), 3), rm, ri,
					pr[2] < 4 ? 2 * scl : scl);
		}
	}
	return C.n;
}

/* ---- Journey and the deferred band ---------------------------------------------------------------- */

static double rng01(og_wstate *s)
{
	uint32_t x = s->rng ? s->rng : 0x9e3779b9u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	s->rng = x;
	return (x >> 8) / 16777216.0;
}

static int band_exists(const og_wstate *s) { return s->band0 < OG_BAND_NONE; }
int og_world_band_active(const og_wstate *s) { return band_exists(s); }

static double band_len(const og_wstate *s, int quick)
{
	double len = quick ? OG_BAND_QUICK : (double)s->growin_s * OG_BASE * s->speed;
	return len < .5 ? .5 : len;
}

static void band_clear(og_wstate *s)
{
	s->band0 = OG_BAND_NONE;
	s->band1 = OG_BAND_NONE + 1;
}

/* scheduleNext: a neighbour not picked in the last 4 (any neighbour if all were) */
static void schedule_next(og_wstate *s, double from_z)
{
	const int *nx = NEXT[clampi(s->place, 0, OG_NPLACES - 1)];
	int opts[6], no = 0, all = 0;
	while (nx[all] >= 0)
		all++;
	for (int i = 0; i < all; i++) {
		int seen = 0;
		for (int r = 0; r < 4; r++)
			if (s->recent[r] == nx[i])
				seen = 1;
		if (!seen)
			opts[no++] = nx[i];
	}
	const int *pool = no ? opts : nx;
	int np = no ? no : all;
	int n = pool[(int)floor(rng01(s) * np)];
	/* recent.push(n); if (recent.length > 4) recent.shift(); (recent[] is oldest-first, -1 = empty) */
	int len = 0;
	while (len < 4 && s->recent[len] >= 0)
		len++;
	if (len == 4) {
		memmove(s->recent, s->recent + 1, 3 * sizeof(int));
		len = 3;
	}
	s->recent[len] = n;
	s->jnext = n;
	s->jnext_z = from_z;
}

/* a band's lead: OG_BAND_LEAD, or more at a high flight rate so the camera cannot reach the band before its
 * ease is full (1.2 x the distance flown over OG_BAND_EASE_S at the current rate) */
static double band_lead(const og_wstate *s)
{
	double l = (double)s->rate * OG_BAND_EASE_S * 1.2;
	return l > OG_BAND_LEAD ? l : OG_BAND_LEAD;
}

static void start_band(og_wstate *s, int place, int quick)
{
	if (place == s->place)
		return;
	s->placeB = place;
	s->band0 = s->camZ + band_lead(s);
	s->band1 = s->band0 + band_len(s, quick);
	s->band_age = 0;
}

void og_world_request_place(og_wstate *s, int place, int quick, float growin_s)
{
	if (place < 0 || place >= OG_NPLACES)
		return;
	s->growin_s = growin_s;
	if (band_exists(s)) {
		/* deferred, latest wins (every band starts at the visible edge, so an existing band is showing) */
		if (place == s->placeB) {
			s->pending = -1;
		} else {
			s->pending = place;
			s->pending_quick = quick;
		}
		return;
	}
	s->pending = -1;
	s->jnext = -1; /* a Journey place only planned (no band yet) gives way: nothing of it is drawn */
	start_band(s, place, quick);
}

void og_journey_tick(og_wstate *s, float dt)
{
	if (band_exists(s) && s->band_age < OG_BAND_EASE_S + OG_BAND_SETTLE_S && dt > 0)
		s->band_age = fminf(OG_BAND_EASE_S + OG_BAND_SETTLE_S, s->band_age + dt);
	/* a band ends once the camera is past it and its ease has been full for OG_BAND_SETTLE_S (else the weight
	 * behind it, or the cloud cover's per-second dissolve, would step) */
	if (band_exists(s) && s->camZ > s->band1 + 6 && s->band_age >= OG_BAND_EASE_S + OG_BAND_SETTLE_S) {
		double end = s->band1;
		s->place = s->placeB;
		band_clear(s);
		if (s->pending >= 0) {
			int p = s->pending, q = s->pending_quick;
			s->pending = -1;
			start_band(s, p, q);
		}
		if (!band_exists(s) && s->journey) {
			double from = end + OG_JOURNEY_HOLD;
			if (from < s->camZ + OG_JOURNEY_LEAD)
				from = s->camZ + OG_JOURNEY_LEAD;
			schedule_next(s, from);
		}
	} else if (s->journey && !band_exists(s) && s->jnext < 0) {
		schedule_next(s, s->camZ + (40 > OG_JOURNEY_LEAD ? 40 : OG_JOURNEY_LEAD));
	}
	/* Journey's planned place: its band starts once it is a band's lead ahead (never nearer) */
	if (s->journey && !band_exists(s) && s->jnext >= 0 && s->camZ + band_lead(s) >= s->jnext_z) {
		double z = s->jnext_z, lead = s->camZ + band_lead(s);
		s->placeB = s->jnext;
		s->jnext = -1;
		s->band0 = z > lead ? z : lead;
		s->band1 = s->band0 + band_len(s, 0);
		s->band_age = 0;
	}
}

void og_journey_set(og_wstate *s, int on)
{
	s->journey = on ? 1 : 0;
	/* on: plan now if idle (else og_journey_tick plans when the band ends). off: a planned place is dropped
	 * (nothing of it is drawn yet); a band already started is showing, so it finishes rather than popping back. */
	if (!on)
		s->jnext = -1;
	if (on && !band_exists(s) && s->jnext < 0) {
		s->placeB = s->place;
		schedule_next(s, s->camZ + (40 > OG_JOURNEY_LEAD ? 40 : OG_JOURNEY_LEAD));
	}
}

void og_time_drift(og_wstate *s, float dt) { s->time = (float)fmod(s->time + dt / 70.0, 5.0); }

/* ---- plugin side: v0.1 migration and the audio mapping (not in the reference) --------------------- */

int og_place_from_look(const char *look)
{
	static const struct {
		const char *look, *place;
	} MAP[] = {{"frost", "snow"},     {"lichen", "mushroom"},  {"roots", "redwood"},       {"tide", "dunes"},
		   {"grass", "prairie"},  {"canopy", "old_growth"}, {"fern", "gully"},        {"oldgrowth", "old_growth"},
		   {"meadow", "meadow"},  {"poppy", "poppy"},      {"iris", "meadow"},         {"bluebonnet", "bluebonnet"}};
	if (!look)
		return -1;
	for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++)
		if (!strcmp(look, MAP[i].look))
			return og_place_find(MAP[i].place);
	return -1;
}

const char *og_migrate_place(const char *look, long long autocycle_min)
{
	if (autocycle_min > 0)
		return "journey";
	int p = og_place_from_look(look);
	return og_place_id(p >= 0 ? p : 0);
}

static float clamp01f(float x) { return x >= 0.0f ? (x <= 1.0f ? x : 1.0f) : 0.0f; } /* NaN -> 0 */

void og_world_drive(og_wstate *s, float dt, float push, float flash, float shimmer, float music, int hold)
{
	if (!(dt >= 0.0f))
		dt = 0.0f;
	if (dt > 0.1f)
		dt = 0.1f;
	push = clamp01f(push);
	flash = clamp01f(flash);
	shimmer = clamp01f(shimmer);
	music = clamp01f(music);
	float a = 1.0f - expf(-dt / OG_PUSH_TAU);
	s->push_eased += (push - s->push_eased) * a;
	s->music_gate += ((hold ? 0.0f : 1.0f) - s->music_gate) * a; /* Hold eases, never steps */
	float speed = s->speed > 0.0f ? s->speed : 1.0f;
	int first = !(s->speed_e > 0.0f);
	if (first)
		s->speed_e = speed;
	/* a typed Speed change eases too, in log space (a 0.25 -> 3 jump is a ratio, not a distance) */
	s->speed_e = expf(logf(s->speed_e) + (logf(speed) - logf(s->speed_e)) * a);
	float pm = music * s->push_eased * s->music_gate;
	/* the controller's surge, not gated by Music or Hold: og_pad has eased it already (attack ~0.3 s, release
	 * ~0.45 s, inside its rate bound), so it is taken as it is; a second pole here made the attack ~1.5 s */
	s->surge_e = clamp01f(s->pad.surge);
	if (s->surge_e > pm)
		pm = s->surge_e;
	float target = (float)OG_BASE * s->speed_e * (1.0f + 1.5f * pm);
	float smul = s->pad.speed_mul;
	if (smul != 1.0f || s->surge_e > 0.0f) {
		/* the speed bend, inside [OG_PAD_RATE_MIN x setting, OG_PAD_RATE_MAX x BASE] */
		if (!(smul > 0.0f)) /* NaN, 0: no bend */
			smul = 1.0f;
		target *= smul;
		float lo = OG_PAD_RATE_MIN * (float)OG_BASE * s->speed_e, hi = OG_PAD_RATE_MAX * (float)OG_BASE;
		target = target < lo ? lo : (target > hi ? hi : target);
	}
	/* no-jolt cap: the rate changes by under OG_RATE_STEP per 1/60 s step, whatever moved it */
	if (first || !(s->rate > 0.0f)) {
		s->rate = target;
	} else {
		float k = expf(OG_RATE_STEP * dt * 60.0f);
		float lo = s->rate / k, hi = s->rate * k;
		s->rate = target < lo ? lo : (target > hi ? hi : target);
	}
	s->camZ += (double)s->rate * dt;
	s->T += dt;
	/* kick light: eased attack toward the hit, eased release (never a one-frame step) */
	float hit = flash * music;
	float pf = clamp01f(s->pad.flash);
	if (pf > hit)
		hit = pf; /* the controller's flash: a light hit, not gated by Music */
	float k = hit > s->lift ? OG_LIFT_ATTACK : OG_LIFT_RELEASE;
	s->lift += (hit - s->lift) * (1.0f - expf(-dt / k));
	if (!isfinite(s->lift) || s->lift < 1e-6f)
		s->lift = 0.0f;
	float sw = 1.0f + OG_SWAY_GAIN * shimmer * music;
	s->sway += (sw - s->sway) * (1.0f - expf(-dt / OG_SWAY_TAU));
	if (!isfinite(s->sway))
		s->sway = 1.0f;
	/* the clear corridor, eased per height while steer is off rest (og_camera reads it), with two poles (no
	 * step in the camera's speed either): it narrows within the time the look-ahead gives (og_pad_corridor_ahead
	 * at this rate, over 6 taus: ~98 % there) and opens with OG_PAD_COR_WIDEN. Steer at rest: nothing to do, and the
	 * next touch starts from the corridor as it is (the stick starts at 0, so nothing steps). */
	if (s->pad.steer_x != 0.0f || s->pad.steer_y != 0.0f) {
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4], tl[OG_PAD_COR_NB], tr[OG_PAD_COR_NB];
		og_world_params(s, pa, pb);
		og_pad_corridor(s, pa, pb, tl, tr);
		int first_touch = !s->pad_cor_on;
		if (!s->pad_cor_on) {
			for (int i = 0; i < OG_PAD_COR_NB; i++) {
				s->pad_cor_l1[i] = s->pad_cor_l[i] = tl[i];
				s->pad_cor_r1[i] = s->pad_cor_r[i] = tr[i];
			}
			s->pad_cor_on = 1;
		} else {
			float rate = s->rate > 0.1f ? s->rate : 0.1f, tn = og_pad_corridor_ahead(rate) / rate / 6.0f;
			tn = tn < 0.04f ? 0.04f : (tn > 0.35f ? 0.35f : tn);
			float an = 1.0f - expf(-dt / tn), aw = 1.0f - expf(-dt / OG_PAD_COR_WIDEN);
#define OG_EASE2(a1, a2, t)                                         \
	do {                                                        \
		a1 += ((t) - a1) * ((t) < a1 ? an : aw);            \
		a2 += (a1 - a2) * (a1 < a2 ? an : aw);              \
	} while (0)
			for (int i = 0; i < OG_PAD_COR_NB; i++) {
				OG_EASE2(s->pad_cor_l1[i], s->pad_cor_l[i], tl[i]);
				OG_EASE2(s->pad_cor_r1[i], s->pad_cor_r[i], tr[i]);
			}
#undef OG_EASE2
		}
		/* the floor's lift (og_camera): eased toward the highest floor ahead (pad_lift_target) on a curve, its
		 * speed at most OG_PAD_LIFT_V (scaled by the square root of the rate over Speed 1's) and itself eased, so
		 * a cliff the steer meets lifts the camera early and smoothly */
		double lt = pad_lift_target(s, tl, tr, pa, pb);
		float aw_lift = 1.0f - expf(-dt / OG_PAD_COR_WIDEN), ac_omax = 1.0f - expf(-dt / OG_PAD_OMAX_CLOSE);
		if (first_touch) {
			s->pad_lift = s->pad_lift_t = (float)lt;
			s->pad_lift_v = 0;
		} else {
			/* the target's own speed feeds forward (the rest camera sinking under a level shelf raises the lift
			 * steadily), then the approach; both inside +-vmax */
			float r1 = s->rate / (float)OG_BASE, vmax = OG_PAD_LIFT_V * sqrtf(r1 > 1.0f ? r1 : 1.0f);
			float ff = dt > 0.0f ? ((float)lt - s->pad_lift_t) / dt : 0.0f;
			ff = ff < -vmax ? -vmax : (ff > vmax ? vmax : ff);
			s->pad_lift_t = (float)lt;
			float vt = ff + ((float)lt - s->pad_lift) / OG_PAD_LIFT_TAU;
			vt = vt < -vmax ? -vmax : (vt > vmax ? vmax : vt);
			s->pad_lift_v += (vt - s->pad_lift_v) * (1.0f - expf(-dt / OG_PAD_LIFT_VTAU));
			s->pad_lift += s->pad_lift_v * dt;
		}
		/* the sideways bound over the ground (og_camera): how far out on each side the ground stays under the
		 * camera at its height now. It opens with two poles of OG_PAD_COR_WIDEN, so a glide held back by a cliff
		 * goes on smoothly once the lift is over the top, and closes with two poles of OG_PAD_OMAX_CLOSE, so a
		 * lift a little short of a gentle slope moves the camera in by a glide, not a jump (og_camera lifts it
		 * over the ground meanwhile) */
		double hfl = -1e9;
		s->pad_omax_l = s->pad_omax_r = OG_PAD_STEER_X;
		(void)camera_at(s, pa, pb, &hfl);
		for (int side = 0; side < 2; side++) {
			float ot = hfl > -1e8 ? (float)floor_reach(s, s->camZ, side ? 1 : -1, hfl, OG_PAD_STEER_X, pa, pb)
					      : OG_PAD_STEER_X;
			float *o1 = side ? &s->pad_omax_r1 : &s->pad_omax_l1, *o2 = side ? &s->pad_omax_r2 : &s->pad_omax_l2;
			if (first_touch) {
				*o1 = *o2 = ot;
			} else {
				*o1 += (ot - *o1) * (ot < *o1 ? ac_omax : aw_lift);
				*o2 += (*o1 - *o2) * (*o1 < *o2 ? ac_omax : aw_lift);
			}
		}
		s->pad_omax_l = s->pad_omax_l2;
		s->pad_omax_r = s->pad_omax_r2;
	} else {
		s->pad_cor_on = 0;
	}
}

static double xf_key(int i) { return fmod((i + 1) * 0.6180339887498949, 1.0); }

int og_particles_crossfade(const float opt[OG_NPART][4], const float opf[OG_NPART][4], int no,
			   const float npt[OG_NPART][4], const float npf[OG_NPART][4], int nn, float w,
			   float pt[OG_NPART][4], float pf[OG_NPART][4])
{
	return og_particles_crossfade_ids(opt, opf, NULL, no, npt, npf, NULL, nn, w, pt, pf);
}

int og_particles_crossfade_ids(const float opt[OG_NPART][4], const float opf[OG_NPART][4], const int oid[OG_NPART],
			       int no, const float npt[OG_NPART][4], const float npf[OG_NPART][4],
			       const int nid[OG_NPART], int nn, float w, float pt[OG_NPART][4], float pf[OG_NPART][4])
{
	if (!(w >= 0.0f))
		w = 0.0f;
	if (w > 1.0f)
		w = 1.0f;
	no = clampi(no, 0, OG_NPART);
	nn = clampi(nn, 0, OG_NPART);
	int shared_o[OG_NPART] = {0}, shared_n[OG_NPART] = {0};
	for (int j = 0; j < nn; j++)
		for (int i = 0; i < no; i++)
			if (!shared_o[i] && !memcmp(npt[j], opt[i], sizeof(float) * 4) &&
			    !memcmp(npf[j], opf[i], sizeof(float) * 4)) {
				shared_o[i] = 1;
				shared_n[j] = 1;
				break;
			}
	int n = 0;
	for (int i = 0; i < no && n < OG_NPART; i++)
		if (shared_o[i] || xf_key(oid ? oid[i] : i) >= w) {
			memcpy(pt[n], opt[i], sizeof(float) * 4);
			memcpy(pf[n], opf[i], sizeof(float) * 4);
			n++;
		}
	for (int j = 0; j < nn && n < OG_NPART; j++)
		if (!shared_n[j] && xf_key(nid ? nid[j] : j) < w) {
			memcpy(pt[n], npt[j], sizeof(float) * 4);
			memcpy(pf[n], npf[j], sizeof(float) * 4);
			n++;
		}
	return n;
}

int og_place_random(unsigned *rng, int a, int b)
{
	unsigned x = *rng ? *rng : 0x9e3779b9u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*rng = x;
	int ex[2] = {a >= 0 && a < OG_NPLACES ? a : -1, b >= 0 && b < OG_NPLACES && b != a ? b : -1};
	int n = OG_NPLACES - (ex[0] >= 0) - (ex[1] >= 0);
	int r = (int)(x % (unsigned)n);
	for (int i = 0; i < OG_NPLACES; i++)
		if (i != ex[0] && i != ex[1] && r-- == 0)
			return i;
	return 0; /* not reached */
}

int og_world_target(const og_wstate *s)
{
	if (s->pending >= 0)
		return s->pending;
	if (band_exists(s))
		return s->placeB;
	return s->place;
}
