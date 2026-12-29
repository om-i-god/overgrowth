/* og_shapes — a test-only mirror of the solid shapes data/effects/pixel.effect draws near the path: trees()
 * (oak, birch, pine, cypress, live oak, cedar with treeHead's crowns and bare branches), redwoods() and
 * sunflowers(). Geometry only: each function answers "is (wx, wy) on this slice inside a shape", the shader's
 * shading, fern skirts and colour picks are left out, every inside / outside test is the shader's, line for line,
 * in the same float arithmetic. KEEP IN SYNC with the shader: test_world's pad_corridor flies the controller's
 * extremes through these shapes, so a shader change to them must be mirrored here (and in og_world.c's corridor
 * tables, see og_pad_corridor_* there).
 *
 * The slice set is the shader's: objects (trees, redwoods) stand on slices zi with zi % 4 == 0 (march()'s lv == 2,
 * zw = zi x S0), sunflowers on even slices. No band (Wb = 0, SEED.x) and no season glide (SEG = 1).
 * `dense` = 1 skips the density draws (every cell grows its tree): a stricter field than any real one. */
#pragma once
#include <math.h>
#include <stdint.h>

#define SHP_S0 0.3f

typedef struct {
	float P[11][4]; /* Pm0..Pm10 (the place's params, season applied) */
	float seedx;    /* SEED.x */
	float sea[4];   /* SEA */
	float T, sway;  /* T, SWAY */
	float px;       /* the pixel footprint at the camera (tiny: the shapes at their sharpest) */
	int dense;
} shp_ctx;

static inline uint32_t shp_hu(uint32_t x)
{
	x ^= x >> 16;
	x *= 0x7feb352du;
	x ^= x >> 15;
	x *= 0x846ca68bu;
	x ^= x >> 16;
	return x;
}
static inline uint32_t shp_hs2(int a, int b)
{
	return shp_hu((uint32_t)a * 0x8da6b343u ^ shp_hu((uint32_t)b * 0xd8163841u + 0x9e3779b9u));
}
static inline float shp_u01(uint32_t h) { return (float)(h >> 8) * (1.0f / 16777216.0f); }
static inline float shp_rk(uint32_t s, int k) { return shp_u01(shp_hu(s + (uint32_t)k * 0x9e3779b9u)); }
static inline float shp_hh(int a, int b) { return shp_u01(shp_hs2(a, b)); }
static inline float shp_mix(float a, float b, float t) { return a + (b - a) * t; }
static inline float shp_n1(float x)
{
	float i = floorf(x), f = x - i;
	f = f * f * (3.0f - 2.0f * f);
	int c = (int)i;
	return shp_mix(shp_hh(c, 7), shp_hh(c + 1, 7), f);
}
static inline float shp_n2(float px, float py)
{
	float ix = floorf(px), iy = floorf(py), fx = px - ix, fy = py - iy;
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	int cx = (int)ix, cy = (int)iy;
	return shp_mix(shp_mix(shp_hh(cx, cy), shp_hh(cx + 1, cy), fx), shp_mix(shp_hh(cx, cy + 1), shp_hh(cx + 1, cy + 1), fx),
		       fy);
}
static inline float shp_ss(float a, float b, float x)
{
	float t = (x - a) / (b - a);
	t = t < 0 ? 0 : (t > 1 ? 1 : t);
	return t * t * (3.0f - 2.0f * t);
}
static inline float shp_clamp(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
static inline float shp_frac(float x) { return x - floorf(x); }
static inline float shp_md(float x, float y) { return x - y * floorf(x / y); }
static inline float shp_sign(float x) { return x > 0 ? 1.0f : (x < 0 ? -1.0f : 0.0f); }
static inline float shp_len(float x, float y) { return sqrtf(x * x + y * y); }
static inline float shp_seg(float px, float py, float ax, float ay, float bx, float by, float *h)
{
	float pax = px - ax, pay = py - ay, bax = bx - ax, bay = by - ay;
	*h = shp_clamp((pax * bax + pay * bay) / (bax * bax + bay * bay), 0.0f, 1.0f);
	return shp_len(pax - bax * *h, pay - bay * *h);
}

static inline float shp_pathx(float z) { return 2.2f * sinf(z * .021f) + 1.1f * sinf(z * .047f + 1.3f) + .5f * sinf(z * .093f + 2.1f); }
static inline float shp_gz(float z) { return 1.3f * sinf(z * .017f + .5f) + .6f * sinf(z * .041f + 2.0f) + .25f * sinf(z * .11f + 1.0f); }
static inline float shp_creek(const shp_ctx *G, float z)
{
	float k = floorf(z / 90.0f);
	int ki = (int)k;
	float zc = (k + .3f + .4f * shp_hh(ki, 77)) * 90.0f;
	return (G->P[4][2] >= shp_hh(ki, 78) ? 1.0f : 0.0f) * (1.0f - shp_ss(.8f, 1.7f, fabsf(z - zc)));
}
static inline float shp_ledge(float z)
{
	float u = z / 7.0f, k = floorf(u), f = u - k, c = shp_md(k, 6.0f);
	return c < 4.5f ? (c + shp_ss(.9f, .97f, f)) * .26f : 1.3f * (1.0f - shp_ss(0.0f, 1.0f, f));
}
static inline float shp_fallsz(float z, float *side)
{
	float k = floorf(z / 110.0f);
	*side = shp_hh((int)k, 55) < .5f ? -1.0f : 1.0f;
	return (k + .5f) * 110.0f;
}
/* terr() */
static inline float shp_terr(const shp_ctx *G, float x, float z, float *wat)
{
	const float(*P)[4] = G->P;
	float pc = shp_pathx(z), dx = fabsf(x - pc), b = shp_gz(z) * P[3][3] + (P[9][2] > 0 ? shp_ledge(z) * P[9][2] : 0);
	float rw = P[3][1], bh = P[3][2];
	float sm = shp_ss(rw, rw + 1.3f, dx);
	float g = b + bh * sm + .16f * bh * fmaxf(0.0f, dx - rw - 1.6f) + .22f * (shp_n2(x * .42f, z * .42f) - .5f) * sm;
	float cr = shp_creek(G, z);
	g -= .45f * cr;
	if (rw > .01f)
		g -= .3f * (1.0f - sm);
	float sea = P[9][0];
	if (sea > 0) {
		float sx = 2.6f + 1.2f * shp_n1(z * .031f);
		float ds = x - pc;
		g += sea * (1.3f * shp_ss(1.0f, 4.5f, -ds) * (.4f + .6f * shp_n2(x * .35f, z * .22f)) - 1.5f * shp_ss(sx - 1.0f, sx + 2.5f, ds));
	}
	if (P[9][1] > 0) {
		float fs = 0, zf = shp_fallsz(z, &fs), zm = 1.0f - shp_ss(5.0f, 13.0f, fabsf(z - zf));
		g += P[9][1] * zm * 3.4f * shp_ss(rw + .5f, rw + 1.2f, dx) * ((x - pc) * fs >= 0 ? 1.0f : 0.0f);
	}
	float wl = (rw > .01f || cr > .01f || sea > 0) ? b - .08f : -1e4f;
	*wat = g < wl ? 1.0f : 0.0f;
	return fmaxf(g, wl);
}
static inline float shp_cmx(const shp_ctx *G, float z)
{
	z += G->seedx * .37f;
	float a = shp_n1(z * .022f + 3.1f);
	return shp_mix(.08f, 1.45f, shp_ss(.22f, .78f, a));
}

/* crown(): inside */
static inline int shp_crown(const shp_ctx *G, float px_, float py_, float Rr, float sc, uint32_t s, int n, float sq)
{
	float px = G->px;
	float p0 = px_, p1 = py_ * sq;
	if (fabsf(p0) > Rr * 1.7f || fabsf(p1) > Rr * 1.5f)
		return 0;
	float ls = .15f * sc;
	float lod = shp_clamp(ls / px * .5f - 1.0f, 0.0f, 1.0f);
	float lcx = p0 / ls, lcy = p1 / ls, lix = floorf(lcx), liy = floorf(lcy), lfx = lcx - lix - .5f, lfy = lcy - liy - .5f;
	uint32_t lsd = shp_hs2((int)lix + (int)(s & 1023u), (int)liy + (int)((s >> 10) & 1023u));
	float lox = (shp_rk(lsd, 0) - .5f) * .45f, loy = (shp_rk(lsd, 1) - .5f) * .45f;
	float la = shp_rk(lsd, 2) * 3.1416f, ca = cosf(la), sa = sinf(la);
	float qx = lfx - lox, qy = lfy - loy;
	float rx = ca * qx - sa * qy, ry = sa * qx + ca * qy;
	int inLeaf = shp_len(rx, ry * 2.1f) < .46f;
	float edgeN = (shp_n2(p0 * 3.2f / sc + (float)(s & 63u), p1 * 3.2f / sc + (float)(s & 63u)) - .5f) * .32f;
	for (int i = 0; i < 8 && i < n; i++) {
		float a = shp_rk(s, 10 + i) * 6.2832f, rr = sqrtf(shp_rk(s, 20 + i)) * Rr * .62f;
		float cx = cosf(a) * rr * 1.2f, cy = sinf(a) * rr * .8f;
		float cr = Rr * (.4f + .22f * shp_rk(s, 30 + i));
		float d = shp_len(p0 - cx, p1 - cy) / cr;
		float edge = 1.0f + shp_mix(edgeN, inLeaf ? .2f : -.12f, lod);
		if (d < edge)
			return 1;
	}
	return 0;
}
/* bare(): inside */
static inline int shp_bare(const shp_ctx *G, float p0, float p1, float th, float sc, uint32_t s, float spread)
{
	float px = G->px;
	float ox = 0, oy = th * .8f;
	if (fabsf(p0) > 2.1f * sc * spread || p1 < th * .5f || p1 > th + 2.4f * sc)
		return 0;
	for (int i = 0; i < 5; i++) {
		float a = (-1.05f + 2.1f * ((float)i + .5f) / 5.0f + (shp_rk(s, 40 + i) - .5f) * .35f) * spread;
		float L = (1.2f + .6f * shp_rk(s, 45 + i)) * sc;
		float ex = ox + sinf(a) * 1.15f * L, ey = oy + cosf(a) * L;
		float h = 0, d = shp_seg(p0, p1, ox, oy, ex, ey, &h), w = fmaxf(shp_mix(.075f, .03f, h) * sc, .5f * px);
		float mx = shp_mix(ox, ex, .55f), my = shp_mix(oy, ey, .55f), a2 = a + (shp_rk(s, 50 + i) > .5f ? .6f : -.6f);
		float e2x = mx + sinf(a2) * L * .5f, e2y = my + cosf(a2) * L * .5f;
		float h2 = 0, d2 = shp_seg(p0, p1, mx, my, e2x, e2y, &h2), w2 = fmaxf(.025f * sc, .45f * px);
		float e3x = ex + sinf(a - .5f) * L * .32f, e3y = ey + cosf(a - .5f) * L * .32f;
		float h3 = 0, d3 = shp_seg(p0, p1, ex, ey, e3x, e3y, &h3);
		if (d < w || d2 < w2 || d3 < w2)
			return 1;
	}
	return 0;
}

static inline int shp_oak(const shp_ctx *G, float lx, float ly, float sc, uint32_t s)
{
	float px = G->px;
	float th = (2.1f + .8f * shp_rk(s, 4)) * sc;
	float lean = (shp_rk(s, 5) - .5f) * .2f;
	float x = lx - lean * ly;
	float cR = (1.0f + .3f * shp_rk(s, 7)) * sc;
	float ccx = lean * th * 1.1f + (shp_rk(s, 8) - .5f) * .3f * sc, ccy = th + cR * .55f;
	if (G->sea[2] < .5f) {
		if (shp_crown(G, lx - ccx, ly - ccy, cR, sc, s, 7, 1.0f))
			return 1;
	} else if (shp_bare(G, x, ly, th, sc, s, 1.0f))
		return 1;
	float tw = (.16f + .09f * shp_rk(s, 6)) * sc;
	float w = fmaxf(tw * (1.0f + .8f * expf(-ly * 3.0f / sc)), .6f * px);
	if (G->P[8][3] > .2f)
		for (int k = 0; k < 3; k++) {
			float by = (.3f + 1.1f * shp_rk(s, 200 + k)) * sc, sd = shp_rk(s, 203 + k) < .5f ? -1.0f : 1.0f;
			float bw = (.1f + .1f * shp_rk(s, 206 + k)) * sc;
			float wb = tw * (1.0f + .8f * expf(-by * 3.0f / sc));
			float qx = (x - sd * wb * .8f) * sd, qy = ly - by;
			if (qx > 0 && qy < .02f * sc && shp_len(qx / bw, qy / (.055f * sc)) < 1.0f)
				return 1;
		}
	if (fabsf(x) < w && ly < th + cR * .4f && ly > -.05f)
		return 1;
	float h = 0, bs = shp_rk(s, 11) > .5f ? 1.0f : -1.0f;
	float d = shp_seg(x, ly, 0, th * .78f, bs * .95f * sc, th + .35f * sc, &h);
	return d < fmaxf(.07f * sc * (1.0f - h * .6f), .55f * px);
}
static inline int shp_birch(const shp_ctx *G, float lx, float ly, float sc, uint32_t s)
{
	float px = G->px;
	int ns = 1 + (int)(shp_rk(s, 4) * 2.99f);
	float th0 = (3.8f + 1.4f * shp_rk(s, 5)) * sc;
	for (int k = 0; k < 3 && k < ns; k++) {
		float ox = (shp_rk(s, 40 + k) - .5f) * .75f * sc;
		float lean = (shp_rk(s, 43 + k) - .5f) * .16f + ox * .08f / sc;
		float x = lx - ox - lean * ly;
		float th = th0 * (.85f + .2f * shp_rk(s, 46 + k));
		float w = fmaxf((.07f + .035f * shp_rk(s, 49 + k)) * sc * (1.0f - ly / th * .4f), .6f * px);
		if (fabsf(x) < w && ly < th && ly > -.05f)
			return 1;
	}
	return 0;
}
static inline int shp_pine(const shp_ctx *G, float lx, float ly, float sc, uint32_t s)
{
	float px = G->px;
	float H = (4.0f + 1.8f * shp_rk(s, 4)) * sc, y0 = .5f * sc, W = (.95f + .3f * shp_rk(s, 5)) * sc;
	if (ly > H + .1f || fabsf(lx) > W * 1.15f)
		return 0;
	float u = shp_clamp((ly - y0) / (H - y0), 0.0f, 1.0f);
	float nt = 5.0f + floorf(shp_rk(s, 6) * 3.0f);
	float tf = shp_frac(u * nt);
	float wd = W * powf(1.0f - u, 1.05f) * (1.0f - .42f * tf) + .03f * sc;
	float lodj = shp_clamp(.06f * sc / px - .7f, 0.0f, 1.0f);
	float jr = floorf(ly / (.06f * sc));
	wd += (shp_hh((int)jr, (int)(s & 4095u)) - .5f) * .14f * sc * lodj * (1.0f - u * .5f);
	if (ly > y0 - .05f && fabsf(lx) < wd)
		return 1;
	float tw = fmaxf(.09f * sc, .6f * px);
	return ly < y0 + .1f && fabsf(lx) < tw;
}
static inline int shp_cypress(const shp_ctx *G, float lx, float ly, float sc, uint32_t s)
{
	float px = G->px;
	float H = (4.2f + 1.2f * shp_rk(s, 4)) * sc;
	float cR = (1.25f + .3f * shp_rk(s, 7)) * sc;
	float ccx = (shp_rk(s, 6) - .5f) * .5f * sc, ccy = H + .25f * sc;
	float mcw = .055f * sc, mx = lx - ccx, span = cR * 1.25f;
	float bs = shp_rk(s, 11) > .5f ? 1.0f : -1.0f, by = H * .62f, bx1 = bs * (.9f + .3f * shp_rk(s, 12)) * sc;
	if (fabsf(mx) < span || (lx * bs > 0 && fabsf(lx) < fabsf(bx1))) {
		float ya = ccy - cR / 1.9f * .55f * sqrtf(fmaxf(0.0f, 1.0f - mx * mx / (span * span))) - .1f * sc;
		float sway = sinf(G->T * .7f + lx * 3.0f + (float)(s & 15u)) * .03f * G->sway;
		float colx = (lx + sway * fmaxf(ya - ly, 0.0f)) / mcw, ci = floorf(colx), cf = colx - ci;
		uint32_t ms = shp_hs2((int)ci, (int)(s & 4095u));
		float L = (.25f + 1.5f * shp_rk(ms, 0) * shp_rk(ms, 0)) * sc;
		float lodm = shp_clamp(mcw / px - .8f, 0.0f, 1.0f);
		int hitM = 0;
		/* lodm <= .5 (far) dithers by the screen's Bayer cell; near (this mirror) lodm is 1 */
		if (fabsf(mx) < span && ly < ya && ly > ya - L)
			hitM = lodm > .5f ? (cf > .2f && cf < .75f && shp_rk(ms, 1) < .82f) : 1;
		if (!hitM && lx * bs > 0 && fabsf(lx) < fabsf(bx1) && ly < by && ly > by - L * .7f)
			hitM = lodm > .5f ? (cf > .2f && cf < .75f && shp_rk(ms, 2) < .7f) : 1;
		if (hitM)
			return 1;
		float h = 0, dB = shp_seg(lx, ly, 0, by - .2f * sc, bx1, by + .15f * sc, &h);
		if (dB < fmaxf(.05f * sc * (1.0f - h * .6f), .5f * px))
			return 1;
	}
	float w0 = (.15f + .05f * shp_rk(s, 5)) * sc;
	float w = fmaxf(w0 * (1.0f + 2.3f * expf(-fmaxf(ly, 0.0f) * 2.2f / sc)), .6f * px);
	if (fabsf(lx) < w && ly < H + .2f * sc && ly > -.05f)
		return 1;
	for (int k = 0; k < 3; k++) {
		float kx = (shp_rk(s, 80 + k) - .5f) * 2.4f * sc, kh = (.12f + .15f * shp_rk(s, 83 + k)) * sc;
		if (ly < kh && ly > -.05f && fabsf(lx - kx) < fmaxf(.06f * sc * (1.0f - ly / kh), .5f * px))
			return 1;
	}
	return 0;
}
static inline int shp_liveoak(const shp_ctx *G, float lx, float ly, float sc, uint32_t s)
{
	float px = G->px;
	sc = fminf(sc, 1.0f);
	float th = (.85f + .5f * shp_rk(s, 4)) * sc;
	float tw = (.2f + .08f * shp_rk(s, 6)) * sc;
	float x = lx - .12f * sc * sinf(ly * 2.6f / sc + shp_rk(s, 5) * 6.0f);
	for (int i = 0; i < 3; i++) {
		float a = ((float)i - 1.0f) * 1.05f + (shp_rk(s, 60 + i) - .5f) * .4f;
		float ex = sinf(a) * 1.15f * sc, ey = th + (.3f + .25f * cosf(a)) * sc, h = 0;
		float d = shp_seg(x, ly, 0, th * .7f, ex, ey, &h);
		if (d < fmaxf(shp_mix(.13f, .05f, h) * sc, .55f * px))
			return 1;
	}
	float w = fmaxf(tw * (1.0f + .6f * expf(-ly * 3.0f / sc)), .6f * px);
	return fabsf(x) < w && ly < th && ly > -.05f;
}
static inline int shp_cedar(const shp_ctx *G, float lx, float ly, float sc, uint32_t s)
{
	(void)s;
	float w = fmaxf(.06f * sc, .5f * G->px);
	return fabsf(lx) < w && ly < .3f * sc && ly > -.05f;
}
/* treeHead() + its crown() / bare() call */
static inline int shp_head(const shp_ctx *G, int sp, float lx, float ly, float sc, uint32_t s)
{
	if (sp == 1) {
		float th0 = (3.8f + 1.4f * shp_rk(s, 5)) * sc;
		float ccx = (shp_rk(s, 6) - .5f) * .4f * sc, ccy = th0 * .84f;
		if (G->sea[2] < .5f)
			return shp_crown(G, lx - ccx, ly - ccy, .82f * sc, sc * .65f, s, 6, 1.1f);
		return shp_bare(G, lx - ccx * .5f, ly, th0 * .72f, sc * .6f, s, .7f);
	}
	if (sp == 3) {
		float H = (4.2f + 1.2f * shp_rk(s, 4)) * sc;
		float cR = (1.25f + .3f * shp_rk(s, 7)) * sc;
		float ccx = (shp_rk(s, 6) - .5f) * .5f * sc, ccy = H + .25f * sc;
		if (G->sea[2] < .5f)
			return shp_crown(G, lx - ccx, ly - ccy, cR, sc, s, 6, 1.9f);
		return shp_bare(G, lx, ly, H + .1f, sc * .8f, s, 1.3f);
	}
	if (sp == 4) {
		float sc1 = fminf(sc, 1.0f);
		float th = (.85f + .5f * shp_rk(s, 4)) * sc1;
		float cR = (1.15f + .2f * shp_rk(s, 7)) * sc1;
		float ccx = (shp_rk(s, 8) - .5f) * .4f * sc1, ccy = th + cR * .42f;
		return shp_crown(G, lx - ccx, ly - ccy, cR, sc1, s, 8, 1.6f);
	}
	if (sp == 5) {
		float h = (1.2f + 1.1f * shp_rk(s, 4)) * sc;
		return shp_crown(G, lx, ly - h * .5f, h * .5f, sc * .5f, s, 6, .62f);
	}
	return 0;
}

/* trees(): a solid tree at (wx, wy) on slice zi (zw = zi x S0, zi % 4 == 0); *sp_out = its species */
static inline int shp_trees(const shp_ctx *G, float wx, float wy, int zi, int *sp_out)
{
	const float(*P)[4] = G->P;
	float zw = (float)zi * SHP_S0, cmx = shp_cmx(G, zw);
	float tw0 = P[0][0], tw1 = P[0][1], tw2 = P[0][2], tw3 = P[0][3], t7x = P[7][0], t7y = P[7][1];
	float tot = tw0 + tw1 + tw2 + tw3 + t7x + t7y;
	if (tot < .001f)
		return 0;
	const float TC = 2.0f;
	float pc = shp_pathx(zw);
	float ph = fmaxf(fmaxf(P[4][0], P[3][1] + .35f), 1.0f) + .7f * shp_n1(zw * .09f + 3.0f);
	int c0 = (int)floorf(wx / TC);
	for (int j = -1; j <= 1; j++) {
		int ci = c0 + j;
		uint32_t s = shp_hs2(ci, zi * 7 + 13);
		s = shp_hu(s ^ (uint32_t)G->seedx);
		float cx = ((float)ci + .15f + .7f * shp_rk(s, 0)) * TC;
		float lx = wx - cx;
		if (fabsf(lx) > 2.25f)
			continue;
		if (fabsf(cx - pc) < ph)
			continue;
		if (!G->dense && shp_rk(s, 1) > fminf(tot * cmx, .97f))
			continue;
		float r = shp_rk(s, 2) * tot, a2 = tw0 + tw1 + tw2, a3 = a2 + tw3;
		int sp = r < tw0 ? 0 : r < tw0 + tw1 ? 1 : r < a2 ? 2 : r < a3 ? 3 : r < a3 + t7x ? 4 : 5;
		float wa = 0, gy = shp_terr(G, cx, zw, &wa);
		if (wa > .5f && sp != 3)
			continue;
		float ly = wy - gy;
		if (ly < -.1f || ly > 8.0f)
			continue;
		float sc = .75f + .55f * shp_rk(s, 3);
		int hit = shp_head(G, sp, lx, ly, sc, s);
		if (!hit)
			hit = sp == 0 ? shp_oak(G, lx, ly, sc, s)
			      : sp == 1 ? shp_birch(G, lx, ly, sc, s)
			      : sp == 2 ? shp_pine(G, lx, ly, sc, s)
			      : sp == 3 ? shp_cypress(G, lx, ly, sc, s)
			      : sp == 4 ? shp_liveoak(G, lx, ly, sc, s)
					: shp_cedar(G, lx, ly, sc, s);
		if (hit) {
			if (sp_out)
				*sp_out = sp;
			return 1;
		}
	}
	return 0;
}

/* redwoods() (trunk and its branch crowns) */
static inline int shp_redwoods(const shp_ctx *G, float wx, float wy, int zi)
{
	float px = G->px;
	float dn = G->P[7][2];
	if (dn < .01f)
		return 0;
	float zw = (float)zi * SHP_S0, cmx = shp_cmx(G, zw);
	const float TC = 5.5f;
	float pc = shp_pathx(zw);
	int c0 = (int)floorf(wx / TC);
	for (int j = -1; j <= 1; j++) {
		int ci = c0 + j;
		uint32_t s = shp_hs2(ci, zi * 13 + 29);
		s = shp_hu(s ^ (uint32_t)G->seedx);
		if (!G->dense && shp_rk(s, 1) > dn * fminf(cmx + .35f, 1.0f))
			continue;
		float W = .7f + 1.1f * shp_rk(s, 3);
		float cx = ((float)ci + .5f + (shp_rk(s, 0) - .5f) * .5f) * TC;
		if (fabsf(cx - pc) < W * 1.5f + 1.0f)
			continue;
		float lx = wx - cx;
		if (fabsf(lx) >= fmaxf(W * 1.61f, .6f * px) + 1.5f)
			continue;
		float wa = 0, gy = shp_terr(G, cx, zw, &wa), ly = wy - gy;
		if (ly < -.1f)
			continue;
		float w = fmaxf(W * (1.0f + .55f * expf(-ly * .9f)) * (1.0f - fminf(ly, 40.0f) * .006f), .6f * px);
		if (fabsf(lx) < w)
			return 1;
		if (ly > 6.0f && fabsf(lx) < w + 1.5f) {
			float yy = floorf(ly / 1.7f);
			uint32_t bs = shp_hs2((int)yy, (int)(s & 4095u));
			float sd = shp_rk(bs, 0) > .5f ? 1.0f : -1.0f;
			float fx = lx - sd * (w + .55f), fy = ly - (yy + .5f) * 1.7f;
			if (shp_rk(bs, 1) < .6f && shp_crown(G, fx, fy, .55f, .8f, bs, 4, 1.8f))
				return 1;
		}
	}
	return 0;
}

/* sunflowers() on an even slice zi (lv 1 or 2) near the camera */
static inline int shp_sunflowers(const shp_ctx *G, float wx, float wy, int zi)
{
	float px = G->px;
	float dn = G->P[7][3];
	if (dn < .01f)
		return 0;
	float zw = (float)zi * SHP_S0;
	float pc = shp_pathx(zw), xr = wx - pc;
	float pw = .5f + 1.4f * shp_ss(.3f, .7f, shp_n1(zw * .04f + 2.0f));
	const float RS = .62f;
	int c0 = (int)floorf(xr / RS);
	for (int j = -1; j <= 1; j++) {
		int c = c0 + j;
		float rx = ((float)c + .5f) * RS;
		if (fabsf(rx) < pw)
			continue;
		uint32_t s = shp_hs2(c, zi * 17 + 3);
		if (!G->dense && shp_rk(s, 0) > dn * .92f)
			continue;
		float fx = rx + (shp_rk(s, 1) - .5f) * .18f, lx = xr - fx;
		if (fabsf(lx) > .45f)
			continue;
		float wq = 0, y = wy - shp_terr(G, pc + fx, zw, &wq);
		float H = 1.45f + 1.1f * shp_rk(s, 2);
		if (y < -.05f || y > H + .4f)
			continue;
		float sway = sinf(G->T * .9f + zw * .3f + fx) * .04f * G->sway;
		float sx = lx - sway * (y / H) * (y / H);
		float hpx = lx - sway - (shp_rk(s, 3) - .5f) * .06f, hpy = y - H;
		float r = .16f + .09f * shp_rk(s, 4);
		float ex = hpx * (1.0f / (.72f + .28f * shp_rk(s, 5))), ey = hpy;
		float l = shp_len(ex, ey), a = atan2f(ey, ex);
		int wint = G->sea[0] > 2.5f;
		if (l < r * .55f)
			return 1;
		float pet = r * (.86f + .14f * cosf(a * 17.0f + shp_rk(s, 6) * 6.0f));
		if (!wint && l < pet)
			return 1;
		if (y < H && fabsf(sx) < fmaxf(.026f, .5f * px))
			return 1;
		for (int k = 0; k < 3; k++) {
			float yk = H * (.3f + .2f * (float)k), sd = (k % 2 == 0) ? 1.0f : -1.0f;
			float qx = sx * sd - .13f, qy = y - yk + .04f;
			float q2x = qx * .9f + qy * .4f, q2y = qy * .9f - qx * .4f;
			float lw = .15f - .02f * (float)k;
			if (shp_len(q2x, q2y * 1.4f) < lw)
				return 1;
		}
	}
	return 0;
}

/* any solid shape at (wx, wy) on slice zi (objects on zi % 4 == 0, sunflowers on even zi) */
static inline int shp_solid(const shp_ctx *G, float wx, float wy, int zi, int *what)
{
	int sp = -1;
	if (zi % 4 == 0 && shp_trees(G, wx, wy, zi, &sp)) {
		if (what)
			*what = sp;
		return 1;
	}
	if (zi % 4 == 0 && shp_redwoods(G, wx, wy, zi)) {
		if (what)
			*what = 6;
		return 1;
	}
	if (zi % 2 == 0 && shp_sunflowers(G, wx, wy, zi)) {
		if (what)
			*what = 7;
		return 1;
	}
	return 0;
}
