/* og_world tests: the C port against values dumped from the mockup (tools/dump_reference.mjs ->
 * tests/fixtures/reference.json) — path, centerY, camera, palette, timeBlend, particles and draw()'s
 * uniforms — plus ids, the deferred band state machine, Journey (C RNG) and the Drift palette continuity. */
#include "check.h"
#include "core/og_world.h"
#include "og_shapes.h"
#include <math.h>
#include <string.h>

/* ---- a tiny JSON reader (enough for the fixture) ------------------------------------------------- */
enum { J_NULL, J_NUM, J_STR, J_ARR, J_OBJ, J_BOOL };
typedef struct jv {
	int type;
	double num;
	char *str;
	int n;
	struct jv *items;
	char **keys;
} jv;

static const char *jp;
static void j_ws(void)
{
	while (*jp == ' ' || *jp == '\n' || *jp == '\r' || *jp == '\t')
		jp++;
}
static char *j_str(void)
{
	const char *s = ++jp;
	while (*jp && *jp != '"') {
		if (*jp == '\\')
			jp++;
		jp++;
	}
	size_t n = (size_t)(jp - s);
	char *o = malloc(n + 1);
	memcpy(o, s, n);
	o[n] = 0;
	jp++;
	return o;
}
static void j_val(jv *v)
{
	j_ws();
	memset(v, 0, sizeof(*v));
	if (*jp == '{' || *jp == '[') {
		int obj = *jp == '{';
		char close = obj ? '}' : ']';
		v->type = obj ? J_OBJ : J_ARR;
		int cap = 8;
		v->items = malloc(sizeof(jv) * cap);
		if (obj)
			v->keys = malloc(sizeof(char *) * cap);
		jp++;
		j_ws();
		while (*jp != close) {
			if (v->n == cap) {
				cap *= 2;
				v->items = realloc(v->items, sizeof(jv) * cap);
				if (obj)
					v->keys = realloc(v->keys, sizeof(char *) * cap);
			}
			if (obj) {
				j_ws();
				v->keys[v->n] = j_str();
				j_ws();
				jp++; /* : */
			}
			j_val(&v->items[v->n++]);
			j_ws();
			if (*jp == ',')
				jp++;
			j_ws();
		}
		jp++;
	} else if (*jp == '"') {
		v->type = J_STR;
		v->str = j_str();
	} else if (!strncmp(jp, "true", 4)) {
		v->type = J_BOOL, v->num = 1, jp += 4;
	} else if (!strncmp(jp, "false", 5)) {
		v->type = J_BOOL, jp += 5;
	} else if (!strncmp(jp, "null", 4)) {
		v->type = J_NULL, jp += 4;
	} else {
		char *e;
		v->type = J_NUM;
		v->num = strtod(jp, &e);
		jp = e;
	}
}
static const jv *jget(const jv *o, const char *k)
{
	static jv none;
	if (o && o->type == J_OBJ)
		for (int i = 0; i < o->n; i++)
			if (!strcmp(o->keys[i], k))
				return &o->items[i];
	return &none;
}
static const jv *jat(const jv *a, int i) { return &a->items[i]; }
static double jnum(const jv *v) { return v->num; }

static jv fix;
static int load_fixture(void)
{
	const char *path = OG_DATA_DIR "/../tests/fixtures/reference.json";
	FILE *f = fopen(path, "rb");
	if (!f) {
		printf("FAIL: cannot open %s\n", path);
		return 0;
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = malloc((size_t)n + 1);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n)
		n = 0;
	buf[n] = 0;
	fclose(f);
	jp = buf;
	j_val(&fix);
	return fix.type == J_OBJ;
}

static void state_from(const jv *st, og_wstate *s)
{
	og_world_init(s, 1);
	s->place = (int)jnum(jget(st, "place"));
	s->placeB = (int)jnum(jget(st, "placeB"));
	s->time = (float)jnum(jget(st, "time"));
	s->season = (int)jnum(jget(st, "season"));
	s->weather = (int)jnum(jget(st, "weather"));
	s->speed = (float)jnum(jget(st, "speed"));
	s->camZ = jnum(jget(st, "camZ"));
	s->T = jnum(jget(st, "T"));
	s->band0 = jnum(jat(jget(st, "band"), 0));
	s->band1 = jnum(jat(jget(st, "band"), 1));
	s->ref_water_step = 1; /* the fixture is the reference's snapped step; band_no_jolt checks the eased one */
}

#define TOL 1e-4
static int near(double a, double b, double tol) { return fabs(a - b) <= tol; }

/* ---- reference checks ---------------------------------------------------------------------------- */

static void path_matches(void)
{
	const jv *sts = jget(&fix, "states");
	int n = 0;
	for (int i = 0; i < sts->n; i++) {
		const jv *d = jat(sts, i), *z = jget(d, "z"), *px = jget(d, "pathX"), *gz = jget(d, "Gz");
		for (int k = 0; k < z->n; k++, n++) {
			double zz = jnum(jat(z, k));
			CHECK(near(og_path_x(zz), jnum(jat(px, k)), TOL), "pathX(%g) = %g, ref %g", zz, og_path_x(zz),
			      jnum(jat(px, k)));
			CHECK(near(og_gz(zz), jnum(jat(gz, k)), TOL), "Gz(%g) = %g, ref %g", zz, og_gz(zz), jnum(jat(gz, k)));
		}
	}
	const jv *p = jget(&fix, "path");
	for (int k = 0; k < p->n; k++, n++) {
		const jv *e = jat(p, k);
		double zz = jnum(jat(e, 0));
		CHECK(near(og_path_x(zz), jnum(jat(e, 1)), TOL), "pathX(%g) = %g, ref %g", zz, og_path_x(zz), jnum(jat(e, 1)));
		CHECK(near(og_gz(zz), jnum(jat(e, 2)), TOL), "Gz(%g)", zz);
	}
	printf("path_matches: %d z values\n", n);
}

static void center_y_matches(void)
{
	const jv *sts = jget(&fix, "states");
	for (int i = 0; i < sts->n; i++) {
		const jv *d = jat(sts, i);
		og_wstate s;
		state_from(jget(d, "state"), &s);
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
		og_world_params(&s, pa, pb);
		for (int r = 0; r < OG_NPARAM; r++)
			for (int c = 0; c < 4; c++) {
				CHECK(near(pa[r][c], jnum(jat(jat(jget(d, "pa"), r), c)), 1e-6), "state %d pa[%d][%d]", i, r, c);
				CHECK(near(pb[r][c], jnum(jat(jat(jget(d, "pb"), r), c)), 1e-6), "state %d pb[%d][%d]", i, r, c);
			}
		const jv *z = jget(d, "z"), *cy = jget(d, "centerY");
		for (int k = 0; k < z->n; k++) {
			double zz = jnum(jat(z, k));
			float v = og_center_y(&s, zz, pa, pb);
			CHECK(near(v, jnum(jat(cy, k)), TOL), "state %d centerY(%g) = %g, ref %g", i, zz, v, jnum(jat(cy, k)));
		}
	}
}

static void camera_matches(void)
{
	const jv *sts = jget(&fix, "states");
	for (int i = 0; i < sts->n; i++) {
		const jv *d = jat(sts, i), *rc = jget(d, "camera");
		og_wstate s;
		state_from(jget(d, "state"), &s);
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
		og_world_params(&s, pa, pb);
		og_cam c = og_camera(&s, pa, pb);
		CHECK(near(c.x, jnum(jget(rc, "x")), TOL), "state %d cam.x %g ref %g", i, c.x, jnum(jget(rc, "x")));
		CHECK(near(c.y, jnum(jget(rc, "y")), TOL), "state %d cam.y %g ref %g", i, c.y, jnum(jget(rc, "y")));
		CHECK(near(c.z, jnum(jget(rc, "z")), TOL), "state %d cam.z", i);
		CHECK(near(c.yaw, jnum(jget(rc, "yaw")), TOL), "state %d cam.yaw %g ref %g", i, c.yaw, jnum(jget(rc, "yaw")));
		CHECK(near(c.slope, jnum(jget(rc, "slope")), TOL), "state %d cam.slope %g ref %g", i, c.slope,
		      jnum(jget(rc, "slope")));
		CHECK(near(c.hz, jnum(jget(rc, "hz")), TOL), "state %d cam.hz %g ref %g", i, c.hz, jnum(jget(rc, "hz")));
	}
}

static void palette_matches(void)
{
	static float pal[OG_NRAMPS * OG_RAMP][3];
	const jv *sts = jget(&fix, "states");
	double worst = 0;
	for (int i = 0; i < sts->n; i++) {
		const jv *d = jat(sts, i), *rp = jget(d, "pal"), *fc = jget(d, "fogCol");
		og_wstate s;
		state_from(jget(d, "state"), &s);
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4], fog[3];
		og_world_params(&s, pa, pb);
		og_cam c = og_camera(&s, pa, pb);
		og_palette(&s, &c, pal, fog);
		CHECK(rp->n == OG_NRAMPS * OG_RAMP * 3, "state %d palette size %d", i, rp->n);
		for (int k = 0; k < rp->n && k < OG_NRAMPS * OG_RAMP * 3; k++) {
			double e = fabs(pal[k / 3][k % 3] - jnum(jat(rp, k)));
			if (e > worst)
				worst = e;
			CHECK(e <= 1.0 / 255, "state %d pal ramp %d colour %d ch %d = %g, ref %g", i, k / 18, (k / 3) % 6,
			      k % 3, pal[k / 3][k % 3], jnum(jat(rp, k)));
		}
		for (int k = 0; k < 3; k++)
			CHECK(near(fog[k], jnum(jat(fc, k)), 1.0 / 255), "state %d fogCol", i);
	}
	printf("palette_matches: worst %.2e\n", worst);
}

static void tb_check(const og_tblend *r, const jv *ref, double t)
{
	for (int i = 0; i < OG_RAMP; i++)
		for (int c = 0; c < 3; c++) {
			CHECK(near(r->sky[i][c], jnum(jat(jat(jget(ref, "sky"), i), c)), TOL), "tb(%g) sky", t);
			CHECK(near(r->cloud[i][c], jnum(jat(jat(jget(ref, "cloud"), i), c)), TOL), "tb(%g) cloud", t);
		}
	for (int c = 0; c < 3; c++) {
		CHECK(near(r->tint[c], jnum(jat(jget(ref, "tint"), c)), TOL), "tb(%g) tint", t);
		CHECK(near(r->lift[c], jnum(jat(jget(ref, "lift"), c)), TOL), "tb(%g) lift", t);
	}
	CHECK(near(r->sat, jnum(jget(ref, "sat")), TOL), "tb(%g) sat", t);
	CHECK(near(r->el, jnum(jget(ref, "el")), TOL), "tb(%g) el %g ref %g", t, r->el, jnum(jget(ref, "el")));
	CHECK(near(r->az, jnum(jget(ref, "az")), TOL), "tb(%g) az", t);
	CHECK(near(r->night, jnum(jget(ref, "night")), TOL), "tb(%g) night %g ref %g", t, r->night, jnum(jget(ref, "night")));
	CHECK(near(r->cov, jnum(jget(ref, "cov")), TOL), "tb(%g) cov", t);
	CHECK(near(r->ray, jnum(jget(ref, "ray")), TOL), "tb(%g) ray", t);
	CHECK(near(r->fog[0], jnum(jat(jget(ref, "fog"), 0)), TOL), "tb(%g) fog0", t);
	CHECK(near(r->fog[1], jnum(jat(jget(ref, "fog"), 1)), TOL), "tb(%g) fog1", t);
}

static void time_blend_matches(void)
{
	const jv *tb = jget(&fix, "timeBlend");
	og_tblend r;
	for (int i = 0; i < tb->n; i++) {
		double t = jnum(jget(jat(tb, i), "t"));
		og_time_blend((float)t, &r);
		tb_check(&r, jget(jat(tb, i), "r"), t);
	}
	const jv *sts = jget(&fix, "states");
	for (int i = 0; i < sts->n; i++) {
		double t = jnum(jget(jget(jat(sts, i), "state"), "time"));
		og_time_blend((float)t, &r);
		tb_check(&r, jget(jat(sts, i), "timeBlend"), t);
	}
}

static void particles_check(int i, og_wstate *s, const og_cam *c, const jv *rp)
{
	float pt[OG_NPART][4], pf[OG_NPART][4];
	int w = (int)jnum(jget(rp, "w")), h = (int)jnum(jget(rp, "h"));
	float F = h * 0.9f;
	float hzp = (float)jnum(jget(rp, "HZp"));
	int n = og_particles(s, c, w, h, F, hzp, pt, pf);
	const jv *l = jget(rp, "list");
	int m = l->n; /* how many to compare */
	if (s->weather == 4) {
		/* the Petals weather is the plugin's one deliberate change from the reference (more, nearer, larger
		 * petals; see og_particles): birds, butterflies and fireflies (pushed first) still match exactly;
		 * the petals that follow are type 3, within the 40 cap, and at least as many as the reference's */
		int pre = 0, ppre = 0;
		while (pre < l->n && jnum(jat(jat(l, pre), 3)) != 3)
			pre++;
		while (ppre < n && pt[ppre][3] != 3)
			ppre++;
		/* butterflies and fireflies stop short of the OG_PETAL_RESERVE petal slots */
		int want = pre < OG_NPART - OG_PETAL_RESERVE ? pre : OG_NPART - OG_PETAL_RESERVE;
		CHECK(ppre == want, "state %d %dx%d (petals): %d particles before the petals, want %d", i, w, h, ppre,
		      want);
		CHECK(n - ppre >= l->n - pre && n <= OG_NPART, "state %d %dx%d (petals): %d petals, ref %d", i, w, h,
		      n - ppre, l->n - pre);
		for (int k = ppre; k < n; k++)
			CHECK(pt[k][3] == 3 && pf[k][3] <= OG_PETAL_MAX_SCALE * og_particle_scl(h),
			      "state %d petal %d type %g scale %g", i, k, pt[k][3], pf[k][3]);
		m = ppre;
	} else
		CHECK(n == l->n, "state %d %dx%d: %d particles, ref %d", i, w, h, n, l->n);
	for (int k = 0; k < m && k < n; k++) {
		const jv *q = jat(l, k);
		CHECK(near(pt[k][0], jnum(jat(q, 0)), 0.05) && near(pt[k][1], jnum(jat(q, 1)), 0.05),
		      "state %d particle %d at (%g,%g), ref (%g,%g)", i, k, pt[k][0], pt[k][1], jnum(jat(q, 0)), jnum(jat(q, 1)));
		CHECK(near(pt[k][2], jnum(jat(q, 2)), 1e-4 * fmax(1, fabs(jnum(jat(q, 2))))), "state %d particle %d z", i, k);
		CHECK(pt[k][3] == jnum(jat(q, 3)), "state %d particle %d type", i, k);
		for (int j = 0; j < 4; j++)
			CHECK(pf[k][j] == jnum(jat(q, 4 + j)), "state %d particle %d pf[%d] = %g, ref %g", i, k, j, pf[k][j],
			      jnum(jat(q, 4 + j)));
	}
}

static void particles_match(void)
{
	const jv *sts = jget(&fix, "states");
	int total = 0;
	for (int i = 0; i < sts->n; i++) {
		const jv *d = jat(sts, i);
		og_wstate s;
		state_from(jget(d, "state"), &s);
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
		og_world_params(&s, pa, pb);
		og_cam c = og_camera(&s, pa, pb);
		particles_check(i, &s, &c, jget(d, "particles"));
		particles_check(i, &s, &c, jget(d, "particlesHD"));
		total += jget(jget(d, "particles"), "list")->n;
	}
	printf("particles_match: %d particles at 480x270 (and 1080p)\n", total);
}

static void v4(const char *what, int i, const float *a, const jv *ref, int n)
{
	for (int k = 0; k < n; k++)
		CHECK(near(a[k], jnum(jat(ref, k)), TOL), "state %d %s[%d] = %g, ref %g", i, what, k, a[k], jnum(jat(ref, k)));
}

static void frame_matches(void)
{
	const jv *sts = jget(&fix, "states");
	for (int i = 0; i < sts->n; i++) {
		const jv *d = jat(sts, i), *u = jget(d, "uniforms");
		og_wstate s;
		state_from(jget(d, "state"), &s);
		og_frame_uniforms fu;
		og_cam c;
		og_frame(&s, 480, 270, &fu, &c);
		v4("SUN", i, fu.sun, jget(u, "SUN"), 4);
		v4("CLD", i, fu.cld, jget(u, "CLD"), 4);
		/* XTRA z/w (glow, sea backdrop) are weights across a band in the plugin (og_frame); outside a band
		 * they are the reference's flags */
		int band = s.band0 < OG_BAND_NONE;
		v4("XTRA", i, fu.xtra, jget(u, "XTRA"), band ? 2 : 4);
		if (band)
			for (int k = 2; k < 4; k++)
				CHECK(fu.xtra[k] >= 0 && fu.xtra[k] <= 1, "state %d XTRA[%d] = %g", i, k, fu.xtra[k]);
		v4("SEA", i, fu.sea, jget(u, "SEA"), 4);
		v4("WX", i, fu.wx, jget(u, "WX"), 4);
		v4("FOG", i, fu.fog, jget(u, "FOG"), 2);
		v4("BKA", i, fu.bka, jget(u, "BKA"), 4);
		v4("BKB", i, fu.bkb, jget(u, "BKB"), 4);
		v4("BKA2", i, fu.bka2, jget(u, "BKA2"), 4);
		v4("BKB2", i, fu.bkb2, jget(u, "BKB2"), 4);
		v4("SEED", i, fu.seed, jget(u, "SEED"), 2);
		CHECK(near(fu.ray, jnum(jget(u, "RAY")), TOL), "state %d RAY %g ref %g", i, fu.ray, jnum(jget(u, "RAY")));
		CHECK(near(fu.hz_px, jnum(jget(u, "HZ")), 1e-3), "state %d HZ %g ref %g", i, fu.hz_px, jnum(jget(u, "HZ")));
		const jv *cam = jget(u, "CAM");
		CHECK(near(c.x, jnum(jat(cam, 0)), TOL) && near(c.y, jnum(jat(cam, 1)), TOL) && near(c.z, jnum(jat(cam, 2)), TOL) &&
			      near(c.yaw, jnum(jat(cam, 3)), TOL),
		      "state %d CAM", i);
		float pt[OG_NPART][4], pf[OG_NPART][4];
		int n = og_particles(&s, &c, 480, 270, 270 * 0.9f, fu.hz_px, pt, pf);
		/* Petals (weather 4) adds petals on purpose: at least the reference's count (particles_match) */
		CHECK(s.weather == 4 ? n >= (int)jnum(jget(u, "NP")) : n == (int)jnum(jget(u, "NP")), "state %d NP %d ref %g", i,
		      n, jnum(jget(u, "NP")));
	}
}

/* ---- C-side behaviour ---------------------------------------------------------------------------- */

static void ids_roundtrip(void)
{
	static const char *want[OG_NPLACES] = {"old_growth", "birch", "pine", "cypress", "gully", "prairie",
					      "meadow", "poppy", "bluebonnet", "snow", "hill_country", "falls",
					      "desert", "dunes", "alpine", "sunflower", "redwood", "mushroom"};
	for (int i = 0; i < OG_NPLACES; i++) {
		CHECK(!strcmp(og_place_id(i), want[i]), "place %d id %s", i, og_place_id(i));
		CHECK(og_place_find(og_place_id(i)) == i, "place %d roundtrip", i);
		CHECK(og_place_name(i) && og_place_name(i)[0], "place %d name", i);
	}
	for (int i = 0; i < OG_NTIMES; i++)
		CHECK(og_time_find(og_time_id(i)) == i, "time %d", i);
	for (int i = 0; i < OG_NSEASONS; i++)
		CHECK(og_season_find(og_season_id(i)) == i, "season %d", i);
	for (int i = 0; i < OG_NWEATHERS; i++)
		CHECK(og_weather_find(og_weather_id(i)) == i, "weather %d", i);
	CHECK(!strcmp(og_time_id(4), "night") && !strcmp(og_season_id(3), "winter") && !strcmp(og_weather_id(4), "petals"),
	      "id spellings");
	CHECK(og_place_find("nope") == -1 && og_place_find(NULL) == -1 && og_time_find("drift") == -1, "unknown ids");
	CHECK(og_place_id(-1) == NULL && og_place_id(OG_NPLACES) == NULL, "out-of-range ids");
}

/* fly at Speed s for sec seconds at 60 fps, ticking the band machine */
static void fly(og_wstate *s, float sec)
{
	for (int f = 0; f < (int)(sec * 60); f++) {
		s->T += 1.0 / 60;
		s->camZ += (1.0 / 60) * s->speed * OG_BASE;
		og_journey_tick(s, 1.0f / 60);
	}
}

static void band_spam(void)
{
	og_wstate s;
	og_world_init(&s, 7);
	og_world_request_place(&s, 5, 0, 19);
	CHECK(s.placeB == 5 && s.place == 0 && s.pending == -1, "idle request starts a band");
	CHECK(near(s.band0, s.camZ + OG_BAND_LEAD, 1e-9) && near(s.band1 - s.band0, 19 * OG_BASE, 1e-4),
	      "band [%g, %g] at camZ %g", s.band0, s.band1, s.camZ);
	CHECK(og_world_band_active(&s), "band active");
	fly(&s, 2);
	for (int k = 0; k < 10; k++)
		og_world_request_place(&s, 6 + k, 0, 19);
	CHECK(s.placeB == 5 && s.pending == 15, "10 requests in one band: placeB %d, pending %d (want 5, 15)", s.placeB,
	      s.pending);
	/* the band ends (camera past band1 + 6), the pending one starts */
	double end = s.band1;
	while (s.camZ <= end + 6.0 + 1e-6)
		fly(&s, 1.0f / 60);
	CHECK(s.place == 5 && s.placeB == 15 && s.pending == -1, "pending applied at band end: place %d placeB %d",
	      s.place, s.placeB);
	CHECK(s.band0 >= s.camZ + OG_BAND_LEAD - 1e-6, "pending band starts ahead");
	/* asking again for the place already growing in clears a pending request */
	og_world_request_place(&s, 3, 1, 19);
	og_world_request_place(&s, 15, 0, 19);
	CHECK(s.pending == -1, "request for placeB clears pending");
	/* quick band length; band length is fixed at band start (speed changes later don't move it) */
	og_world_init(&s, 7);
	s.speed = 2;
	og_world_request_place(&s, 9, 1, 19);
	CHECK(near(s.band1 - s.band0, OG_BAND_QUICK, 1e-9), "quick band 6 u");
	og_world_init(&s, 7);
	s.speed = 2;
	og_world_request_place(&s, 9, 0, 10);
	CHECK(near(s.band1 - s.band0, 10 * OG_BASE * 2, 1e-4), "growin band = 10 s x 1.6 x speed 2");
	s.speed = 0.5f;
	CHECK(near(s.band1 - s.band0, 10 * OG_BASE * 2, 1e-4), "band fixed at start");
	/* idle request for the current place does nothing */
	og_world_init(&s, 7);
	og_world_request_place(&s, 0, 0, 19);
	CHECK(s.band0 >= OG_BAND_NONE && s.pending == -1, "request current place: no band");
}

/* band_ease: a band starts with weight 0 at every z (og_frame and the palette are the idle frame's exactly,
 * though the band starts inside the far reads at cam.z + 30 .. 70), its ease rises 0 -> 1 over OG_BAND_EASE_S
 * by small steps, and a band never ends before its ease has been full for OG_BAND_SETTLE_S (a quick band at a
 * high rate). */
static void band_ease(void)
{
	og_wstate idle, s;
	og_world_init(&idle, 7);
	idle.place = idle.placeB = 13; /* dunes (sea) -> old_growth: backdrop, tint, sea, glow all differ */
	s = idle;
	og_world_request_place(&s, 0, 0, 19);
	CHECK(og_band_ease(&s) == 0.0f && og_band_ease(&idle) == 1.0f, "ease 0 at band start, 1 with no band");
	og_frame_uniforms ua, ub;
	og_cam ca, cb;
	og_frame(&idle, 480, 270, &ua, &ca);
	og_frame(&s, 480, 270, &ub, &cb);
	CHECK(!memcmp(ua.xtra, ub.xtra, sizeof(ua.xtra)) && !memcmp(ua.cld, ub.cld, sizeof(ua.cld)) && ua.hz_px == ub.hz_px &&
	      ua.glow_w == ub.glow_w, "band start: frame uniforms = the idle frame's");
	static float pa_[OG_NRAMPS * OG_RAMP][3], pb_[OG_NRAMPS * OG_RAMP][3];
	float fa[3], fb[3];
	og_palette(&idle, &ca, pa_, fa);
	og_palette(&s, &cb, pb_, fb);
	/* the distant tint (ramp 1, R_DIST) and fog follow the band at cam.z + 70; B's own ramps (grB, gB) are
	 * uploaded whatever the weight and the shader weighs them */
	CHECK(!memcmp(pa_[OG_RAMP], pb_[OG_RAMP], sizeof(float) * 3 * OG_RAMP) && !memcmp(fa, fb, sizeof(fa)),
	      "band start: distant tint and fog = the idle ones");
	float prev = 0, worst = 0;
	int f = 0;
	for (; f < 600 && og_band_ease(&s) < 1.0f; f++) {
		og_journey_tick(&s, 1.0f / 60);
		float e = og_band_ease(&s);
		worst = fmaxf(worst, e - prev);
		CHECK(e >= prev, "ease never falls");
		prev = e;
	}
	CHECK(near(f / 60.0, OG_BAND_EASE_S, 0.02), "ease full after %.2f s (want %.1f)", f / 60.0, OG_BAND_EASE_S);
	CHECK(worst < 0.01f, "ease step %.4f per frame (want < 0.01)", worst);
	/* quick band, camera thrown past its end at once: it waits for the ease */
	og_world_init(&s, 7);
	og_world_request_place(&s, 5, 1, 19);
	s.camZ = s.band1 + 10;
	og_journey_tick(&s, 1.0f / 60);
	CHECK(og_world_band_active(&s) && s.place == 0, "band past the camera waits for its ease");
	for (int k = 0; k < (int)(OG_BAND_EASE_S * 60) + 2; k++)
		og_journey_tick(&s, 1.0f / 60);
	CHECK(og_world_band_active(&s) && og_band_ease(&s) == 1.0f, "ease full: the band still settles");
	for (int k = 0; k < (int)(OG_BAND_SETTLE_S * 60) + 2; k++)
		og_journey_tick(&s, 1.0f / 60);
	CHECK(!og_world_band_active(&s) && s.place == 5, "band ends once its ease has been full OG_BAND_SETTLE_S");
}

/* band_lead_rate: at a high flight rate (Grow-in 4, Speed 3, full music push) a band starts far enough ahead
 * that the camera cannot reach it before its ease is full; at Speed 1 (even fully pushed) the lead is
 * OG_BAND_LEAD exactly */
static void band_lead_rate(void)
{
	static const float RATE[3] = {(float)OG_BASE, (float)OG_BASE * 2.5f, (float)OG_BASE * 3 * 2.5f};
	for (int i = 0; i < 3; i++) {
		og_wstate s;
		og_world_init(&s, 7);
		s.speed = i == 2 ? 3.0f : 1.0f;
		s.rate = RATE[i];
		og_world_request_place(&s, 5, 0, 4);
		double lead = s.band0 - s.camZ;
		if (i < 2)
			CHECK(near(lead, OG_BAND_LEAD, 1e-9), "rate %.1f u/s: lead %.2f (want %.0f)", RATE[i], lead, OG_BAND_LEAD);
		CHECK(lead / RATE[i] >= OG_BAND_EASE_S, "rate %.1f u/s: lead %.2f u reached in %.2f s, before the %.0f s ease",
		      RATE[i], lead, lead / RATE[i], OG_BAND_EASE_S);
		printf("band_lead_rate: rate %.1f u/s -> lead %.2f u (%.2f s)\n", RATE[i], lead, lead / RATE[i]);
	}
}

static int in_next(int from, int to);

static void journey_runs(void)
{
	og_wstate s;
	og_world_init(&s, 12345);
	og_journey_set(&s, 1);
	/* Journey plans its next place OG_JOURNEY_LEAD ahead and starts the band only once it is OG_BAND_LEAD ahead
	 * (a place key until then starts at once instead of waiting a whole Journey grow-in) */
	CHECK(s.journey && !og_world_band_active(&s) && s.jnext >= 0 && s.jnext != s.place &&
	      s.jnext_z >= s.camZ + OG_JOURNEY_LEAD - 1e-6, "journey plans ahead (no band yet)");
	int changes = 0, last = s.place, bad = 0, starts = 0, was_band = 0;
	double t0 = s.camZ;
	for (int f = 0; f < 60 * 60 * 30 && changes < 40; f++) { /* up to 30 min */
		s.T += 1.0 / 60;
		s.camZ += OG_BASE / 60;
		og_journey_tick(&s, 1.0f / 60);
		if (s.place != last) {
			if (!in_next(last, s.place))
				bad++;
			last = s.place;
			changes++;
			/* the next place is planned at once, at least OG_JOURNEY_LEAD ahead (v0.2's pace) */
			if (og_world_band_active(&s) || s.jnext < 0 || s.jnext_z < s.camZ + OG_JOURNEY_LEAD - 1e-6)
				bad++;
		}
		/* a Journey band starts OG_BAND_LEAD ahead (within one frame's flight), as a requested band does */
		if (og_world_band_active(&s) && !was_band) {
			starts++;
			if (s.band0 < s.camZ + OG_BAND_LEAD - 1e-6 || s.band0 > s.camZ + OG_BAND_LEAD + OG_BASE / 60 + 1e-6 ||
			    og_band_ease(&s) > 0.01f)
				bad++;
		}
		was_band = og_world_band_active(&s);
	}
	double per = (s.camZ - t0) / OG_BASE / changes;
	CHECK(changes >= 10, "journey made %d changes", changes);
	CHECK(bad == 0 && starts >= changes, "journey: %d moves outside NEXT, plans too close or bands not at the lead "
	      "(%d starts, %d changes)", bad, starts, changes);
	printf("journey_runs: %d changes, %.1f s per place at Speed 1 (reference ~30 s; LEAD %.0f u)\n", changes, per,
	       OG_JOURNEY_LEAD);
	/* same seed, same journey */
	og_wstate a, b;
	og_world_init(&a, 99);
	og_world_init(&b, 99);
	og_journey_set(&a, 1);
	og_journey_set(&b, 1);
	fly(&a, 300);
	fly(&b, 300);
	CHECK(a.place == b.place && a.placeB == b.placeB && a.band0 == b.band0 && a.jnext == b.jnext &&
	      a.jnext_z == b.jnext_z, "journey deterministic per seed");
	/* a manual request while Journey's next place is only planned starts at once (the plan is dropped), then
	 * Journey carries on from it */
	og_world_init(&s, 3);
	og_journey_set(&s, 1);
	fly(&s, 5);
	int want = s.jnext == 7 ? 8 : 7;
	og_world_request_place(&s, want, 0, 19);
	CHECK(og_world_band_active(&s) && s.placeB == want && s.pending == -1 && s.jnext < 0 &&
	      near(s.band0, s.camZ + OG_BAND_LEAD, 1e-9), "journey: request before the band starts at once");
	while (s.place != want && s.camZ < 1e4)
		fly(&s, 1);
	fly(&s, 1);
	CHECK(s.place == want && s.journey && s.jnext >= 0 && s.jnext != want, "journey resumes after the request");
	/* a manual request during a started Journey band is deferred (latest wins) */
	og_world_init(&s, 3);
	og_journey_set(&s, 1);
	while (!og_world_band_active(&s) && s.camZ < 1e4)
		fly(&s, 1.0f / 60);
	want = s.placeB == 7 ? 8 : 7;
	og_world_request_place(&s, want, 0, 19);
	CHECK(s.pending == want && s.placeB != want, "journey: request during its band deferred");
	while (s.placeB != want && s.camZ < 1e4)
		fly(&s, 1);
	CHECK(s.placeB == want && s.pending == -1 && s.journey, "journey: pending grows in next");
	/* journey off mid-band lets the band finish (no pop) */
	og_world_init(&s, 5);
	og_journey_set(&s, 1);
	fly(&s, 35); /* band now showing (planned 70 u ahead, started 30 u ahead after 25 s) */
	CHECK(og_world_band_active(&s), "journey band active");
	int pb = s.placeB;
	og_journey_set(&s, 0);
	CHECK(s.placeB == pb && og_world_band_active(&s), "journey off keeps the visible band");
	fly(&s, 60);
	CHECK(s.place == pb && !og_world_band_active(&s) && s.band0 >= OG_BAND_NONE, "band finished, idle");
}

static const int next_tab[OG_NPLACES][6] = {
	{1, 16, 17, 4, 2, -1}, {0, 2, 6, 9, -1}, {1, 9, 14, 0, -1}, {4, 11, 0, 10, 13, -1}, {11, 3, 0, 17, -1},
	{6, 8, 10, 15, -1},    {5, 7, 8, 1, 15, -1}, {6, 8, 15, -1}, {6, 7, 5, 10, -1}, {2, 14, 1, -1},
	{8, 5, 12, 11, 3, -1}, {4, 3, 10, -1},  {10, 13, -1},   {12, 3, 5, -1},  {2, 9, -1},
	{5, 6, 7, -1},         {0, 17, -1},     {0, 16, 4, -1}};
static int in_next(int from, int to)
{
	for (int k = 0; next_tab[from][k] >= 0; k++)
		if (next_tab[from][k] == to)
			return 1;
	return 0;
}

static void drift_continuity(void)
{
	static float pal[OG_NRAMPS * OG_RAMP][3], prev[OG_NRAMPS * OG_RAMP][3];
	og_wstate s;
	og_world_init(&s, 1);
	s.time = 0;
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4], fog[3];
	double worst = 0, worst_t = 0, nworst = 0, nworst_t = 0;
	float prev_night = 0;
	int steps = 0;
	float speed = 1;
	og_frame_uniforms fu;
	og_cam c;
	while (s.time < 5.0f - 1e-6f) {
		og_world_params(&s, pa, pb);
		c = og_camera(&s, pa, pb);
		og_palette(&s, &c, pal, fog);
		og_frame(&s, 480, 270, &fu, &c);
		if (steps) {
			for (int k = 0; k < OG_NRAMPS * OG_RAMP; k++)
				for (int j = 0; j < 3; j++) {
					double e = fabs(pal[k][j] - prev[k][j]);
					if (e > worst)
						worst = e, worst_t = s.time;
				}
			if (fabs(fu.sun[2] - prev_night) > nworst)
				nworst = fabs(fu.sun[2] - prev_night), nworst_t = s.time;
		}
		memcpy(prev, pal, sizeof(pal));
		prev_night = fu.sun[2];
		float t = s.time;
		og_time_drift(&s, 1.0f / 60 * speed);
		if (s.time < t) /* wrapped */
			break;
		steps++;
	}
	CHECK(worst <= 3.0 / 255, "drift: palette step %.4f at time %.4f (bound %.4f)", worst, worst_t, 3.0 / 255);
	printf("drift_continuity: %d steps, worst palette step %.5f (= %.3f/255) at time %.3f; palette has no night "
	       "term; the reference's night uniform snaps by %.2f at time %.3f (SUN.z, shader side)\n",
	       steps, worst, worst * 255, worst_t, nworst, nworst_t);
}

/* ---- the eased water/sea step (ruling: no horizon jolt at a band's end) --------------------------- */

static void band_no_jolt(void)
{
	/* outside a band the eased centerY is the reference's exactly, for every place */
	for (int pl = 0; pl < OG_NPLACES; pl++) {
		og_wstate a, b;
		og_world_init(&a, 1);
		a.place = a.placeB = pl;
		b = a;
		b.ref_water_step = 1;
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
		og_world_params(&a, pa, pb);
		for (double z = 300; z < 400; z += 3.7)
			CHECK(og_center_y(&a, z, pa, pb) == og_center_y(&b, z, pa, pb), "place %d centerY(%g) differs", pl, z);
	}
	/* dunes (sea) -> poppy (no water): step the camera through the band at 1/60 s, Speed 1. The horizon in pixels
	 * at 480x270 is og_frame's hz_px; its per-frame change must stay under 0.5 px, band end included. */
	for (int ref = 1; ref >= 0; ref--) {
		og_wstate s;
		og_world_init(&s, 1);
		s.place = 13;
		s.ref_water_step = ref;
		og_world_request_place(&s, 7, 0, 19);
		/* the ease is full (this walks camZ through the band without ticking) */
		s.band_age = OG_BAND_EASE_S + OG_BAND_SETTLE_S;
		double b0 = s.band0, b1 = s.band1;
		float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
		og_frame_uniforms u;
		og_cam c;
		double worst = 0, worst_z = 0, worst_cy = 0, prev_hz = 0, prev_cy = 0;
		int n = 0;
		for (s.camZ = b0 - 20; s.camZ < b1 + 20; s.camZ += OG_BASE / 60, n++) {
			og_world_params(&s, pa, pb);
			og_frame(&s, 480, 270, &u, &c);
			double cy = og_center_y(&s, s.camZ, pa, pb) * 270 * 0.9; /* centerY at the camera, ~px */
			if (n) {
				if (fabs(u.hz_px - prev_hz) > worst)
					worst = fabs(u.hz_px - prev_hz), worst_z = s.camZ;
				if (fabs(cy - prev_cy) > worst_cy)
					worst_cy = fabs(cy - prev_cy);
			}
			prev_hz = u.hz_px;
			prev_cy = cy;
		}
		printf("band_no_jolt (%s step): dunes->poppy band [%.1f, %.1f], %d frames: worst horizon step %.3f px at "
		       "camZ %.2f, worst centerY step %.3f px\n",
		       ref ? "reference" : "eased", b0, b1, n, worst, worst_z, worst_cy);
		if (!ref) {
			CHECK(worst < 0.5, "eased: horizon step %.3f px at camZ %.2f (bound 0.5 px)", worst, worst_z);
			CHECK(worst_cy < 0.5, "eased: centerY step %.3f px (bound 0.5 px)", worst_cy);
		}
	}
}

/* ---- particle cross-fade over a glide ----------------------------------------------------------------- */

/* particles_night_fade: Drift's eased night (pnight) thins the birds out and fills the fireflies in by id
 * instead of swapping the whole set at the reference's night flip. Meadow by day: at weights 0, .5, 1 the bird
 * count is max, between, 0 and the fireflies the reverse; the ends are exactly the reference's sets (the
 * snapped flag at day, and at night). */
static int count_type(const float pt[OG_NPART][4], int n, int type)
{
	int c = 0;
	for (int i = 0; i < n; i++)
		c += (int)pt[i][3] == type;
	return c;
}

static void particles_night_fade(void)
{
	og_wstate s;
	og_world_init(&s, 1);
	s.place = s.placeB = 6;
	s.time = 1;
	static float pt[OG_NPART][4], pf[OG_NPART][4], rpt[OG_NPART][4], rpf[OG_NPART][4];
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	int found = 0;
	for (double T = 0; T < 400 && !found; T += 0.5) {
		s.T = T;
		s.camZ = 300 + T * OG_BASE;
		og_world_params(&s, pa, pb);
		og_cam c = og_camera(&s, pa, pb);
		int bird[3], fly[3];
		static const float W[3] = {0.0f, 0.5f, 1.0f};
		for (int k = 0; k < 3; k++) {
			s.pnight_on = 1;
			s.pnight = W[k];
			int n = og_particles(&s, &c, 480, 270, 243, 120, pt, pf);
			bird[k] = count_type((const float(*)[4])pt, n, 0);
			fly[k] = count_type((const float(*)[4])pt, n, 2);
		}
		if (bird[0] < 4 || fly[2] < 4)
			continue; /* a frame with a flock in the sky and fireflies near */
		found = 1;
		printf("particles_night_fade: meadow T %g, birds at night 0/.5/1: %d %d %d, fireflies %d %d %d\n", T, bird[0],
		       bird[1], bird[2], fly[0], fly[1], fly[2]);
		CHECK(bird[0] > bird[1] && bird[1] > bird[2] && bird[2] == 0, "T %g birds at night 0/.5/1: %d %d %d", T,
		      bird[0], bird[1], bird[2]);
		CHECK(fly[0] == 0 && fly[0] < fly[1] && fly[1] < fly[2], "T %g fireflies at night 0/.5/1: %d %d %d", T,
		      fly[0], fly[1], fly[2]);
		/* the ends are the reference's sets: weight 0 by day = the flag off, weight 1 at night = the flag on */
		s.pnight_on = 1;
		s.pnight = 0;
		int n = og_particles(&s, &c, 480, 270, 243, 120, pt, pf);
		s.pnight_on = 0;
		int rn = og_particles(&s, &c, 480, 270, 243, 120, rpt, rpf);
		CHECK(n == rn && !memcmp(pt, rpt, sizeof(float) * 4 * n) && !memcmp(pf, rpf, sizeof(float) * 4 * n),
		      "weight 0 by day = the reference's set (%d vs %d)", n, rn);
		s.time = 4;
		s.pnight_on = 1;
		s.pnight = 1;
		n = og_particles(&s, &c, 480, 270, 243, 120, pt, pf);
		s.pnight_on = 0;
		rn = og_particles(&s, &c, 480, 270, 243, 120, rpt, rpf);
		CHECK(n == rn && !memcmp(pt, rpt, sizeof(float) * 4 * n) && !memcmp(pf, rpf, sizeof(float) * 4 * n),
		      "weight 1 at night = the reference's set (%d vs %d)", n, rn);
		s.time = 1;
	}
	CHECK(found, "no meadow frame with a flock and fireflies near");
}

static void particles_crossfade(void)
{
	/* clear -> petals in spring on the meadow at golden: the two sets differ (petals) and share some (birds) */
	og_wstate a, b;
	og_world_init(&a, 1);
	a.place = a.placeB = 6;
	a.time = 2;
	a.T = 40;
	b = a;
	b.weather = 4;
	b.season = 0;
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	og_world_params(&a, pa, pb);
	og_cam c = og_camera(&a, pa, pb);
	og_frame_uniforms u;
	og_frame(&a, 480, 270, &u, &c);
	static float opt[OG_NPART][4], opf[OG_NPART][4], npt[OG_NPART][4], npf[OG_NPART][4], pt[OG_NPART][4],
		pf[OG_NPART][4];
	int no = og_particles(&a, &c, 480, 270, 243, u.hz_px, opt, opf);
	int nn = og_particles(&b, &c, 480, 270, 243, u.hz_px, npt, npf);
	CHECK(nn > no, "petals add particles (%d old, %d new)", no, nn);
	/* the ends are the two sets exactly */
	int n0 = og_particles_crossfade((const float(*)[4])opt, (const float(*)[4])opf, no, (const float(*)[4])npt,
					(const float(*)[4])npf, nn, 0, pt, pf);
	CHECK(n0 == no && !memcmp(pt, opt, sizeof(float) * 4 * no), "w 0 = the old set");
	int n1 = og_particles_crossfade((const float(*)[4])opt, (const float(*)[4])opf, no, (const float(*)[4])npt,
					(const float(*)[4])npf, nn, 1, pt, pf);
	CHECK(n1 == nn, "w 1 = the new set's count (%d, want %d)", n1, nn);
	/* stepping w over a 3 s glide at 60 fps: the count moves by at most 2 per frame (one leaving, one arriving),
	 * and the middle shows some of each */
	int prev = n0, worst = 0, mid_old = 0, mid_new = 0;
	for (int k = 1; k <= 180; k++) {
		float g = k / 180.0f, w = g * g * (3 - 2 * g);
		int n = og_particles_crossfade((const float(*)[4])opt, (const float(*)[4])opf, no, (const float(*)[4])npt,
					       (const float(*)[4])npf, nn, w, pt, pf);
		if (abs(n - prev) > worst)
			worst = abs(n - prev);
		prev = n;
		if (k == 90)
			for (int i = 0; i < n; i++) {
				int in_o = 0, in_n = 0;
				for (int j = 0; j < no; j++)
					in_o |= !memcmp(pt[i], opt[j], 16);
				for (int j = 0; j < nn; j++)
					in_n |= !memcmp(pt[i], npt[j], 16);
				mid_old += in_o && !in_n;
				mid_new += in_n && !in_o;
			}
	}
	CHECK(worst <= 2, "count step %d per frame (bound 2)", worst);
	CHECK(mid_new > 0, "mid-glide shows some of the new set (%d old-only, %d new-only)", mid_old, mid_new);
	printf("particles_crossfade: %d old, %d new; worst count step %d per frame; mid-glide %d old-only + %d new-only\n",
	       no, nn, worst, mid_old, mid_new);
	/* the other way (petals -> clear): mid-glide some petals still fall, the shared ones stay */
	{
		int n = og_particles_crossfade((const float(*)[4])npt, (const float(*)[4])npf, nn, (const float(*)[4])opt,
					       (const float(*)[4])opf, no, 0.5f, pt, pf);
		CHECK(n > no && n < nn, "petals -> clear at w 0.5: %d particles (between %d and %d)", n, no, nn);
	}
	/* shared particles are kept once at every w */
	n0 = og_particles_crossfade((const float(*)[4])opt, (const float(*)[4])opf, no, (const float(*)[4])opt,
				    (const float(*)[4])opf, no, 0.5f, pt, pf);
	CHECK(n0 == no, "identical sets: %d kept at w 0.5 (want %d)", n0, no);
}

/* ---- Journey off / next-prev base: og_world_target ------------------------------------------------- */

static void journey_off_target(void)
{
	og_wstate s;
	og_world_init(&s, 4);
	CHECK(og_world_target(&s) == s.place, "idle: target = place");
	og_journey_set(&s, 1);
	fly(&s, 50); /* B is growing in */
	CHECK(og_world_band_active(&s), "journey band active");
	int a = s.place, b = s.placeB;
	CHECK(og_world_target(&s) == b, "band: target = placeB (%d), not place %d", b, a);
	/* the source's Journey-off: journey off, request the target. No return trip to A. */
	og_journey_set(&s, 0);
	og_world_request_place(&s, og_world_target(&s), 0, 19);
	CHECK(s.pending == -1 && s.placeB == b, "journey off: no pending return trip (pending %d)", s.pending);
	int saw_a_again = 0;
	for (int k = 0; k < 120; k++) {
		fly(&s, 1);
		if (s.placeB == a && og_world_band_active(&s))
			saw_a_again = 1;
	}
	CHECK(!saw_a_again && s.place == b && !og_world_band_active(&s), "journey off: settles on %d (place %d)", b,
	      s.place);
	/* a pending request is the target */
	og_world_init(&s, 4);
	og_world_request_place(&s, 5, 0, 19);
	og_world_request_place(&s, 9, 0, 19);
	CHECK(og_world_target(&s) == 9, "pending: target = pending (%d)", og_world_target(&s));
	printf("journey_off_target: Journey off mid-band settles on the arriving place, no return band\n");
}

/* ---- v0.1 migration ------------------------------------------------------------------------------- */

static void migrate_look(void)
{
	static const struct {
		const char *look, *place;
	} MAP[] = {{"frost", "snow"},       {"lichen", "mushroom"}, {"roots", "redwood"},     {"tide", "dunes"},
		   {"grass", "prairie"},    {"canopy", "old_growth"}, {"fern", "gully"},      {"oldgrowth", "old_growth"},
		   {"meadow", "meadow"},    {"poppy", "poppy"},     {"iris", "meadow"},       {"bluebonnet", "bluebonnet"}};
	for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
		int p = og_place_from_look(MAP[i].look);
		CHECK(p == og_place_find(MAP[i].place), "look %s -> %s (got %d)", MAP[i].look, MAP[i].place, p);
	}
	CHECK(og_place_from_look("nope") == -1 && og_place_from_look(NULL) == -1 && og_place_from_look("") == -1,
	      "unknown look -> -1");
	/* the settings blob: autocycle_min > 0 becomes Journey, otherwise the mapped place */
	const char *a = og_migrate_place("tide", 3), *b = og_migrate_place("tide", 0);
	CHECK(a && !strcmp(a, "journey"), "look=tide autocycle_min=3 -> journey (got %s)", a ? a : "NULL");
	CHECK(b && !strcmp(b, "dunes"), "look=tide autocycle_min=0 -> dunes (got %s)", b ? b : "NULL");
	const char *c = og_migrate_place("nope", 0), *d = og_migrate_place("nope", 5);
	CHECK(c && !strcmp(c, "old_growth"), "unknown look -> old_growth default (got %s)", c ? c : "NULL");
	CHECK(d && !strcmp(d, "journey"), "unknown look + autocycle -> journey (got %s)", d ? d : "NULL");
}

/* ---- audio mapping (og_world_drive) --------------------------------------------------------------- */

static void audio_mapping(void)
{
	const float dt = 1.0f / 60;
	og_wstate s;
	/* silence: BASE x Speed exactly, camZ advances by it */
	og_world_init(&s, 1);
	s.speed = 1.5f;
	double z0 = s.camZ;
	for (int i = 0; i < 60; i++)
		og_world_drive(&s, dt, 0, 0, 0, 0.7f, 0);
	CHECK(near(s.rate, OG_BASE * 1.5, 1e-5), "silent rate %g (want %g)", s.rate, OG_BASE * 1.5);
	CHECK(near(s.camZ - z0, OG_BASE * 1.5, 1e-3), "silent camZ advance %g over 1 s", s.camZ - z0);
	CHECK(s.lift == 0 && near(s.sway, 1.0, 1e-9), "silent: lift 0, sway 1 (got %g, %g)", s.lift, s.sway);
	/* steady push: rate -> BASE x Speed x (1 + 1.5 x music x push) */
	og_world_init(&s, 1);
	for (int i = 0; i < 600; i++)
		og_world_drive(&s, dt, 1, 0, 0, 0.8f, 0);
	CHECK(near(s.rate, OG_BASE * (1 + 1.5 * 0.8), 1e-3), "pushed rate %g (want %g)", s.rate,
	      OG_BASE * (1 + 1.5 * 0.8));
	/* push eases with tau 0.6 s: after 0.6 s about 63 % of the way */
	og_world_init(&s, 1);
	for (int i = 0; i < 36; i++)
		og_world_drive(&s, dt, 1, 0, 0, 1, 0);
	double frac = (s.rate / OG_BASE - 1) / 1.5;
	CHECK(frac > 0.58 && frac < 0.68, "push after 0.6 s at %.3f of its target (tau 0.6 s)", frac);
	/* Hold eases the music out (music_gate), never steps: rate falls to BASE */
	for (int i = 0; i < 600; i++)
		og_world_drive(&s, dt, 1, 0, 0, 1, 1);
	CHECK(near(s.rate, OG_BASE, 1e-3), "held rate %g (want BASE)", s.rate);
	/* at dt 1/30 s (a 30 fps canvas) the mapping keeps time: the same advance per second in silence, the push
	 * tau, the 40 ms lift attack, and the rate cap per second (OG_RATE_STEP per 1/60 s: exp(2 x 0.045) per step) */
	{
		const float d30 = 1.0f / 30;
		og_wstate a;
		og_world_init(&a, 1);
		double za = a.camZ;
		for (int i = 0; i < 30; i++)
			og_world_drive(&a, d30, 0, 0, 0, 0.7f, 0);
		CHECK(near(a.camZ - za, OG_BASE, 1e-3), "dt 1/30: silent camZ advance %g over 1 s", a.camZ - za);
		og_world_init(&a, 1);
		for (int i = 0; i < 18; i++)
			og_world_drive(&a, d30, 1, 0, 0, 1, 0);
		double fr30 = (a.rate / OG_BASE - 1) / 1.5;
		CHECK(fr30 > 0.5 && fr30 < 0.68, "dt 1/30: push after 0.6 s at %.3f of its target", fr30);
		og_world_init(&a, 1);
		og_world_drive(&a, d30, 0, 1, 0, 1, 0);
		CHECK(a.lift > 0.5f && a.lift < 0.62f, "dt 1/30: lift after one frame %.3f (want ~0.57)", a.lift);
		og_world_init(&a, 1);
		double w30 = 0;
		float p30 = 0;
		for (int i = 0; i < 30 * 20; i++) {
			og_world_drive(&a, d30, (i / 15) % 2 ? 1.0f : 0.0f, 0, 0, 1, (i / 39) % 2);
			if (i && fabs(a.rate - p30) / p30 > w30)
				w30 = fabs(a.rate - p30) / p30;
			p30 = a.rate;
		}
		CHECK(w30 <= expf(2 * OG_RATE_STEP) - 1 + 1e-4, "dt 1/30: worst per-step rate change %.4f (cap %.4f)", w30,
		      expf(2 * OG_RATE_STEP) - 1);
		printf("audio_mapping: dt 1/30 worst per-step rate change %.4f (cap %.4f)\n", w30, expf(2 * OG_RATE_STEP) - 1);
	}
	/* square-wave push (0.5 s period) and Hold toggles (1.3 s): per-step rate change <= 5 % */
	og_world_init(&s, 1);
	double worst = 0;
	float prev = 0;
	for (int i = 0; i < 60 * 20; i++) {
		float push = (i / 30) % 2 ? 1.0f : 0.0f;
		int hold = (i / 78) % 2;
		og_world_drive(&s, dt, push, 0, 0, 1, hold);
		if (i) {
			double r = fabs(s.rate - prev) / prev;
			if (r > worst)
				worst = r;
		}
		prev = s.rate;
	}
	CHECK(worst <= 0.05, "square push + Hold toggles: worst per-step rate change %.4f (bound 0.05)", worst);
	printf("audio_mapping: worst per-step rate change %.4f under square push + Hold toggles\n", worst);
	/* lift follows flash with a 40 ms attack (one-pole), never a one-frame jump to the top */
	og_world_init(&s, 1);
	og_world_drive(&s, dt, 0, 1, 0, 1, 0);
	CHECK(s.lift > 0.2f && s.lift < 0.45f, "lift after one 1/60 s frame %.3f (40 ms attack: ~0.34)", s.lift);
	og_world_init(&s, 1);
	for (int i = 0; i < 40; i++)
		og_world_drive(&s, 0.001f, 0, 1, 0, 1, 0);
	CHECK(s.lift > 0.58f && s.lift < 0.68f, "lift after 40 ms %.3f (want ~0.63)", s.lift);
	for (int i = 0; i < 60; i++)
		og_world_drive(&s, dt, 0, 1, 0, 1, 0);
	CHECK(s.lift > 0.97f && s.lift <= 1.0f, "lift settles at the flash (%.3f)", s.lift);
	float top = s.lift;
	og_world_drive(&s, dt, 0, 0, 0, 1, 0);
	CHECK(s.lift < top && s.lift > top * 0.5f, "lift releases, eased (%.3f -> %.3f)", top, s.lift);
	for (int i = 0; i < 120; i++)
		og_world_drive(&s, dt, 0, 0, 0, 1, 0);
	CHECK(s.lift < 0.01f, "lift rests at 0 (%.4f)", s.lift);
	/* music 0: no lift, no sway boost, no push */
	og_world_init(&s, 1);
	for (int i = 0; i < 120; i++)
		og_world_drive(&s, dt, 1, 1, 1, 0, 0);
	CHECK(s.lift == 0 && near(s.sway, 1.0, 1e-6) && near(s.rate, OG_BASE, 1e-6), "music 0: lift %g sway %g rate %g",
	      s.lift, s.sway, s.rate);
	/* shimmer strengthens sway, eased */
	og_world_init(&s, 1);
	og_world_drive(&s, dt, 0, 0, 1, 1, 0);
	float s1 = s.sway;
	for (int i = 0; i < 120; i++)
		og_world_drive(&s, dt, 0, 0, 1, 1, 0);
	CHECK(s1 > 1.0f && s1 < s.sway && s.sway > 1.5f, "shimmer sway %.3f -> %.3f", s1, s.sway);
	/* a typed Speed change eases (log space, tau 0.6 s): no rate step over 5 % per 1/60 s, for any jump, also with
	 * push and Hold moving at the same time; band length uses the setting */
	{
		static const float J[][2] = {{1, 3}, {0.25f, 3}, {3, 0.25f}, {0.25f, 1}};
		for (int k = 0; k < 4; k++)
			for (int pushed = 0; pushed < 2; pushed++) {
				og_world_init(&s, 1);
				s.speed = J[k][0];
				for (int i = 0; i < 600; i++)
					og_world_drive(&s, dt, pushed ? 1.0f : 0.0f, 0, 0, 1, 0);
				s.speed = J[k][1];
				double w = 0;
				float pr = s.rate;
				for (int i = 0; i < 600; i++) {
					/* with push: the push drops and Hold engages in the same step as the Speed jump */
					og_world_drive(&s, dt, 0, 0, 0, 1, pushed);
					double r = fabs(s.rate - pr) / pr;
					if (r > w)
						w = r;
					pr = s.rate;
				}
				CHECK(w <= 0.05, "speed %.2f -> %.2f%s: worst per-step rate change %.4f (bound 0.05)", J[k][0],
				      J[k][1], pushed ? " (+ push off, Hold on)" : "", w);
				CHECK(near(s.rate, OG_BASE * J[k][1], 1e-3 * J[k][1]), "speed %.2f -> %.2f settles: rate %g",
				      J[k][0], J[k][1], s.rate);
				printf("audio_mapping: speed %.2f -> %.2f%s: worst per-step rate change %.4f\n", J[k][0], J[k][1],
				       pushed ? " (+ push off, Hold on)" : "", w);
			}
		og_world_request_place(&s, 5, 0, 10);
		CHECK(near(s.band1 - s.band0, 10 * OG_BASE * 1.0, 1e-4), "band length uses the Speed setting (1)");
	}
	/* T advances with dt; NaN inputs are ignored */
	og_world_init(&s, 1);
	og_world_drive(&s, 0.05f, NAN, NAN, NAN, NAN, 0);
	CHECK(near(s.T, 0.05, 1e-6) && isfinite(s.rate) && isfinite(s.lift) && isfinite(s.sway), "T %g, NaN-safe", s.T);
}


/* the controller's flight hooks: at rest nothing changes; steer / look offset the camera; full down stops at the
 * floor (over the ground at the camera's x); mist thickens the fog, bloom adds to the shafts; the speed bend and
 * surge bend the rate inside its clamp and cap; the pad flash lifts the light without music */
static void pad_hooks(void)
{
	/* old growth, cypress, snow, mushroom (shapes near the path: the clear corridor shapes the steer), desert (none:
	 * full reach) */
	static const int PL[5] = {0, 3, 9, 17, 12};
	int lowered = 0, lower_tries = 0;
	for (int pi = 0; pi < 5; pi++)
		for (int zi = 0; zi < 40; zi++) {
			og_wstate s;
			og_world_init(&s, 1);
			s.place = s.placeB = PL[pi];
			s.camZ = 300 + zi * 37.3;
			float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
			og_world_params(&s, pa, pb);
			og_cam c0 = og_camera(&s, pa, pb);
			og_frame_uniforms u0, u1;
			og_cam fc;
			og_frame(&s, 480, 270, &u0, &fc);
			s.pad = (og_pad_out){0, 0, 0, 1, 0, 0, 0, 0};
			og_cam r = og_camera(&s, pa, pb);
			CHECK(r.x == c0.x && r.y == c0.y && r.z == c0.z && r.yaw == c0.yaw && r.slope == c0.slope && r.hz == c0.hz, "place %d z %g: the pad at rest moved the camera", PL[pi], s.camZ);
			float cl_[OG_PAD_COR_NB], cr_[OG_PAD_COR_NB];
			og_pad_corridor(&s, pa, pb, cl_, cr_);
			float base = og_path_base(&s, s.camZ, pa, pb);
			int open = PL[pi] == 12;
			s.pad.steer_x = 1;
			og_cam cx = og_camera(&s, pa, pb);
			float hx = cx.y - base, cside = og_pad_corridor_at(cr_, hx);
			double want = fmin(OG_PAD_STEER_X, fmax(0, cside));
			CHECK(cx.x >= c0.x - 1e-4f && cx.x <= c0.x + want + 1e-4, "steer x: cam.x %g (want %g .. %g: corridor %g)", cx.x, c0.x,
			      c0.x + want, cside);
			if (open)
				CHECK(near(cx.x, c0.x + OG_PAD_STEER_X, 1e-4), "steer x, nothing in the way: cam.x %g (want %g)", cx.x,
				      c0.x + OG_PAD_STEER_X);
			float fl = og_pad_floor(&s, cx.x, s.camZ, pa, pb);
			CHECK(cx.y >= fl - 1e-4f, "steer x: cam.y %g under the floor %g", cx.y, fl);
			s.pad.steer_x = 0;
			s.pad.steer_y = 1;
			og_cam cu = og_camera(&s, pa, pb);
			CHECK(cu.y >= c0.y - 1e-4f && cu.y <= c0.y + OG_PAD_STEER_UP + 1e-3f && cu.x == c0.x, "steer up: cam.y %g (rest %g)",
			      cu.y, c0.y);
			if (open)
				CHECK(cu.y >= c0.y + OG_PAD_STEER_UP - 1e-3f, "steer up, nothing in the way: cam.y %g (want >= %g)", cu.y,
				      c0.y + OG_PAD_STEER_UP);
			/* up stops before a height where the path centre is less clear than at rest */
			float c_rest = fminf(og_pad_corridor_at(cl_, c0.y - base), og_pad_corridor_at(cr_, c0.y - base));
			for (float h = c0.y - base; h <= cu.y - base; h += 0.05f)
				CHECK(fminf(og_pad_corridor_at(cl_, h), og_pad_corridor_at(cr_, h)) >= fminf(c_rest, 0) - 1e-3f,
				      "steer up passed a blocked height %g (rest %g, top %g)", h, c0.y - base, cu.y - base);
			s.pad.steer_y = -1;
			s.pad.steer_x = -1;
			og_cam cd = og_camera(&s, pa, pb);
			fl = og_pad_floor(&s, cd.x, s.camZ, pa, pb);
			CHECK(near(cd.y, fl, 1e-4) || cd.y > fl, "steer down-left: cam.y %g, floor %g", cd.y, fl);
			CHECK(cd.y <= c0.y + 1e-4f || near(c0.y, fl, 1e-3) || c0.y < fl, "steer down raised the camera (%g -> %g)", c0.y,
			      cd.y);
			if (c0.y > fl + 0.05f) {
				lower_tries++;
				lowered += cd.y < c0.y - 0.01f;
			}
			s.pad.steer_x = s.pad.steer_y = 0;
			s.pad.look = -1;
			og_cam cl = og_camera(&s, pa, pb);
			CHECK(near(cl.yaw, c0.yaw - OG_PAD_LOOK, 1e-5) && cl.y == c0.y && cl.x == c0.x, "look: yaw %g (want %g)",
			      cl.yaw, c0.yaw - OG_PAD_LOOK);
			s.pad.look = 0;
			s.pad.mist = 1;
			s.pad.bloom = 1;
			og_frame(&s, 480, 270, &u1, &fc);
			CHECK(u1.fog[0] <= fminf(u0.fog[0], OG_PAD_FOG0) + 1e-4f && u1.fog[1] <= fminf(u0.fog[1], OG_PAD_FOG1) + 1e-4f,
			      "mist: fog %g %g (bank %g %g)", u1.fog[0], u1.fog[1], OG_PAD_FOG0, OG_PAD_FOG1);
			CHECK(near(u1.ray, u0.ray + 1, 1e-5), "bloom: ray %g (want %g)", u1.ray, u0.ray + 1);
		}
	CHECK(lowered * 2 > lower_tries, "steer down lowered the camera at only %d of %d spots", lowered, lower_tries);
	printf("pad_hooks: steer down lowered the camera at %d of %d spots over the floor\n", lowered, lower_tries);
	/* the drive: at rest, the same as no pad (bit for bit) */
	const float dt = 1.0f / 60;
	og_wstate a, b;
	og_world_init(&a, 1);
	og_world_init(&b, 1);
	for (int i = 0; i < 600; i++) {
		float push = (i / 40) % 2 ? 1.0f : 0.2f, fl = (i % 30) == 0;
		og_world_drive(&a, dt, push, fl, 0.5f, 0.7f, (i / 200) % 2);
		b.pad = (og_pad_out){0, 0, 0, 1, 0, 0, 0, 0};
		og_world_drive(&b, dt, push, fl, 0.5f, 0.7f, (i / 200) % 2);
	}
	CHECK(!memcmp(&a, &b, sizeof(a)), "the drive with the pad at rest differs from no pad");
	/* speed bend: the rate goes to BASE x 2.5 (Speed 1, silence) */
	og_world_init(&a, 1);
	a.pad.speed_mul = 2.5f;
	for (int i = 0; i < 600; i++)
		og_world_drive(&a, dt, 0, 0, 0, 0, 0);
	CHECK(near(a.rate, OG_BASE * 2.5, 1e-3), "speed bend rate %g (want %g)", a.rate, OG_BASE * 2.5);
	/* surge without music: push term = surge (1 + 1.5); clamp at 7.5 x BASE with Speed 3 x 2.5 */
	og_world_init(&a, 1);
	a.pad.surge = 1;
	for (int i = 0; i < 900; i++)
		og_world_drive(&a, dt, 0, 0, 0, 0, 1);
	CHECK(near(a.rate, OG_BASE * 2.5, 1e-3), "surge (music 0, Hold) rate %g (want %g)", a.rate, OG_BASE * 2.5);
	og_world_init(&a, 1);
	a.speed = 3;
	a.pad.speed_mul = 2.5f;
	a.pad.surge = 1;
	double worst = 0;
	float prev = 0;
	for (int i = 0; i < 1200; i++) {
		og_world_drive(&a, dt, 0, 0, 0, 0, 0);
		if (i) {
			double r = fabs(a.rate - prev) / prev;
			worst = r > worst ? r : worst;
		}
		prev = a.rate;
	}
	CHECK(near(a.rate, OG_BASE * OG_PAD_RATE_MAX, 1e-3), "clamped rate %g (want %g)", a.rate, OG_BASE * OG_PAD_RATE_MAX);
	CHECK(worst <= 0.05, "bend + surge: worst per-step rate change %.4f", worst);
	/* slow bend at Speed 0.25: >= 0.1 x setting */
	og_world_init(&a, 1);
	a.speed = 0.25f;
	a.pad.speed_mul = 0.25f;
	for (int i = 0; i < 900; i++)
		og_world_drive(&a, dt, 0, 0, 0, 0, 0);
	CHECK(a.rate >= OG_PAD_RATE_MIN * OG_BASE * 0.25 - 1e-4 && near(a.rate, OG_BASE * 0.25 * 0.25, 1e-3),
	      "slow bend rate %g", a.rate);
	/* pad flash lifts the light with music 0 */
	og_world_init(&a, 1);
	a.pad.flash = 1;
	og_world_drive(&a, dt, 0, 0, 0, 0, 0);
	og_world_drive(&a, dt, 0, 0, 0, 0, 0);
	CHECK(a.lift > 0.3f, "pad flash: lift %g", a.lift);
}

/* the clear corridor, flown: in every place, the controller held at each steer extreme (left, right, up-left,
 * up-right, down-left, down-right; and left / right at the fastest rate, speed bend up + surge) for 40 s of flight
 * through og_pad and og_world_drive, as the plugin does. Every frame the camera, and four points 0.15 u around it,
 * must be outside every shape the shader draws on the slices just ahead (tests/og_shapes.h, the mirror of trees(),
 * redwoods() and sunflowers()), and the steer must move the camera by no more than a glide per frame. Also: the
 * corridor opens where nothing grows (full steer reaches 2.5 / 3 there) and steer still steers in the forests. */
typedef struct {
	int hits, frames;
	double max_dx, max_dy, mean_lat, mean_up;
	int hit_what, hit_frame;
	double max_acc;   /* the largest change of the per-frame vertical step (an eased curve has no corner) */
	int under;        /* frames with the camera under og_pad_floor at its own x (full stick: never) */
} cor_run;
static cor_run fly_extreme(int place, float sx, float sy, int fast, double z0, double secs)
{
	cor_run r = {0, 0, 0, 0, 0, 0, -1, -1, 0, 0};
	const float dt = 1.0f / 60;
	og_wstate s;
	og_world_init(&s, 1);
	s.place = s.placeB = place;
	s.camZ = z0;
	og_pad p;
	og_pad_init(&p);
	og_pad_in in = {sx, sy, 0, fast ? 1.0f : 0.0f, fast ? 1.0f : 0.0f, 0};
	og_pad_set(&p, &in);
	shp_ctx G;
	memset(&G, 0, sizeof(G));
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	og_world_params(&s, pa, pb);
	memcpy(G.P, pa, sizeof(G.P));
	G.seedx = (float)(1 + place * 7919);
	G.px = 0.002f;
	og_frame_uniforms u;
	og_cam fc;
	og_frame(&s, 480, 270, &u, &fc);
	memcpy(G.sea, u.sea, sizeof(G.sea));
	float px = 0, py = 0, pvy = 0;
	int n = (int)(secs * 60);
	for (int f = 0; f < n; f++) {
		og_pad_out o;
		og_pad_step(&p, dt, &o);
		s.pad = o;
		og_world_drive(&s, dt, 0, 0, 0, 0, 0);
		og_cam c0, c;
		{
			og_wstate rest = s;
			rest.pad = (og_pad_out){0, 0, 0, 1, 0, 0, 0, 0};
			c0 = og_camera(&rest, pa, pb);
		}
		c = og_camera(&s, pa, pb);
		G.T = (float)s.T;
		G.sway = s.sway;
		float ox = c.x - c0.x, oy = c.y - c0.y;
		if (f > 60) { /* the first second is the stick's own ease (og_pad, tested there and by the host's pad_jump) */
			r.max_dx = fmax(r.max_dx, fabsf(ox - px));
			r.max_dy = fmax(r.max_dy, fabsf(oy - py));
			if (f > 61)
				r.max_acc = fmax(r.max_acc, fabsf((oy - py) - pvy));
		}
		pvy = oy - py;
		px = ox;
		py = oy;
		if (f < 60)
			continue;
		r.frames++;
		if (c.y < og_pad_floor(&s, c.x, c.z, pa, pb) - 1e-4f)
			r.under++;
		r.mean_lat += fabsf(ox);
		r.mean_up += oy;
		static const float RX[5] = {0, .15f, -.15f, 0, 0}, RY[5] = {0, 0, 0, .15f, -.15f};
		int z0i = (int)floor(c.z / 0.3) + 1, hit = 0, what = -1;
		for (int zi = z0i; zi * 0.3 <= c.z + 0.7 && !hit; zi++)
			for (int k = 0; k < 5 && !hit; k++)
				/* the rest camera inside the same shape is the shader's own flight (a crown over the path):
				 * only what the steer does counts */
				hit = shp_solid(&G, c.x + RX[k], c.y + RY[k], zi, &what) && !shp_solid(&G, c0.x + RX[k], c0.y + RY[k], zi, NULL);
		if (hit) {
			if (r.hits == 0) {
				r.hit_what = what;
				r.hit_frame = f;
			}
			r.hits++;
		}
	}
	if (r.frames) {
		r.mean_lat /= r.frames;
		r.mean_up /= r.frames;
	}
	return r;
}

/* the outline tables bound fresh shapes: trees of every species and size (seeds the tables were not measured on),
 * in both seasons, and sunflowers; every point inside a shape is within the table's reach at its height */
static void pad_reach_tables(void)
{
	shp_ctx G;
	memset(&G, 0, sizeof(G));
	G.px = 0.002f;
	G.sway = 1;
	int over = 0, checked = 0;
	double worst = -9;
	for (int sp = 0; sp < 7; sp++)
		for (int season = 0; season < 2; season++) {
			int kind = sp == 6 ? 0 : sp;
			G.P[8][3] = sp == 6 ? 1.0f : 0.0f; /* oak with fungus brackets */
			G.sea[2] = (float)season;
			uint32_t rs = 0xabc123u + (uint32_t)(sp * 977 + season * 31);
			for (int n = 0; n < 150; n++) {
				rs = shp_hu(rs + 0x9e3779b9u);
				uint32_t sd = rs;
				float sc = .75f + .55f * shp_rk(sd, 3);
				G.T = shp_rk(sd, 99) * 500.0f;
				for (float ly = -0.1f; ly <= 8.0f; ly += 0.1f) {
					float reach = og_pad_reach(kind, sp == 6, sc, ly);
					for (float lx = reach + 0.01f; lx <= 2.25f; lx += 0.02f)
						for (int sg = -1; sg <= 1; sg += 2) {
							float x = sg * lx;
							int in = shp_head(&G, kind, x, ly, sc, sd);
							if (!in)
								in = kind == 0 ? shp_oak(&G, x, ly, sc, sd)
								     : kind == 1 ? shp_birch(&G, x, ly, sc, sd)
								     : kind == 2 ? shp_pine(&G, x, ly, sc, sd)
								     : kind == 3 ? shp_cypress(&G, x, ly, sc, sd)
								     : kind == 4 ? shp_liveoak(&G, x, ly, sc, sd)
										 : shp_cedar(&G, x, ly, sc, sd);
							checked++;
							if (in) {
								over++;
								worst = fmax(worst, lx - reach);
							}
						}
				}
			}
		}
	CHECK(over == 0, "trees: %d of %d points outside the tables' reach are inside a shape (worst %.3f u past it)", over,
	      checked, worst);
	printf("pad_reach_tables: %d tree points past the tables' reach checked, %d inside a shape\n", checked, over);
}

/* the falls' cliffs (3.4 u over 0.7 u sideways, ramping in over 8 u of flight): with the stick held sideways the
 * ground floor must lift the camera on an eased curve, early enough that it is never under the floor, at Speed 1
 * (<= 0.03 u per frame) and at the fastest rate (speed bend up + surge, ~10 u/s) */
static void pad_falls_lift(void)
{
	static const float EX[6][3] = {{-1, 0, 0}, {1, 0, 0}, {-.7071f, -.7071f, 0}, {.7071f, -.7071f, 0}, {-1, 0, 1}, {1, 0, 1}};
	static const char *EN[6] = {"left", "right", "down-left", "down-right", "fast left", "fast right"};
	int pl = og_place_find("falls");
	for (int e = 0; e < 6; e++)
		for (int k = 0; k < 3; k++) {
			/* each flight starts 30 u before a falls (one every 110 u, centred on 55 + 110 n) */
			double z0 = 110.0 * (3 + 7 * k + e) + 25;
			cor_run r = fly_extreme(pl, EX[e][0], EX[e][1], (int)EX[e][2], z0, EX[e][2] ? 30 : 40);
			printf("pad_falls_lift %-10s z0 %6.0f: worst step %.3f u/frame (sideways %.3f), worst change of step %.4f, "
			       "%d frames under the floor\n", EN[e], z0, r.max_dy, r.max_dx, r.max_acc, r.under);
			/* the lift's speed: OG_PAD_LIFT_V (0.03 u per frame) at Speed 1, x sqrt(rate / Speed 1's) at the
			 * fastest (~0.075). Its change per frame, where only the floor moves the camera (the stick straight
			 * sideways; a down corner also meets the corridor's reach down, tested in pad_corridor): at most a
			 * full reversal of that speed through its ease (2 vmax (1 - exp(-dt / OG_PAD_LIFT_VTAU)) dt:
			 * 0.0113 at Speed 1, ~0.03 at the fastest) */
			int side = EX[e][1] == 0;
			double my = EX[e][2] ? 0.08 : 0.032, ma = EX[e][2] ? 0.032 : 0.012;
			CHECK(r.max_dy <= my, "falls %s: the floor lifted the camera %.3f u in one frame (want <= %.3f)", EN[e],
			      r.max_dy, my);
			CHECK(!side || r.max_acc <= ma, "falls %s: the lift's step changed by %.4f u/frame in one frame (want <= "
			      "%.3f: an eased curve)", EN[e], r.max_acc, ma);
			CHECK(r.under == 0, "falls %s: the camera was under the floor on %d frames", EN[e], r.under);
			CHECK(r.hits == 0, "falls %s: the camera entered a shape on %d frames", EN[e], r.hits);
		}
}

static void pad_corridor(void)
{
	static const float EX[8][3] = {{-1, 0, 0},           {1, 0, 0},          {-.7071f, .7071f, 0}, {.7071f, .7071f, 0},
				       {-.7071f, -.7071f, 0}, {.7071f, -.7071f, 0}, {-1, 0, 1},            {1, 0, 1}};
	static const char *EN[8] = {"left", "right", "up-left", "up-right", "down-left", "down-right", "fast left", "fast right"};
	static const char *WHAT[8] = {"oak", "birch", "pine", "cypress", "live oak", "cedar", "redwood", "sunflower"};
	const char *only = getenv("OG_COR_ONLY");
	double secs = getenv("OG_COR_SECS") ? atof(getenv("OG_COR_SECS")) : 40.0;
	int total = 0;
	for (int pl = 0; pl < OG_NPLACES; pl++) {
		if (only && strcmp(only, og_place_id(pl)))
			continue;
		printf("pad_corridor %-13s", og_place_id(pl));
		double sum_lr = 0;
		for (int e = 0; e < 8; e++) {
			cor_run r = fly_extreme(pl, EX[e][0], EX[e][1], (int)EX[e][2], 300 + 997.0 * pl + 131.0 * e, secs);
			total += r.hits;
			printf(" %s %.2f%s", EN[e], e >= 2 && e < 6 ? r.mean_lat / .7071 : r.mean_lat, r.hits ? "!" : "");
			if (getenv("OG_COR_DY")) /* the worst step per frame of each flight */
				printf("[dx %.3f dy %.3f]", r.max_dx, r.max_dy);
			CHECK(r.hits == 0, "%s %s: the camera entered a shape on %d of %d frames (first at frame %d: %s)",
			      og_place_id(pl), EN[e], r.hits, r.frames, r.hit_frame,
			      r.hit_what < 0 ? "?" : WHAT[r.hit_what]);
			/* a glide, not a snap: at most 0.12 u sideways and 0.1 u up / down per frame at Speed 1; at the
			 * fastest rate (~10 u/s) 0.2 / 0.1 (the falls' cliffs lift the camera on the floor's eased lift,
			 * pad_falls_lift) */
			double mx = EX[e][2] ? 0.2 : 0.12, my = 0.1;
			CHECK(r.max_dx <= mx && r.max_dy <= my, "%s %s: the camera moved %.3f u sideways / %.3f u up in one frame",
			      og_place_id(pl), EN[e], r.max_dx, r.max_dy);
			if (pl == 12 || pl == 13 || pl == 14) /* desert, dunes, alpine: no trees, sunflowers or redwoods */
				CHECK(r.mean_lat > (e >= 2 && e < 6 ? 2.49 * .7071 : 2.49), "%s %s: full steer %.3f (want 2.5: nothing grows "
				      "in the way)", og_place_id(pl), EN[e], r.mean_lat);
			if (e < 2) {
				sum_lr += r.mean_lat;
				if (pl >= 5 && pl <= 8) /* prairie, meadow, poppy, bluebonnet: a rare tree or none */
					CHECK(r.mean_lat > 1.9, "%s %s: open ground, but steer reaches only %.3f u on average",
					      og_place_id(pl), EN[e], r.mean_lat);
			}
		}
		printf("\n");
		/* forests: the steer is smaller, but it steers (hill country's live oaks and cedars overhang the path
		 * nearly everywhere, so there it is the least) */
		CHECK(sum_lr / 2 > 0.25, "%s: left / right steer reaches only %.3f u on average", og_place_id(pl), sum_lr / 2);
	}
	printf("pad_corridor: %d frames inside a shape\n", total);
	/* into a forest with the stick held: desert (nothing grows: full reach) grows into old growth, mushroom and the
	 * sunflower field, and back out. The corridor narrows before the trees come (a glide, never a snap) and, once
	 * there, the camera is in no shape */
	static const int TO[3] = {0, 17, 15};
	for (int k = 0; k < 3; k++)
		for (int side = -1; side <= 1; side += 2) {
			const float dt = 1.0f / 60;
			og_wstate s;
			og_world_init(&s, 1);
			s.place = s.placeB = 12;
			s.camZ = 5000 + 300 * k;
			og_pad p;
			og_pad_init(&p);
			og_pad_in in = {(float)side, 0, 0, 0, 0, 0};
			og_pad_set(&p, &in);
			shp_ctx G;
			memset(&G, 0, sizeof(G));
			G.px = 0.002f;
			G.seedx = (float)(1 + TO[k] * 7919);
			float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
			double max_dx = 0, prev = 0, start_lat = 0, end_lat = 0;
			int hits = 0, there = 0;
			for (int f = 0; f < 60 * 80; f++) {
				if (f == 120)
					og_world_request_place(&s, TO[k], 0, 6);
				if (f == 60 * 42)
					og_world_request_place(&s, 12, 0, 6);
				og_pad_out o;
				og_pad_step(&p, dt, &o);
				s.pad = o;
				og_world_drive(&s, dt, 0, 0, 0, 0, 0);
				og_journey_tick(&s, dt);
				og_world_params(&s, pa, pb);
				og_wstate rest = s;
				rest.pad = (og_pad_out){0, 0, 0, 1, 0, 0, 0, 0};
				og_cam c0 = og_camera(&rest, pa, pb), c = og_camera(&s, pa, pb);
				double ox = c.x - c0.x;
				if (f > 60)
					max_dx = fmax(max_dx, fabs(ox - prev));
				prev = ox;
				if (f == 110)
					start_lat = fabs(ox);
				if (s.place == TO[k] && !og_world_band_active(&s) && s.placeB == TO[k]) {
					there++;
					end_lat += fabs(ox);
					memcpy(G.P, pa, sizeof(G.P));
					og_frame_uniforms u;
					og_cam fc;
					og_frame(&s, 480, 270, &u, &fc);
					memcpy(G.sea, u.sea, sizeof(G.sea));
					G.T = (float)s.T;
					G.sway = s.sway;
					for (int zi = (int)floor(c.z / 0.3) + 1; zi * 0.3 <= c.z + 0.7; zi++)
						hits += shp_solid(&G, c.x, c.y, zi, NULL) && !shp_solid(&G, c0.x, c0.y, zi, NULL);
				}
			}
			printf("pad_corridor: desert -> %s -> desert, %s held: %.2f u, in %s %.2f u on average (%d frames), worst step "
			       "%.3f u/frame, %d frames in a shape\n",
			       og_place_id(TO[k]), side < 0 ? "left" : "right", start_lat, og_place_id(TO[k]), there ? end_lat / there : 0,
			       there, max_dx, hits);
			CHECK(start_lat > 2.49, "desert: full reach %.3f", start_lat);
			CHECK(there > 600, "the flight never got into %s (%d frames)", og_place_id(TO[k]), there);
			CHECK(max_dx <= 0.12, "desert -> %s: the camera moved %.3f u sideways in one frame", og_place_id(TO[k]), max_dx);
			CHECK(hits == 0, "desert -> %s: the camera entered a shape on %d frames", og_place_id(TO[k]), hits);
			CHECK(fabs(prev) > 2.49, "back in the desert the steer reaches %.3f again", fabs(prev));
		}
}

/* R2 surge through og_pad and the drive (the whole path, one ease): a full press reaches 90 % of the push within
 * 0.3 s, a release falls to 10 % within the spec's 0.3 .. 0.8 s, and the rate never steps over 5 % per 1/60 s */
static void pad_surge_times(void)
{
	const float dt = 1.0f / 60;
	og_pad p;
	og_pad_out o;
	og_wstate s;
	og_pad_init(&p);
	og_world_init(&s, 1);
	for (int i = 0; i < 60; i++) {
		og_pad_step(&p, dt, &o);
		s.pad = o;
		og_world_drive(&s, dt, 0, 0, 0, 0, 0);
	}
	float r0 = s.rate, pr = s.rate, worst = 0;
	og_pad_in full = {0, 0, 0, 0, 1, 0}, rest = {0};
	og_pad_set(&p, &full);
	int a90 = -1, ar90 = -1;
	for (int i = 1; i <= 120; i++) {
		og_pad_step(&p, dt, &o);
		s.pad = o;
		og_world_drive(&s, dt, 0, 0, 0, 0, 0);
		if (a90 < 0 && s.surge_e >= 0.9f)
			a90 = i;
		if (ar90 < 0 && s.rate >= r0 + 0.9f * (r0 * 2.5f - r0))
			ar90 = i;
		worst = fmaxf(worst, fabsf(s.rate - pr) / pr);
		pr = s.rate;
	}
	float top = s.surge_e, rtop = s.rate;
	og_pad_set(&p, &rest);
	int r10 = -1, rr10 = -1;
	for (int i = 1; i <= 240; i++) {
		og_pad_step(&p, dt, &o);
		s.pad = o;
		og_world_drive(&s, dt, 0, 0, 0, 0, 0);
		if (r10 < 0 && s.surge_e <= 0.1f * top)
			r10 = i;
		if (rr10 < 0 && s.rate <= r0 + 0.1f * (rtop - r0))
			rr10 = i;
		worst = fmaxf(worst, fabsf(s.rate - pr) / pr);
		pr = s.rate;
	}
	printf("pad_surge_times: attack 90 %% at %.3f s (rate %.3f s), release to 10 %% at %.3f s (rate %.3f s), worst "
	       "per-step rate change %.4f\n",
	       a90 * dt, ar90 * dt, r10 * dt, rr10 * dt, worst);
	CHECK(top > 0.999f && near(rtop, r0 * 2.5f, 1e-3 * r0), "full surge: push %g, rate %g (want 1, %g)", top, rtop,
	      r0 * 2.5f);
	CHECK(a90 > 0 && a90 * dt <= 0.3f + 1e-4f, "surge attack: 90 %% at %.3f s (want <= 0.3)", a90 * dt);
	CHECK(r10 > 0 && r10 * dt >= 0.3f - 1e-4f && r10 * dt <= 0.8f + 1e-4f, "surge release: 10 %% at %.3f s (want 0.3 .. 0.8)",
	      r10 * dt);
	CHECK(worst <= 0.05f, "surge: worst per-step rate change %.4f (bound 0.05)", worst);
	CHECK(s.surge_e == 0.0f, "surge rests at exactly 0 (%g)", s.surge_e);
}

/* SELECT's random place: never a or b, every other place reachable, about uniform */
static void place_random(void)
{
	static const int AB[][2] = {{3, -1}, {3, 3}, {3, 7}, {0, 17}, {-1, -1}, {17, 99}};
	for (size_t k = 0; k < sizeof(AB) / sizeof(AB[0]); k++) {
		unsigned rng = 12345;
		int count[OG_NPLACES] = {0};
		for (int i = 0; i < 17000; i++) {
			int p = og_place_random(&rng, AB[k][0], AB[k][1]);
			CHECK(p >= 0 && p < OG_NPLACES && p != AB[k][0] && p != AB[k][1], "random place %d (not %d / %d)", p, AB[k][0],
			      AB[k][1]);
			if (p >= 0 && p < OG_NPLACES)
				count[p]++;
		}
		int n = 0, lo = 1 << 30, hi = 0;
		for (int i = 0; i < OG_NPLACES; i++)
			if (i != AB[k][0] && i != AB[k][1]) {
				n++;
				lo = count[i] < lo ? count[i] : lo;
				hi = count[i] > hi ? count[i] : hi;
			}
		CHECK(lo > 17000 / n * 0.8 && hi < 17000 / n * 1.2, "random place over %d places: %d .. %d picks", n, lo, hi);
	}
	unsigned z = 0;
	int p = og_place_random(&z, -1, -1);
	CHECK(z != 0 && p >= 0 && p < OG_NPLACES, "a zero rng state still moves (%u)", z);
	printf("place_random: done\n");
}

int main(void)
{
	if (!load_fixture())
		return 1;
	path_matches();
	center_y_matches();
	camera_matches();
	palette_matches();
	time_blend_matches();
	particles_match();
	frame_matches();
	ids_roundtrip();
	band_spam();
	band_ease();
	band_lead_rate();
	journey_runs();
	drift_continuity();
	band_no_jolt();
	particles_crossfade();
	particles_night_fade();
	journey_off_target();
	migrate_look();
	audio_mapping();
	pad_hooks();
	place_random();
	pad_surge_times();
	pad_reach_tables();
	pad_falls_lift();
	pad_corridor();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("world: all passed\n");
	return 0;
}
