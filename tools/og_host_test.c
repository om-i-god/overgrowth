/* og_host_test — loads overgrowth.plugin into the real libobs (throwaway config, 1280x720 canvas; OpenGL on
 * macOS, D3D11 on Windows) and checks the source frame by frame. Windows: set OBS_ROOT to the OBS folder (the
 * one holding bin/ and data/), OG_DATA to the plugin's data dir, and run it from OBS's bin/64bit. Skeleton from Recur's tools/recur_host_test.c.
 *
 *   og_host_test <overgrowth.plugin|dll> <out_dir> [case[,case...]]
 *
 * Prints `PASS <case>` or `FAIL <case>: why` per case and exits non-zero on any FAIL. Every source runs
 * with OG_FIXED_DT=0.0166667 (one fixed step per OBS tick; `drift` uses 0.1) and OG_SEED=1 (a reproducible
 * Journey). The harness waits for each OBS tick before it draws, so consecutive frames are consecutive steps.
 * OG_NO_BUDGET=1 skips `budget` (FAIL when a place's Draw is over DRAW_BUDGET_MS at 480x270; not in ctest's `host`). `compile`, `parity`, `looks`, `sweep`
 * and `steady` run only when named. Snaps (.ppm) go to <out_dir> (tools/contact.sh tiles the places). */
#include <obs.h>
#include <obs-module.h>
#include <graphics/graphics.h>
#include <util/platform.h>
#include <util/threading.h>
#include <util/bmem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include "core/og_world.h"
#include "obs/og_pixel.h"
#include "obs/og_migrate.h"

#define OBS_APP "/Applications/OBS.app/Contents"
#define CANVAS_W 1280
#define CANVAS_H 720
#define HOST_BASE_ALLOCS 2 /* bmem allocations libobs itself leaves after obs_shutdown in this harness */
#define FIXED_DT "0.0166667"
#define OG_SEED_VALUE "1" /* seeds the source's auto-cycle generator: long_run is reproducible */
/* no jolt: during a change, the largest consecutive-frame diff stays within this factor of the largest
 * steady step (no audio, no change, same clock) of the places involved */
#define STEP_FACTOR 1.25
/* a healthy frame: mean luma in [LUMA_LO, LUMA_HI] and at least MIN_COLOURS distinct quantised colours */
#define LUMA_LO 0.12
#define LUMA_HI 0.85
#define MIN_COLOURS 8
#define DRAW_BUDGET_MS 7.5 /* GPU, Draw at 480x270: `budget` fails above it (worst ~5.5 ms on the show Mac) */
#define COMPILE_BUDGET_MS 180000.0 /* pixel.effect's one-time first-load compile (fxc on D3D11, CI's WARP) */

static const char *out_dir;
static char data_dir[1024]; /* the plugin's data dir (effects/ lives here) */
static int compile_failed;
static char last_fail[4096];
static int fails;
static double first_load_ms; /* the slowest "[overgrowth] compiled pixel.effect in <ms> ms" so far (any source) */
static obs_module_t *og_mod;  /* the plugin (the gamepad case looks up its reader's start / stop) */
static volatile long pad_steps_aside; /* "[overgrowth] controller: <owner> owns the pad" lines logged */

static void log_handler(int lvl, const char *fmt, va_list args, void *p)
{
	(void)p;
	char buf[8192];
	vsnprintf(buf, sizeof(buf), fmt, args);
	if (strstr(buf, "[overgrowth] compile failed")) {
		compile_failed = 1;
		snprintf(last_fail, sizeof(last_fail), "%s", buf);
	}
	if (strstr(buf, "[overgrowth] controller: ") && strstr(buf, " owns the pad"))
		os_atomic_inc_long(&pad_steps_aside);
	const char *cm = strstr(buf, "[overgrowth] compiled pixel.effect in ");
	if (cm) {
		double ms = atof(cm + strlen("[overgrowth] compiled pixel.effect in "));
		first_load_ms = ms > first_load_ms ? ms : first_load_ms;
	}
	/* effect compile times ("[overgrowth] compiled") and the adapter: the first-load stall on each backend */
	if (lvl <= LOG_WARNING || getenv("OG_VERBOSE") || strstr(buf, "[overgrowth] compiled ") ||
	    strstr(buf, "Microsoft Basic Render Driver"))
		printf("%s\n", buf);
}

/* ------------------------------------------------------------------------------------------ UI thread */

/* The harness's UI thread is main: a task queued from another thread (the source's look writeback)
 * waits here and runs between frames, like OBS's Qt handler. */
typedef struct {
	obs_task_t task;
	void *param;
} ui_task;
static pthread_mutex_t ui_mutex;
static ui_task ui_q[4096];
static int ui_n;
static pthread_t ui_thread;

static void ui_handler(obs_task_t task, void *param, bool wait)
{
	if (wait || pthread_equal(pthread_self(), ui_thread)) {
		task(param);
		return;
	}
	pthread_mutex_lock(&ui_mutex);
	if (ui_n < (int)(sizeof(ui_q) / sizeof(ui_q[0])))
		ui_q[ui_n++] = (ui_task){task, param};
	else
		printf("UI task queue full; task dropped\n");
	pthread_mutex_unlock(&ui_mutex);
}

static void ui_drain(void)
{
	for (;;) {
		ui_task t[64];
		pthread_mutex_lock(&ui_mutex);
		int n = ui_n < 64 ? ui_n : 64;
		memcpy(t, ui_q, sizeof(ui_task) * (size_t)n);
		memmove(ui_q, ui_q + n, sizeof(ui_task) * (size_t)(ui_n - n));
		ui_n -= n;
		pthread_mutex_unlock(&ui_mutex);
		if (!n)
			return;
		for (int i = 0; i < n; i++)
			t[i].task(t[i].param);
	}
}

/* ------------------------------------------------------------------------------------------ frames */

typedef struct {
	int w, h;
	uint8_t *rgb; /* w*h*3, NULL when not read back */
	int nan;      /* float readback only: NaN/Inf pixels */
} frame;

static void frame_free(frame *f)
{
	free(f->rgb);
	f->rgb = NULL;
}

/* Draws the source once at its own size into a fresh target. keep: read it back (8-bit, or 32-bit float
 * with `fp`, counting NaN/Inf). ms: wall time of the draw plus the readback map (CPU + GPU flush). */
static frame render_ex(obs_source_t *s, int keep, int fp, double *ms)
{
	frame fr = {0};
	fr.w = (int)obs_source_get_width(s);
	fr.h = (int)obs_source_get_height(s);
	if (fr.w <= 0 || fr.h <= 0)
		return fr;
	enum gs_color_format fmt = fp ? GS_RGBA32F : GS_RGBA;
	obs_enter_graphics();
	gs_texrender_t *tr = gs_texrender_create(fmt, GS_ZS_NONE);
	gs_stagesurf_t *stage = keep ? gs_stagesurface_create(fr.w, fr.h, fmt) : NULL;
	uint64_t t0 = os_gettime_ns();
	if (gs_texrender_begin(tr, fr.w, fr.h)) {
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, (float)fr.w, 0, (float)fr.h, -100, 100);
		obs_source_video_render(s);
		gs_texrender_end(tr);
		if (stage) {
			uint8_t *data;
			uint32_t ls;
			gs_stage_texture(stage, gs_texrender_get_texture(tr));
			if (gs_stagesurface_map(stage, &data, &ls)) {
				if (ms)
					*ms = (double)(os_gettime_ns() - t0) / 1e6;
				fr.rgb = malloc((size_t)fr.w * fr.h * 3);
				for (int y = 0; y < fr.h; y++)
					for (int x = 0; x < fr.w; x++) {
						uint8_t *o = fr.rgb + ((size_t)y * fr.w + x) * 3;
						if (fp) {
							float *px = (float *)(data + (size_t)y * ls) + x * 4;
							for (int k = 0; k < 3; k++) {
								float v = px[k];
								if (!isfinite(v)) {
									fr.nan++;
									v = 0.0f;
								}
								v = v < 0 ? 0 : v > 1 ? 1 : v;
								o[k] = (uint8_t)lrintf(v * 255.0f);
							}
						} else {
							uint8_t *px = data + (size_t)y * ls + x * 4;
							o[0] = px[0];
							o[1] = px[1];
							o[2] = px[2];
						}
					}
				gs_stagesurface_unmap(stage);
			}
		} else if (ms) {
			gs_flush();
			*ms = (double)(os_gettime_ns() - t0) / 1e6;
		}
	}
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(tr);
	obs_leave_graphics();
	return fr;
}

static frame render(obs_source_t *s, int keep)
{
	return render_ex(s, keep, 0, NULL);
}

static void write_ppm(const frame *f, const char *name)
{
	if (!f->rgb)
		return;
	char path[1200];
	snprintf(path, sizeof(path), "%s/%s.ppm", out_dir, name);
	FILE *fp = fopen(path, "wb");
	if (!fp)
		return;
	fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
	fwrite(f->rgb, 1, (size_t)f->w * f->h * 3, fp);
	fclose(fp);
}

static double luma_stats(const frame *f, double *sd)
{
	double s = 0, s2 = 0;
	size_t n = (size_t)f->w * f->h;
	for (size_t i = 0; i < n; i++) {
		const uint8_t *p = f->rgb + i * 3;
		double l = (0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]) / 255.0;
		s += l;
		s2 += l * l;
	}
	double m = s / (double)n;
	if (sd)
		*sd = sqrt(fmax(s2 / (double)n - m * m, 0.0));
	return m;
}

/* mean abs difference of the RGB channels, 0..1; -1 when the frames cannot be compared */
static double frame_diff(const frame *a, const frame *b)
{
	if (!a->rgb || !b->rgb || a->w != b->w || a->h != b->h)
		return -1.0;
	long long d = 0;
	size_t n = (size_t)a->w * a->h * 3;
	for (size_t i = 0; i < n; i++)
		d += abs((int)a->rgb[i] - (int)b->rgb[i]);
	return (double)d / ((double)n * 255.0);
}

/* the worst tile: the frame split into an 8 x 8 grid, the largest per-tile mean absolute difference (0..1).
 * A local one-frame jump (a few trees turning bare at once) shows here when the whole-frame mean hides it. */
#define TILES 8
static double tile_max_diff(const frame *a, const frame *b)
{
	if (!a->rgb || !b->rgb || a->w != b->w || a->h != b->h)
		return -1.0;
	double worst = 0;
	for (int ty = 0; ty < TILES; ty++)
		for (int tx = 0; tx < TILES; tx++) {
			int x0 = a->w * tx / TILES, x1 = a->w * (tx + 1) / TILES;
			int y0 = a->h * ty / TILES, y1 = a->h * (ty + 1) / TILES;
			long long d = 0;
			for (int y = y0; y < y1; y++) {
				const uint8_t *pa = a->rgb + ((size_t)y * a->w + x0) * 3, *pb = b->rgb + ((size_t)y * b->w + x0) * 3;
				for (int i = 0; i < (x1 - x0) * 3; i++)
					d += abs((int)pa[i] - (int)pb[i]);
			}
			double m = (double)d / ((double)(x1 - x0) * (y1 - y0) * 3 * 255.0);
			worst = m > worst ? m : worst;
		}
	return worst;
}

/* ------------------------------------------------------------------------------------------ ticks */

/* The tick gate: OBS's video thread parks in a tick callback (called before it ticks the sources) until
 * the harness lets one tick through. So every frame the harness draws is exactly one source step after the
 * last, however slow a frame is, and nothing ticks while the harness draws or reads back. */
static os_sem_t *gate_arrived, *gate_permit;
static volatile long gate_on;
static long ticks_total;

static void gate_cb(void *param, float seconds)
{
	(void)param;
	(void)seconds;
	if (!os_atomic_load_long(&gate_on))
		return;
	os_sem_post(gate_arrived); /* the previous loop's source ticks are done */
	os_sem_wait(gate_permit);
}

static void gate_start(void)
{
	os_sem_init(&gate_arrived, 0);
	os_sem_init(&gate_permit, 0);
	os_atomic_set_long(&gate_on, 1);
	obs_add_tick_callback(gate_cb, NULL);
	os_sem_wait(gate_arrived); /* parked */
}

static void gate_stop(void)
{
	os_atomic_set_long(&gate_on, 0);
	os_sem_post(gate_permit);
	obs_remove_tick_callback(gate_cb, NULL);
}

/* lets exactly one tick through and waits until every source has ticked, then runs queued UI tasks */
static int wait_tick(void)
{
	ui_drain();
	os_sem_post(gate_permit);
	os_sem_wait(gate_arrived);
	ticks_total++;
	ui_drain();
	return 1;
}

/* one tick, then one draw: returns the frame (read back when keep) and the ticks it advanced */
static frame step(obs_source_t *s, int keep, int *nticks)
{
	int n = wait_tick();
	if (nticks)
		*nticks = n;
	return render(s, keep);
}

/* runs n ticks, drawing each; returns the last frame read back */
static frame run_frames(obs_source_t *s, int n)
{
	frame last = {0};
	for (int i = 0; i < n; i++) {
		frame_free(&last);
		last = step(s, i == n - 1, NULL);
	}
	return last;
}

/* ------------------------------------------------------------------------------------------ source */

static const char *place_id(int i)
{
	return og_place_id(i);
}

static obs_source_t *make_source(const char *name, const char *place, obs_data_t *extra)
{
	obs_data_t *st = obs_data_create();
	obs_data_set_string(st, "audio_source", ""); /* no audio unless a case feeds it */
	obs_data_set_string(st, "resolution", "720p"); /* the harness canvas (the default is 1080p; `resize`) */
	obs_data_set_string(st, "place", place);
	if (extra)
		obs_data_apply(st, extra);
	obs_source_t *s = obs_source_create("overgrowth_source", name, st, NULL);
	obs_data_release(st);
	return s;
}

static void set_str(obs_source_t *s, const char *k, const char *v)
{
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, k, v);
	obs_source_update(s, d);
	obs_data_release(d);
}

/* og_state, parsed */
typedef struct og_state {
	int place, placeB, band_active, pending, journey, season, weather, frozen, w, h, iw, ih, nbf, nb, nf;
	double band0, band1, time, camZ, T, speed_eff, lift, glide, covw;
} og_state;

static double json_num(const char *j, const char *key, double dflt)
{
	char pat[64];
	snprintf(pat, sizeof(pat), "\"%s\":", key);
	const char *p = j ? strstr(j, pat) : NULL;
	if (!p)
		return dflt;
	p += strlen(pat);
	if (*p == '[')
		p++;
	return strtod(p, NULL);
}

static og_state get_state(obs_source_t *s)
{
	og_state r;
	memset(&r, 0, sizeof(r));
	r.place = r.placeB = r.pending = -1;
	calldata_t cd = {0};
	proc_handler_call(obs_source_get_proc_handler(s), "og_state", &cd);
	const char *j = calldata_string(&cd, "json");
	if (j) {
		r.place = (int)json_num(j, "place", -1);
		r.placeB = (int)json_num(j, "placeB", -1);
		r.band0 = json_num(j, "band", 0);
		const char *b = strstr(j, "\"band\":[");
		r.band1 = b && strchr(b, ',') ? strtod(strchr(b, ',') + 1, NULL) : 0;
		r.band_active = (int)json_num(j, "band_active", 0);
		r.pending = (int)json_num(j, "pending", -1);
		r.journey = (int)json_num(j, "journey", 0);
		r.time = json_num(j, "time", -1);
		r.season = (int)json_num(j, "season", -1);
		r.weather = (int)json_num(j, "weather", -1);
		r.camZ = json_num(j, "camZ", 0);
		r.T = json_num(j, "T", 0);
		r.speed_eff = json_num(j, "speed_eff", 0);
		r.lift = json_num(j, "lift", 0);
		r.frozen = (int)json_num(j, "frozen", 0);
		r.w = (int)json_num(j, "w", 0);
		r.h = (int)json_num(j, "h", 0);
		r.iw = (int)json_num(j, "iw", 0);
		r.ih = (int)json_num(j, "ih", 0);
		r.nbf = (int)json_num(j, "nbf", -1);
		r.nb = (int)json_num(j, "nb", -1);
		r.nf = (int)json_num(j, "nf", -1);
		r.glide = json_num(j, "glide", -1);
		r.covw = json_num(j, "covw", -1);
	}
	calldata_free(&cd);
	return r;
}

static void feed(obs_source_t *s, const char *pattern)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "pattern", pattern);
	proc_handler_call(obs_source_get_proc_handler(s), "og_feed", &cd);
	calldata_free(&cd);
}

/* og_view(json), applied at the next tick */
static void view(obs_source_t *s, const char *fmt, ...)
{
	char j[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(j, sizeof(j), fmt, ap);
	va_end(ap);
	calldata_t cd = {0};
	calldata_set_string(&cd, "json", j);
	proc_handler_call(obs_source_get_proc_handler(s), "og_view", &cd);
	calldata_free(&cd);
}

/* one frozen frame of place/time/season/weather at T = t (og_view, as the reference's setView) */
static frame view_frame(obs_source_t *s, int place, double time, int season, int weather, double t)
{
	view(s, "{\"place\":%d,\"time\":%.4f,\"season\":%d,\"weather\":%d,\"t\":%.4f,\"frozen\":1}", place, time, season,
	     weather, t);
	return step(s, 1, NULL);
}

/* OG_DIFF_LOG=<min>: prints every consecutive-frame diff at or above <min> */
static void diff_log(const char *tag, int n, double d, obs_source_t *s, const frame *a, const frame *b)
{
	const char *e = getenv("OG_DIFF_LOG");
	if (!e || !*e || d < atof(e))
		return;
	og_state st = get_state(s);
	printf("    %s frame %d diff %.4f place %d->%d band %.1f..%.1f camZ %.2f luma %.4f -> %.4f\n", tag, n, d, st.place,
	       st.placeB, st.band0, st.band1, st.camZ, a->rgb ? luma_stats(a, NULL) : -1.0,
	       b->rgb ? luma_stats(b, NULL) : -1.0);
}

static int cmp_dbl(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

static double median(double *v, int n)
{
	if (n <= 0)
		return 0.0;
	qsort(v, (size_t)n, sizeof(double), cmp_dbl);
	return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

#define FAILF(c, ...)                   \
	do {                            \
		printf("FAIL %s: ", c); \
		printf(__VA_ARGS__);    \
		printf("\n");           \
		fails++;                \
		goto out;               \
	} while (0)

/* distinct colours: 4-bit-per-channel bins holding at least 0.1 % of the pixels (dither specks don't count) */
static int colour_count(const frame *f)
{
	static int bins[4096];
	memset(bins, 0, sizeof(bins));
	size_t n = (size_t)f->w * f->h;
	for (size_t i = 0; i < n; i++) {
		const uint8_t *p = f->rgb + i * 3;
		bins[((p[0] >> 4) << 8) | ((p[1] >> 4) << 4) | (p[2] >> 4)]++;
	}
	int c = 0;
	for (int i = 0; i < 4096; i++)
		c += bins[i] * 1000 >= (int)n;
	return c;
}

/* a healthy frame: mean luma 0.12..0.85 and at least MIN_COLOURS distinct quantised colours */
static int frame_ok(const frame *f, double *m, int *ncol)
{
	*m = luma_stats(f, NULL);
	*ncol = colour_count(f);
	return *m >= LUMA_LO && *m <= LUMA_HI && *ncol >= MIN_COLOURS;
}

static void og_setenv(const char *k, const char *v)
{
#ifdef _WIN32
	_putenv_s(k, v);
#else
	setenv(k, v, 1);
#endif
}

/* ------------------------------------------------------------------------------------------ steady steps */

static double max_step(obs_source_t *s, const char *tag, int warm, int n, frame *last)
{
	double maxd = 0;
	frame prev = {0};
	for (int i = 1; i <= warm + n; i++) {
		frame f = step(s, i >= warm, NULL);
		if (i > warm) {
			double d = frame_diff(&prev, &f);
			diff_log(tag, i, d, s, &prev, &f);
			maxd = d > maxd ? d : maxd;
		}
		frame_free(&prev);
		prev = f;
	}
	if (last)
		*last = prev;
	else
		frame_free(&prev);
	return maxd;
}

/* ------------------------------------------------------------------------------------------ cases */

/* places_render: each place at day / summer / clear, frozen at t = 10 (og_view). Snaps place_<id>.ppm. */
static frame place_frames[OG_NPLACES];
static int places_rendered;

static void case_places_render(void)
{
	const char *c = "places_render";
	obs_source_t *s = make_source("og_places", "old_growth", NULL);
	frame f = run_frames(s, 2);
	frame_free(&f);
	compile_failed = 0;
	int bad = 0;
	char why[512] = "";
	for (int p = 0; p < OG_NPLACES; p++) {
		frame_free(&place_frames[p]);
		place_frames[p] = view_frame(s, p, 1, 1, 0, 10.0);
		og_state st = get_state(s);
		double m;
		int nc;
		if (!place_frames[p].rgb) {
			if (!bad++)
				snprintf(why, sizeof(why), "%s: frame not read back", place_id(p));
			continue;
		}
		int ok = frame_ok(&place_frames[p], &m, &nc) && st.place == p && st.frozen;
		printf("  %-13s luma %.3f colours %3d%s\n", place_id(p), m, nc, ok ? "" : "  <- out of bounds");
		if (!ok && !bad++)
			snprintf(why, sizeof(why), "%s: luma %.3f colours %d place %d (want luma %.2f..%.2f, >= %d colours)",
				 place_id(p), m, nc, st.place, LUMA_LO, LUMA_HI, MIN_COLOURS);
		char nm[64];
		snprintf(nm, sizeof(nm), "place_%s", place_id(p));
		write_ppm(&place_frames[p], nm);
	}
	places_rendered = 1;
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (bad)
		FAILF(c, "%d place(s) out of bounds; first: %s", bad, why);
	printf("PASS %s\n", c);
out:
	obs_source_release(s);
}

/* the frame box-averaged to 64 x 36, 0..1 per channel */
static void downsample64(const frame *f, double out[36][64][3])
{
	memset(out, 0, sizeof(double) * 36 * 64 * 3);
	for (int y = 0; y < f->h; y++)
		for (int x = 0; x < f->w; x++) {
			int bx = x * 64 / f->w, by = y * 36 / f->h;
			const uint8_t *p = f->rgb + ((size_t)y * f->w + x) * 3;
			for (int k = 0; k < 3; k++)
				out[by][bx][k] += p[k];
		}
	double cell = (double)f->w * f->h / (64.0 * 36.0) * 255.0;
	for (int y = 0; y < 36; y++)
		for (int x = 0; x < 64; x++)
			for (int k = 0; k < 3; k++)
				out[y][x][k] /= cell;
}

/* places_distinct: pairwise mean abs diff of the places_render frames, 64x36 box downsamples, > 0.04 */
static void case_places_distinct(void)
{
	const char *c = "places_distinct";
	static double ds[OG_NPLACES][36][64][3];
	for (int p = 0; p < OG_NPLACES; p++) {
		if (!places_rendered || !place_frames[p].rgb)
			FAILF(c, "places_render frames missing");
		downsample64(&place_frames[p], ds[p]);
	}
	double minv = 1;
	int ma = -1, mb = -1, under = 0;
	for (int a = 0; a < OG_NPLACES; a++)
		for (int b = a + 1; b < OG_NPLACES; b++) {
			double d = 0;
			for (int y = 0; y < 36; y++)
				for (int x = 0; x < 64; x++)
					for (int k = 0; k < 3; k++)
						d += fabs(ds[a][y][x][k] - ds[b][y][x][k]);
			d /= 36.0 * 64.0 * 3.0;
			if (d <= 0.04) {
				under++;
				printf("  %s vs %s: %.4f  <- not distinct\n", place_id(a), place_id(b), d);
			}
			if (d < minv) {
				minv = d;
				ma = a;
				mb = b;
			}
		}
	printf("  closest pair %s vs %s: %.4f (want > 0.04 for all %d pairs)\n", place_id(ma), place_id(mb), minv,
	       OG_NPLACES * (OG_NPLACES - 1) / 2);
	if (under)
		FAILF(c, "%d pair(s) at or under 0.04; closest %s vs %s %.4f", under, place_id(ma), place_id(mb), minv);
	printf("PASS %s\n", c);
out:;
}

/* axes: each time, season and weather on old_growth, dunes and bluebonnet (frozen t = 10, the others at the
 * defaults day / summer / clear). Per value: the largest of the three places' diffs against their default frame
 * is > AXES_MAX_DIFF (the value shows), every place's diff is > AXES_MIN_DIFF (it changes something
 * everywhere: petals and spring on dunes are faithfully subtle in the reference, ~0.00004 and ~0.0036), and
 * every frame stays in the luma bounds. Petals (a few one- and two-pixel particles) is judged on the particle set
 * instead: NP > 0 and a set different from clear's on all three places (pixel diffs still printed). */
/* the particle set the source uploads for a view (og_pixel_compute on og_view's state at 480x270): count, pt, pf */
static int view_particles(int place, int weather, double t, float pt[OG_NPART][4], float pf[OG_NPART][4])
{
	static og_pixel_frame fr;
	og_wstate w;
	og_world_init(&w, 1);
	w.place = w.placeB = place;
	w.time = 1.0f;
	w.season = 1;
	w.weather = weather;
	w.T = t;
	w.camZ = 300.0 + t * OG_BASE;
	og_pixel_compute(&w, 480, 270, &fr);
	memcpy(pt, fr.pt, sizeof(fr.pt));
	memcpy(pf, fr.pf, sizeof(fr.pf));
	return fr.np;
}

#define AXES_MAX_DIFF 0.02
#define AXES_MIN_DIFF 0.001
static void case_axes(void)
{
	const char *c = "axes";
	static const int PL[3] = {0, 13, 8};
	obs_source_t *s = make_source("og_axes", "old_growth", NULL);
	frame f = run_frames(s, 2), base[3] = {{0}};
	frame_free(&f);
	int bad = 0;
	char why[512] = "";
	compile_failed = 0;
	for (int k = 0; k < 3; k++) {
		base[k] = view_frame(s, PL[k], 1, 1, 0, 10.0);
		if (!base[k].rgb)
			FAILF(c, "%s default frame not read back", place_id(PL[k]));
	}
	printf("  diff against the default (day / summer / clear) per place; %% = share of pixels changed\n");
	printf("  axis    value     %-22s %-22s %-22s  max\n", place_id(PL[0]), place_id(PL[1]), place_id(PL[2]));
	for (int ax = 0; ax < 3; ax++) {
		int n = ax == 0 ? OG_NTIMES : ax == 1 ? OG_NSEASONS : OG_NWEATHERS;
		int dflt = ax == 0 ? 1 : ax == 1 ? 1 : 0;
		for (int v = 0; v < n; v++) {
			if (v == dflt)
				continue;
			const char *nm = ax == 0 ? og_time_id(v) : ax == 1 ? og_season_id(v) : og_weather_id(v);
			double d[3], m[3], dmax = 0, dmin = 1;
			int nc[3], luma_bad = -1;
			char cells[3][32];
			for (int k = 0; k < 3; k++) {
				int p = PL[k];
				f = view_frame(s, p, ax == 0 ? v : 1, ax == 1 ? v : 1, ax == 2 ? v : 0, 10.0);
				d[k] = frame_diff(&base[k], &f);
				frame_ok(&f, &m[k], &nc[k]);
				if (!(m[k] >= LUMA_LO && m[k] <= LUMA_HI) && luma_bad < 0)
					luma_bad = k;
				size_t np = (size_t)f.w * f.h, nd = 0;
				for (size_t q = 0; q < np && f.rgb; q++)
					nd += memcmp(base[k].rgb + q * 3, f.rgb + q * 3, 3) != 0;
				snprintf(cells[k], sizeof(cells[k]), "%.5f (%5.2f%%) L%.2f", d[k], 100.0 * nd / np, m[k]);
				dmax = d[k] > dmax ? d[k] : dmax;
				dmin = d[k] < dmin ? d[k] : dmin;
				char sn[96];
				snprintf(sn, sizeof(sn), "axes_%s_%s", place_id(p), nm);
				write_ppm(&f, sn);
				frame_free(&f);
			}
			int ok = dmax > AXES_MAX_DIFF && dmin > AXES_MIN_DIFF && luma_bad < 0;
			if (ax == 2 && v == 4) { /* petals: the particle set */
				int pok = 1;
				printf("  petals particle sets (clear -> petals):");
				for (int k = 0; k < 3; k++) {
					static float a_pt[OG_NPART][4], a_pf[OG_NPART][4], b_pt[OG_NPART][4], b_pf[OG_NPART][4];
					int na = view_particles(PL[k], 0, 10.0, a_pt, a_pf);
					int nb = view_particles(PL[k], 4, 10.0, b_pt, b_pf);
					int differ = na != nb || memcmp(a_pt, b_pt, sizeof(float) * 4 * (size_t)na) ||
						     memcmp(a_pf, b_pf, sizeof(float) * 4 * (size_t)na);
					int n3 = 0;
					for (int q = 0; q < nb; q++)
						n3 += (int)(b_pt[q][3] + 0.5f) == 3;
					printf(" %s NP %d -> %d (%d petals)%s", place_id(PL[k]), na, nb, n3, differ ? "" : " SAME");
					pok &= nb > 0 && differ;
				}
				printf("\n");
				ok = pok && luma_bad < 0;
			}
			printf("  %-7s %-8s  %-22s %-22s %-22s  %.4f%s\n", ax == 0 ? "time" : ax == 1 ? "season" : "weather", nm,
			       cells[0], cells[1], cells[2], dmax, ok ? "" : "  <- out of bounds");
			if (!ok && !bad++)
				snprintf(why, sizeof(why),
					 "%s: max diff %.5f (want > %.3f), min diff %.5f (want > %.3f), luma out of bounds on %s",
					 nm, dmax, AXES_MAX_DIFF, dmin, AXES_MIN_DIFF, luma_bad < 0 ? "none" : place_id(PL[luma_bad]));
		}
	}
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (bad)
		FAILF(c, "%d value(s) out of bounds; first: %s", bad, why);
	printf("PASS %s\n", c);
out:
	frame_free(&f);
	for (int k = 0; k < 3; k++)
		frame_free(&base[k]);
	obs_source_release(s);
}

/* Lockstep companions. A steady step depends on where on the path it is measured (meadow's 240-frame windows
 * range 0.0545-0.0586 over 2400 frames; the same place 100 u on can be 25 % busier), so a change is judged
 * against steady sources flown over the same stretch: created with the source under test, before its first
 * tick, so every OBS tick moves them all the same distance (no audio: the same rate). Each tick the harness
 * draws every tracked source and keeps its largest consecutive-frame diff. */
typedef struct track {
	obs_source_t *s;
	const char *tag;
	frame prev;
	double maxd;
	int nmax;
	double maxt; /* the worst tile (tile_max_diff) over the counted frames */
	int ntmax;
	int on; /* diffs count (from the change on) */
} track;

static void track_init(track *t, obs_source_t *s, const char *tag)
{
	memset(t, 0, sizeof(*t));
	t->s = s;
	t->tag = tag;
}

/* draws t's source (after a tick) and folds its diff into the max when counting; returns the diff */
static double track_frame(track *t, int n)
{
	frame f = render(t->s, 1);
	const char *sn = getenv("OG_JUMP_SNAP"); /* writes <tag>_<n>.ppm for frames snap-1 and snap */
	if (sn && *sn && (n == atoi(sn) || n == atoi(sn) - 1)) {
		char nm[96];
		snprintf(nm, sizeof(nm), "%s_%d", t->tag, n);
		write_ppm(&f, nm);
	}
	double d = -1;
	if (t->on && t->prev.rgb) {
		d = frame_diff(&t->prev, &f);
		diff_log(t->tag, n, d, t->s, &t->prev, &f);
		if (d > t->maxd) {
			t->maxd = d;
			t->nmax = n;
		}
		double dt = tile_max_diff(&t->prev, &f);
		if (dt > t->maxt) {
			t->maxt = dt;
			t->ntmax = n;
		}
	}
	frame_free(&t->prev);
	t->prev = f;
	return d;
}

static void track_free(track *t)
{
	frame_free(&t->prev);
	obs_source_release(t->s);
	t->s = NULL;
}

/* growin: Journey off, dunes, then the place setting -> poppy. The band starts OG_BAND_LEAD ahead (eased in over
 * og_band_ease).
 * Over every frame from the request until the band is over (og_state band_active clears, camZ > band1 + 6),
 * the largest consecutive-frame diff stays within STEP_FACTOR x the larger steady step of dunes and poppy,
 * each flown in lockstep over the same frames. Timing, both ways:
 *   traversal: from the frame the camera reaches band0 to the frame it passes band1 <= length/rate + 1 s
 *     (length / (OG_BASE x Speed) = the Grow-in setting);
 *   from the request (lead included): band_active clears within (band1 + 6 - camZ at request) / (OG_BASE x
 *     Speed) + 1 s.
 * Defaults: Grow-in 19 s, Speed 1 (~4000 frames). OG_GROWIN_S / OG_GROWIN_SPEED override them (CI on WARP
 * runs 4 s at Speed 3, ~1200 frames). */
static void case_growin(void)
{
	const char *c = "growin";
	const int A = 13, B = 7; /* dunes -> poppy */
	const double dt = atof(FIXED_DT);
	int grow = getenv("OG_GROWIN_S") ? atoi(getenv("OG_GROWIN_S")) : 19;
	double speed = getenv("OG_GROWIN_SPEED") ? atof(getenv("OG_GROWIN_SPEED")) : 1.0;
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "growin", grow);
	obs_data_set_double(x, "speed", speed);
	track t[3];
	track_init(&t[0], make_source("og_growin", place_id(A), x), "growin");
	track_init(&t[1], make_source("og_growin_a", place_id(A), x), "steady_dunes");
	track_init(&t[2], make_source("og_growin_b", place_id(B), x), "steady_poppy");
	obs_data_release(x);
	for (int n = 1; n <= 60; n++) {
		wait_tick();
		if (n == 60)
			for (int k = 0; k < 3; k++)
				track_frame(&t[k], 0);
	}
	og_state st0 = get_state(t[0].s), st = st0;
	set_str(t[0].s, "place", place_id(B));
	for (int k = 0; k < 3; k++)
		t[k].on = 1;
	double band0 = 0, band1 = 0, z0 = st0.camZ;
	int n_enter = -1, n_through = -1, n_clear = -1, saw_band = 0, n = 0;
	while (++n <= 12000 && n_clear < 0) {
		wait_tick();
		for (int k = 0; k < 3; k++)
			track_frame(&t[k], n);
		st = get_state(t[0].s);
		if (st.band_active && !saw_band) {
			saw_band = 1;
			band0 = st.band0;
			band1 = st.band1;
			printf("  Grow-in %d s, Speed %.2f: band %.2f..%.2f (length %.2f u) starts %.2f u ahead of camZ %.2f "
			       "at the request\n", grow, speed, band0, band1, band1 - band0, band0 - z0, z0);
		}
		if (saw_band && n_enter < 0 && st.camZ >= band0)
			n_enter = n;
		if (saw_band && n_through < 0 && st.camZ >= band1)
			n_through = n;
		if (saw_band && !st.band_active)
			n_clear = n;
	}
	double rate = OG_BASE * speed;
	double t_trav = n_through >= 0 && n_enter >= 0 ? (n_through - n_enter) * dt : -1;
	double want_trav = (band1 - band0) / rate + 1.0;
	double t_clear = n_clear * dt, want_clear = (band1 + 6.0 - z0) / rate + 1.0;
	double lim = STEP_FACTOR * fmax(t[1].maxd, t[2].maxd);
	printf("  max consecutive diff %.4f at frame %d vs limit %.4f (%.2f x max(dunes %.4f, poppy %.4f), lockstep over "
	       "the same %d frames)\n", t[0].maxd, t[0].nmax, lim, STEP_FACTOR, t[1].maxd, t[2].maxd, n_clear);
	printf("  margin %.4f (%.1f %% of the limit; max diff = %.3f x the larger steady step)\n", lim - t[0].maxd,
	       100.0 * (lim - t[0].maxd) / lim, t[0].maxd / fmax(t[1].maxd, t[2].maxd));
	printf("  traversal (camera band0 -> band1) %.2f s (want <= %.2f s); request -> band over %.2f s (want <= %.2f s,"
	       " lead included)\n", t_trav, want_trav, t_clear, want_clear);
	if (!saw_band)
		FAILF(c, "no band after the request");
	if (band0 - z0 < OG_BAND_LEAD - 0.01)
		FAILF(c, "band starts %.2f u ahead (want >= %.0f)", band0 - z0, OG_BAND_LEAD);
	if (fabs((band1 - band0) - grow * OG_BASE * speed) > 0.01)
		FAILF(c, "band length %.2f u (want Grow-in x BASE x Speed = %.2f)", band1 - band0, grow * OG_BASE * speed);
	if (n_clear < 0)
		FAILF(c, "band still active after 12000 frames");
	if (!(t_trav >= 0 && t_trav <= want_trav))
		FAILF(c, "traversal %.2f s > %.2f s", t_trav, want_trav);
	if (!(t_clear <= want_clear))
		FAILF(c, "band over after %.2f s > %.2f s", t_clear, want_clear);
	if (st.place != B || st.band_active)
		FAILF(c, "after the band: place %d band %d (want %d, no band)", st.place, st.band_active, B);
	if (!(t[0].maxd <= lim))
		FAILF(c, "consecutive-frame diff %.4f at frame %d > %.4f", t[0].maxd, t[0].nmax, lim);
	{
		double lt = STEP_FACTOR * fmax(t[1].maxt, t[2].maxt);
		printf("  worst 8x8 tile step %.4f at frame %d vs limit %.4f (%.2f x max(dunes %.4f, poppy %.4f))\n", t[0].maxt,
		       t[0].ntmax, lt, STEP_FACTOR, t[1].maxt, t[2].maxt);
		/* at Speed > 1 (CI's 4 s / Speed 3) a near crown of the mixed band sweeping out of frame moves a tile more
		 * per frame than either steady place happens to: motion, not a flip, so the tile bound only warns there */
		if (!(t[0].maxt <= lt)) {
			if (speed <= 1.0)
				FAILF(c, "worst tile step %.4f at frame %d > %.4f", t[0].maxt, t[0].ntmax, lt);
			printf("WARN %s: worst tile step %.4f at frame %d > %.4f at Speed %.2f (informational above Speed 1)\n", c,
			       t[0].maxt, t[0].ntmax, lt, speed);
		}
	}
	printf("PASS %s\n", c);
out:
	for (int k = 0; k < 3; k++)
		track_free(&t[k]);
}

/* place_spam: 20 place requests in 2 s (one every 6 frames) on dunes. og_state: one band (toward the first
 * request, band0 unchanged throughout), the pending is the last request. Runs on until that band is over and
 * the pending band has started toward the last request; no consecutive-frame diff over STEP_FACTOR x the
 * largest steady step of the places shown (dunes, the first and the last request), flown in lockstep. */
static void case_place_spam(void)
{
	const char *c = "place_spam";
	static const int SEQ[20] = {7, 1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 14, 15, 16, 17, 0, 3, 5, 2, 8};
	const int A = 13, FIRST = SEQ[0], LAST = SEQ[19];
	track t[4];
	track_init(&t[0], make_source("og_spam", place_id(A), NULL), "spam");
	track_init(&t[1], make_source("og_spam_a", place_id(A), NULL), "steady_dunes");
	track_init(&t[2], make_source("og_spam_f", place_id(FIRST), NULL), "steady_first");
	track_init(&t[3], make_source("og_spam_l", place_id(LAST), NULL), "steady_last");
	for (int n = 1; n <= 60; n++) {
		wait_tick();
		if (n == 60)
			for (int k = 0; k < 4; k++)
				track_frame(&t[k], 0);
	}
	for (int k = 0; k < 4; k++)
		t[k].on = 1;
	double band0 = -1, lim = 0;
	int moved = 0, next_started = -1, n = 0;
	og_state st = get_state(t[0].s);
	while (++n <= 12000 && next_started < 0) {
		if (n <= 120 && (n - 1) % 6 == 0)
			set_str(t[0].s, "place", place_id(SEQ[(n - 1) / 6]));
		wait_tick();
		for (int k = 0; k < 4; k++)
			track_frame(&t[k], n);
		og_state was = st;
		st = get_state(t[0].s);
		if (n == 1)
			band0 = st.band0;
		if (n <= 120 && st.band0 != band0)
			moved++;
		if (n == 121) {
			printf("  after the spam: band %.2f..%.2f toward %s, pending %s\n", st.band0, st.band1,
			       st.placeB >= 0 ? place_id(st.placeB) : "-", st.pending >= 0 ? place_id(st.pending) : "-");
			if (!st.band_active || st.placeB != FIRST || st.pending != LAST || moved)
				FAILF(c, "band %d toward %d, pending %d, band moved %d time(s) (want one band toward %d, pending %d)",
				      st.band_active, st.placeB, st.pending, moved, FIRST, LAST);
		}
		if (n > 121 && st.band_active && was.band0 != st.band0) {
			next_started = n;
			printf("  frame %d: next band %.2f..%.2f toward %s, place %s\n", n, st.band0, st.band1,
			       place_id(st.placeB), place_id(st.place));
		}
	}
	lim = STEP_FACTOR * fmax(t[1].maxd, fmax(t[2].maxd, t[3].maxd));
	printf("  max consecutive diff %.4f at frame %d vs limit %.4f (%.2f x max(dunes %.4f, %s %.4f, %s %.4f), lockstep"
	       " over %d frames)\n", t[0].maxd, t[0].nmax, lim, STEP_FACTOR, t[1].maxd, place_id(FIRST), t[2].maxd,
	       place_id(LAST), t[3].maxd, n);
	if (next_started < 0)
		FAILF(c, "the pending band never started");
	if (st.placeB != LAST || st.place != FIRST || st.pending != -1)
		FAILF(c, "next band toward %d from %d, pending %d (want %d from %d, none)", st.placeB, st.place, st.pending,
		      LAST, FIRST);
	if (!(t[0].maxd <= lim))
		FAILF(c, "consecutive-frame diff %.4f at frame %d > %.4f", t[0].maxd, t[0].nmax, lim);
	printf("PASS %s\n", c);
out:
	for (int k = 0; k < 4; k++)
		track_free(&t[k]);
}

/* drift: old_growth with Time = Drift for 5 time units (1 unit per 70 s = 350 s) on an accelerated clock:
 * OG_FIXED_DT = DRIFT_DT (og_tick caps a tick at 0.1 s: 6x real time; 3500 frames). The largest
 * consecutive-frame diff stays within STEP_FACTOR x the largest steady step of the five fixed times, each
 * flown in lockstep at the same clock over the same frames. */
#define DRIFT_DT "0.1"
static void case_drift(void)
{
	const char *c = "drift";
	og_setenv("OG_FIXED_DT", DRIFT_DT);
	track t[1 + OG_NTIMES];
	for (int k = 0; k <= OG_NTIMES; k++) {
		obs_data_t *x = obs_data_create();
		obs_data_set_string(x, "time", k == 0 ? "drift" : og_time_id(k - 1));
		char nm[64];
		snprintf(nm, sizeof(nm), "og_drift_%s", k == 0 ? "drift" : og_time_id(k - 1));
		track_init(&t[k], make_source(nm, "old_growth", x),
			   k == 0 ? "drift" : og_time_id(k - 1));
		obs_data_release(x);
	}
	og_setenv("OG_FIXED_DT", FIXED_DT);
	double travelled = 0, last_t = get_state(t[0].s).time;
	int n = 0;
	while (travelled < 5.0 && n < 6000) {
		n++;
		wait_tick();
		for (int k = 0; k <= OG_NTIMES; k++) {
			t[k].on = n > 1;
			track_frame(&t[k], n);
		}
		double tm = get_state(t[0].s).time, dtime = tm - last_t;
		if (dtime < -2.5)
			dtime += 5.0; /* the night -> dawn wrap */
		travelled += dtime;
		last_t = tm;
		if (n % 350 == 0) {
			char nm[64];
			snprintf(nm, sizeof(nm), "drift_%05d", n);
			write_ppm(&t[0].prev, nm);
		}
	}
	double st_max = 0;
	int st_arg = 1;
	for (int k = 1; k <= OG_NTIMES; k++) {
		printf("  steady step at dt %s, %-6s %.4f (frame %d)\n", DRIFT_DT, og_time_id(k - 1), t[k].maxd, t[k].nmax);
		if (t[k].maxd > st_max) {
			st_max = t[k].maxd;
			st_arg = k;
		}
	}
	double lim = STEP_FACTOR * st_max;
	printf("  %d frames, %.3f time units; max consecutive diff %.4f at frame %d vs limit %.4f (%.2f x %s's %.4f)\n", n,
	       travelled, t[0].maxd, t[0].nmax, lim, STEP_FACTOR, og_time_id(st_arg - 1), st_max);
	if (travelled < 5.0)
		FAILF(c, "only %.3f time units in %d frames", travelled, n);
	if (!(t[0].maxd <= lim))
		FAILF(c, "consecutive-frame diff %.4f at frame %d > %.4f", t[0].maxd, t[0].nmax, lim);
	printf("PASS %s\n", c);
out:
	for (int k = 0; k <= OG_NTIMES; k++)
		track_free(&t[k]);
}

/* jumps: per 8 x 8 tile of a pinned view (og_view t every frame: the camera and the clock T stand still, the
 * glides and Drift run on), the path length L = the sum of the tile's frame-to-frame steps and S = its
 * largest single step. share = max over tiles with L >= JUMP_MIN_PATH of S / L: a smooth change spreads over
 * many frames (share ~ 1 / frames), a one-frame flip puts most of a tile's change in one frame. */
#define JUMP_MIN_PATH 0.02
#define JUMP_SHARE 0.2
typedef struct jumps {
	frame prev;
	double L[TILES * TILES], S[TILES * TILES];
	int nS[TILES * TILES];
} jumps;

static void jumps_frame(jumps *j, frame f, int n)
{
	if (j->prev.rgb && f.rgb)
		for (int ty = 0; ty < TILES; ty++)
			for (int tx = 0; tx < TILES; tx++) {
				int x0 = f.w * tx / TILES, x1 = f.w * (tx + 1) / TILES, y0 = f.h * ty / TILES, y1 = f.h * (ty + 1) / TILES;
				long long d = 0;
				for (int y = y0; y < y1; y++) {
					const uint8_t *pa = j->prev.rgb + ((size_t)y * f.w + x0) * 3, *pb = f.rgb + ((size_t)y * f.w + x0) * 3;
					for (int i = 0; i < (x1 - x0) * 3; i++)
						d += abs((int)pa[i] - (int)pb[i]);
				}
				double m = (double)d / ((double)(x1 - x0) * (y1 - y0) * 3 * 255.0);
				int k = ty * TILES + tx;
				j->L[k] += m;
				if (m > j->S[k]) {
					j->S[k] = m;
					j->nS[k] = n;
				}
			}
	frame_free(&j->prev);
	j->prev = f;
}

/* the worst share, its tile's step / path and frame */
static double jumps_share(const jumps *j, double *step, double *path, int *at)
{
	double w = 0;
	*step = *path = 0;
	*at = -1;
	for (int k = 0; k < TILES * TILES; k++)
		if (j->L[k] >= JUMP_MIN_PATH && j->S[k] / j->L[k] > w) {
			w = j->S[k] / j->L[k];
			*step = j->S[k];
			*path = j->L[k];
			*at = j->nS[k];
		}
	return w;
}

/* hotkey_latency: how soon a place request shows. old_growth, Grow-in 19, unpinned flight, the place setting ->
 * desert (as the hotkey does: the same request path), flown in lockstep with a steady old_growth (created
 * together, before the first tick: identical frames until the band shows). Latency = seconds from the request
 * to the first frame whose worst 8x8 tile differs from the steady one by more than LATENCY_TILE. Speed 1 must
 * show within LATENCY_MAX_S; Speed 3 is reported. Also reports when the camera is through the band (in the new
 * place). */
#define LATENCY_TILE 0.02
#define LATENCY_MAX_S 8.0
static void case_hotkey_latency(void)
{
	const char *c = "hotkey_latency";
	const int A = 0, B = 12; /* old_growth -> desert */
	const double dt = atof(FIXED_DT);
	static const double SPEED[2] = {1.0, 3.0};
	double lat[2] = {-1, -1};
	for (int si = 0; si < 2; si++) {
		obs_data_t *x = obs_data_create();
		obs_data_set_int(x, "growin", 19);
		obs_data_set_double(x, "speed", SPEED[si]);
		obs_source_t *s = make_source("og_lat", place_id(A), x), *r = make_source("og_lat_ref", place_id(A), x);
		obs_data_release(x);
		for (int n = 1; n <= 60; n++)
			wait_tick();
		og_state st0 = get_state(s);
		set_str(s, "place", place_id(B));
		int n_show = -1, n_in = -1, n = 0;
		double band0 = 0, band1 = 0, worst = 0;
		while (++n <= 4800 && (n_show < 0 || n_in < 0)) {
			wait_tick();
			og_state st = get_state(s);
			if (n == 1) {
				band0 = st.band0;
				band1 = st.band1;
			}
			if (n_in < 0 && st.camZ >= band1)
				n_in = n;
			if (n_show < 0) {
				frame a = render(s, 1), b = render(r, 1);
				double d = tile_max_diff(&a, &b);
				worst = d > worst ? d : worst;
				if (d > LATENCY_TILE)
					n_show = n;
				frame_free(&a);
				frame_free(&b);
			}
		}
		lat[si] = n_show >= 0 ? n_show * dt : -1;
		printf("  Speed %.0f: band %.2f..%.2f starts %.2f u ahead; first visible (tile > %.2f) after %.2f s; camera "
		       "through the band after %.2f s\n", SPEED[si], band0, band1, band0 - st0.camZ, LATENCY_TILE, lat[si],
		       n_in >= 0 ? n_in * dt : -1.0);
		obs_source_release(s);
		obs_source_release(r);
	}
	if (!(lat[0] >= 0 && lat[0] <= LATENCY_MAX_S))
		FAILF(c, "at Speed 1 the new place shows after %.2f s (want <= %.1f s)", lat[0], LATENCY_MAX_S);
	printf("PASS %s\n", c);
out:
	return;
}

/* hotkey_journey: a place key with Journey on. Two Journey sources (the same seed: identical frames), Speed 1,
 * Grow-in 19, flown in lockstep without drawing until the first Journey place change (the frame the next Journey
 * place is picked). Then the place key (the place setting -> desert, never a Journey pick from old_growth's
 * neighbours) on one of them. The new place shows (worst tile vs the other source over LATENCY_TILE) within
 * LATENCY_MAX_S, and over HJ_RUN_S from the key no tile's largest one-frame step is over JUMP_SHARE of its path. */
#define HJ_RUN_S 15
static void case_hotkey_journey(void)
{
	const char *c = "hotkey_journey";
	const double dt = atof(FIXED_DT);
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "growin", 19);
	obs_data_set_double(x, "speed", 1.0);
	obs_source_t *s = make_source("og_hj", "journey", x), *r = make_source("og_hj_ref", "journey", x);
	obs_data_release(x);
	og_state st = get_state(s);
	int p0 = -1, n = 0;
	while (++n <= 12000) {
		wait_tick();
		st = get_state(s);
		if (p0 < 0)
			p0 = st.place;
		else if (st.place != p0)
			break;
	}
	og_state rs = get_state(r);
	printf("  Journey place change at frame %d: %s -> %s (camZ %.2f; band %s %.2f..%.2f, ref place %s)\n", n,
	       place_id(p0), place_id(st.place), st.camZ, st.band_active ? "active" : "none", st.band0, st.band1,
	       place_id(rs.place));
	const int B = 12; /* desert */
	static jumps j;
	memset(&j, 0, sizeof(j));
	int n_show = -1;
	double band0 = 0, z0 = st.camZ;
	{
		frame f = render(s, 1);
		jumps_frame(&j, f, 0);
	}
	set_str(s, "place", place_id(B));
	for (int k = 1; k <= HJ_RUN_S * 60; k++) {
		wait_tick();
		frame a = render(s, 1);
		if (n_show < 0) {
			frame b = render(r, 1);
			if (tile_max_diff(&a, &b) > LATENCY_TILE)
				n_show = k;
			frame_free(&b);
		}
		jumps_frame(&j, a, k);
		if (k == 1) {
			og_state t = get_state(s);
			band0 = t.band0;
			printf("  key -> %s: journey %d, band %s toward %s %.2f u ahead, pending %s\n", place_id(B), t.journey,
			       t.band_active ? "active" : "none", t.placeB >= 0 ? place_id(t.placeB) : "-", t.band0 - z0,
			       t.pending >= 0 ? place_id(t.pending) : "-");
		}
	}
	(void)band0;
	double sts, pa;
	int at;
	double sh = jumps_share(&j, &sts, &pa, &at);
	double lat = n_show >= 0 ? n_show * dt : -1;
	printf("  first visible (tile > %.2f) after %.2f s (limit %.1f s); worst share %.3f (tile step %.4f of path %.4f, "
	       "frame %d; limit %.2f)\n", LATENCY_TILE, lat, LATENCY_MAX_S, sh, sts, pa, at, JUMP_SHARE);
	frame_free(&j.prev);
	obs_source_release(s);
	obs_source_release(r);
	if (!(lat >= 0 && lat <= LATENCY_MAX_S))
		FAILF(c, "with Journey on the key's place shows after %.2f s (want <= %.1f s; -1 = not within %d s)", lat,
		      LATENCY_MAX_S, HJ_RUN_S);
	if (!(sh <= JUMP_SHARE))
		FAILF(c, "worst share %.3f > %.2f", sh, JUMP_SHARE);
	printf("PASS %s\n", c);
out:
	return;
}

/* band_rt: a place request in flight. old_growth -> desert, meadow -> snow and snow -> meadow (to a cloudy sky)
 * at Speed 1 and Speed 3 (Grow-in 19), three ways:
 *   pinned start: og_view t = 10 every frame (the camera and T stand still, the band stays where it started),
 *     6 s from the request: whatever the new band changes at once (the far reads: backdrop, tint, sea, field) is
 *     the only change, so a one-frame pop is a tile with its whole path in one frame;
 *   pinned end: the request at t = 10, then the camera parked 2 u past band1 + 6 (one frame; the measure starts
 *     after it): the band eases in around the still camera and ends there (a band waits for its ease), 8 s, and
 *     the band must be over by then: anything the band's end steps (the cloud cover's COVW) shows the same way;
 *   unpinned flight from the request until the band is over plus 1 s, at least 40 s.
 * Each: no tile's largest one-frame step over JUMP_SHARE of its path (see jumps); pinned end and flight: the band
 * is over, and on its last frame the cloud cover's band dissolve (og_state covw) is back at 0 (<= BAND_END_COVW). Fails at Speed 1, warns at
 * Speed 3 (growin's ruling). */
#define BAND_END_COVW 0.002
static void case_band_rt(void)
{
	const char *c = "band_rt";
	static const int PA[3] = {0, 6, 9}, PB[3] = {12, 9, 6}; /* old_growth -> desert, meadow -> snow, snow -> meadow */
	static const double SPEED[2] = {1.0, 3.0};
	static const char *MODE[3] = {"flight", "pinned", "end"};
	int bad = 0;
	char why[1024] = "";
	const char *only_mode = getenv("OG_BAND_RT_MODE"); /* iterate on one mode: flight, pinned or end */
	for (int mode = 1; mode <= 3; mode++)
		for (int si = 0; si < 2; si++)
			for (int pi = 0; pi < 3; pi++) {
				int md = mode % 3; /* pinned start, pinned end, flight */
				if (only_mode && strcmp(only_mode, MODE[md]))
					continue;
				obs_data_t *x = obs_data_create();
				obs_data_set_int(x, "growin", 19);
				obs_data_set_double(x, "speed", SPEED[si]);
				obs_source_t *s = make_source("og_brt", place_id(PA[pi]), x);
				obs_data_release(x);
				static jumps j;
				memset(&j, 0, sizeof(j));
				for (int n = 1; n <= 60; n++) {
					if (md)
						view(s, "{\"t\":10}");
					frame f = step(s, n == 60 && md != 2, NULL);
					if (n == 60 && md != 2)
						jumps_frame(&j, f, 0);
					else
						frame_free(&f);
				}
				set_str(s, "place", place_id(PB[pi]));
				double t_end = 10;
				if (md == 2) {
					view(s, "{\"t\":10}");
					frame f = step(s, 0, NULL);
					frame_free(&f);
					og_state st = get_state(s);
					t_end = 10 + (st.band1 + 8 - st.camZ) / OG_BASE;
					view(s, "{\"t\":%.4f}", t_end);
					f = step(s, 1, NULL);
					jumps_frame(&j, f, 0);
				}
				int frames = md == 1 ? 360 : md == 2 ? 480 : 2400, over = -1;
				double covw_last = 0, covw_max = 0; /* og_state covw: on the band's last frame, and the most */
				int snap = getenv("OG_JUMP_SNAP") ? atoi(getenv("OG_JUMP_SNAP")) : -1;
				for (int n = 1; n <= frames || (md == 0 && (over < 0 || n <= over + 60) && n <= 6000); n++) {
					if (md)
						view(s, "{\"t\":%.4f}", t_end);
					frame f = step(s, 1, NULL);
					if (n == snap || n == snap - 1) {
						char nm[96];
						snprintf(nm, sizeof(nm), "band_%s_%s_%d_%s_%d", MODE[md], place_id(PA[pi]), (int)SPEED[si],
							 place_id(PB[pi]), n);
						write_ppm(&f, nm);
					}
					jumps_frame(&j, f, n);
					og_state st = get_state(s);
					if (over < 0 && !st.band_active)
						over = n;
					if (over < 0)
						covw_last = st.covw;
					covw_max = fmax(covw_max, st.covw);
				}
				double sts, pa;
				int at;
				double sh = jumps_share(&j, &sts, &pa, &at);
				/* the band's end: its cloud-cover dissolve (COVW) must be back at 0 first, or the thinned clouds fill
				 * in in one frame (a small step next to the band's dissolve, so the share alone misses it) */
				int covw_ok = md == 1 || covw_last <= BAND_END_COVW;
				int ok = sh <= JUMP_SHARE && (md == 1 || over >= 0) && covw_ok;
				printf("  %-6s Speed %.0f %-10s -> %-6s worst share %.3f (tile step %.4f of path %.4f, frame %4d; limit "
				       "%.2f; band over at frame %d, COVW there %.4f, most %.4f)  %s\n", MODE[md], SPEED[si],
				       place_id(PA[pi]), place_id(PB[pi]), sh, sts, pa, at, JUMP_SHARE, over, covw_last, covw_max,
				       ok ? "ok" : SPEED[si] <= 1.0 ? "OVER" : "over (warn: Speed > 1)");
				if (!ok && SPEED[si] <= 1.0) {
					bad++;
					size_t l = strlen(why);
					snprintf(why + l, sizeof(why) - l, "%s%s %s->%s", bad > 1 ? "; " : "", MODE[md], place_id(PA[pi]),
						 place_id(PB[pi]));
				}
				if (!ok && SPEED[si] > 1.0)
					printf("WARN %s: %s %s->%s at Speed %.0f share %.3f (limit %.2f), band-end COVW %.4f (limit %.3f) "
					       "(informational above Speed 1)\n", c, MODE[md], place_id(PA[pi]), place_id(PB[pi]), SPEED[si], sh,
					       JUMP_SHARE, covw_last, BAND_END_COVW);
				frame_free(&j.prev);
				obs_source_release(s);
			}
	if (bad)
		FAILF(c, "%d at Speed 1 jump: %s", bad, why);
	printf("PASS %s\n", c);
out:
	return;
}

/* glide: old_growth / mushroom / cypress (day, summer, clear) at 1/60 s, pinned at t = 10, get one setting
 * change each: season summer -> winter, weather clear -> snow, time day -> night. Over the glide (3 s) and
 * a second after, no tile's largest one-frame step is over JUMP_SHARE of its path (see jumps): the crowns
 * turn bare, the snow settles and the glow comes on object by object, never in one frame. */
static void case_glide(void)
{
	const char *c = "glide";
	static const int PL[3] = {0, 17, 3};
	static const char *KEY[3] = {"season", "weather", "time"};
	static const char *TO[3] = {"winter", "snow", "night"};
	int bad = 0;
	char why[1024] = "";
	for (int pi = 0; pi < 3; pi++)
		for (int ki = 0; ki < 3; ki++) {
			obs_source_t *s = make_source("og_glide", place_id(PL[pi]), NULL);
			static jumps j;
			memset(&j, 0, sizeof(j));
			for (int n = 1; n <= 20; n++) {
				view(s, "{\"t\":10}");
				frame f = step(s, n == 20, NULL);
				if (n == 20)
					jumps_frame(&j, f, 0);
				else
					frame_free(&f);
			}
			set_str(s, KEY[ki], TO[ki]);
			int snap = getenv("OG_JUMP_SNAP") ? atoi(getenv("OG_JUMP_SNAP")) : -1; /* writes frames snap-1, snap */
			for (int n = 1; n <= 240; n++) {
				view(s, "{\"t\":10}");
				frame f = step(s, 1, NULL);
				if (n == snap || n == snap - 1) {
					char nm[96];
					snprintf(nm, sizeof(nm), "jump_%s_%s_%d", place_id(PL[pi]), KEY[ki], n);
					write_ppm(&f, nm);
				}
				jumps_frame(&j, f, n);
			}
			double st, pa;
			int at;
			double sh = jumps_share(&j, &st, &pa, &at);
			int ok = sh <= JUMP_SHARE;
			printf("  %-10s %-7s -> %-6s worst share %.3f (tile step %.4f of path %.4f, frame %3d; limit %.2f)  %s\n",
			       place_id(PL[pi]), KEY[ki], TO[ki], sh, st, pa, at, JUMP_SHARE, ok ? "ok" : "OVER");
			if (!ok) {
				bad++;
				size_t l = strlen(why);
				snprintf(why + l, sizeof(why) - l, "%s%s %s->%s", bad > 1 ? "; " : "", place_id(PL[pi]), KEY[ki],
					 TO[ki]);
			}
			frame_free(&j.prev);
			obs_source_release(s);
		}
	if (bad)
		FAILF(c, "%d of 9 glides jump: %s", bad, why);
	printf("PASS %s\n", c);
out:
	return;
}

/* drift_rt: Drift at real speed (1/60 s), pinned at t = 10, through the dusk -> night (3.5) and night -> dawn
 * (4.5) midpoints, where the reference switches the sun/moon azimuth, the halo and the night flag: 7 s from
 * 0.05 before each midpoint, on mushroom (glow) and dunes (open sky). No tile's largest one-frame step over
 * JUMP_SHARE of its path (see jumps). */
static void case_drift_rt(void)
{
	const char *c = "drift_rt";
	static const int PL[2] = {17, 13};
	static const double AT[2] = {3.5, 4.5};
	int bad = 0;
	char why[512] = "";
	for (int pi = 0; pi < 2; pi++)
		for (int ai = 0; ai < 2; ai++) {
			obs_data_t *x = obs_data_create();
			obs_data_set_string(x, "time", "drift");
			obs_source_t *s = make_source("og_drt", place_id(PL[pi]), x);
			obs_data_release(x);
			view(s, "{\"time\":%.4f,\"t\":10}", AT[ai] - 0.05);
			static jumps j;
			memset(&j, 0, sizeof(j));
			for (int n = 1; n <= 20; n++) {
				view(s, "{\"t\":10}");
				frame f = step(s, n == 20, NULL);
				if (n == 20)
					jumps_frame(&j, f, 0);
				else
					frame_free(&f);
			}
			int snap = getenv("OG_JUMP_SNAP") ? atoi(getenv("OG_JUMP_SNAP")) : -1; /* writes frames snap-1, snap */
			for (int n = 1; n <= 420; n++) {
				view(s, "{\"t\":10}");
				frame f = step(s, 1, NULL);
				if (n == snap || n == snap - 1) {
					char nm[96];
					snprintf(nm, sizeof(nm), "jump_%s_%.1f_%d", place_id(PL[pi]), AT[ai], n);
					write_ppm(&f, nm);
				}
				jumps_frame(&j, f, n);
			}
			double tm = get_state(s).time;
			double st, pa;
			int at;
			double sh = jumps_share(&j, &st, &pa, &at);
			int ok = sh <= JUMP_SHARE && tm > AT[ai] + 0.01; /* crossed the midpoint */
			printf("  %-9s through %.1f (now %.3f): worst share %.3f (tile step %.4f of path %.4f, frame %3d; limit "
			       "%.2f)  %s\n", place_id(PL[pi]), AT[ai], tm, sh, st, pa, at, JUMP_SHARE, ok ? "ok" : "OVER");
			if (!ok) {
				bad++;
				size_t l = strlen(why);
				snprintf(why + l, sizeof(why) - l, "%s%s at %.1f", bad > 1 ? "; " : "", place_id(PL[pi]), AT[ai]);
			}
			frame_free(&j.prev);
			obs_source_release(s);
		}
	if (bad)
		FAILF(c, "%d of 4 jump: %s", bad, why);
	printf("PASS %s\n", c);
out:
	return;
}

/* glide_chain: old_growth / mushroom / cypress (day, summer, clear), pinned at t = 10: season -> winter, a second
 * later weather -> snow, a second after that time -> night, while the first glide still runs. Over 8 s no tile's
 * largest one-frame step is over JUMP_SHARE of its path (a change during a glide waits for it, then glides from
 * what is on screen), and the last frame is the frame of a source set straight to winter / snow / night
 * (mean diff <= CHAIN_END_DIFF). */
#define CHAIN_END_DIFF 0.003
static void case_glide_chain(void)
{
	const char *c = "glide_chain";
	static const int PL[3] = {0, 17, 3};
	int bad = 0;
	char why[1024] = "";
	for (int pi = 0; pi < 3; pi++) {
		obs_source_t *s = make_source("og_gchain", place_id(PL[pi]), NULL);
		static jumps j;
		memset(&j, 0, sizeof(j));
		for (int n = 1; n <= 20; n++) {
			view(s, "{\"t\":10}");
			frame f = step(s, n == 20, NULL);
			if (n == 20)
				jumps_frame(&j, f, 0);
			else
				frame_free(&f);
		}
		set_str(s, "season", "winter");
		int snap = getenv("OG_JUMP_SNAP") ? atoi(getenv("OG_JUMP_SNAP")) : -1; /* writes frames snap-1, snap */
		int idle = 0, second = 0; /* idle frames between the first glide's end and the pending one's start */
		for (int n = 1; n <= 480; n++) {
			if (n == 61)
				set_str(s, "weather", "snow");
			if (n == 121)
				set_str(s, "time", "night");
			view(s, "{\"t\":10}");
			frame f = step(s, 1, NULL);
			if (n == snap || n == snap - 1) {
				char nm[96];
				snprintf(nm, sizeof(nm), "jump_chain_%s_%d", place_id(PL[pi]), n);
				write_ppm(&f, nm);
			}
			jumps_frame(&j, f, n);
			double g = get_state(s).glide;
			if (!second && n > 1 && g >= 1.0)
				idle++;
			else if (idle && g < 1.0 && !second)
				second = n;
		}
		obs_data_t *x = obs_data_create();
		obs_data_set_string(x, "season", "winter");
		obs_data_set_string(x, "weather", "snow");
		obs_data_set_string(x, "time", "night");
		obs_source_t *r = make_source("og_gchain_ref", place_id(PL[pi]), x);
		obs_data_release(x);
		frame rf = {0};
		for (int n = 1; n <= 20; n++) {
			frame_free(&rf);
			view(r, "{\"t\":10}");
			rf = step(r, n == 20, NULL);
		}
		double end = frame_diff(&j.prev, &rf);
		frame_free(&rf);
		obs_source_release(r);
		double st, pa;
		int at;
		double sh = jumps_share(&j, &st, &pa, &at);
		/* the pending change starts within a frame of the first glide's end */
		int ok = sh <= JUMP_SHARE && end >= 0 && end <= CHAIN_END_DIFF && second > 0 && idle <= 1;
		printf("  %-10s winter, snow, night 1 s apart: worst share %.3f (tile step %.4f of path %.4f, frame %3d; limit "
		       "%.2f), end diff %.4f (limit %.3f), pending glide from frame %d after %d idle  %s\n",
		       place_id(PL[pi]), sh, st, pa, at, JUMP_SHARE, end, CHAIN_END_DIFF, second, idle, ok ? "ok" : "OVER");
		if (!ok) {
			bad++;
			size_t l = strlen(why);
			snprintf(why + l, sizeof(why) - l, "%s%s", bad > 1 ? "; " : "", place_id(PL[pi]));
		}
		frame_free(&j.prev);
		obs_source_release(s);
	}
	if (bad)
		FAILF(c, "%d of 3 chained glides jump or end elsewhere: %s", bad, why);
	printf("PASS %s\n", c);
out:
	return;
}

/* glide_drift: Drift as drift_rt (dunes, mushroom; from 0.05 before 3.5 and 4.5, pinned at t = 10), and a second
 * after the midpoint weather -> rain: the glide starts from the eased stars, glow and azimuth on screen, not the
 * reference's snapped ones. 7 s; no tile's largest one-frame step over JUMP_SHARE of its path. */
static void case_glide_drift(void)
{
	const char *c = "glide_drift";
	static const int PL[2] = {17, 13};
	static const double AT[2] = {3.5, 4.5};
	int bad = 0;
	char why[512] = "";
	for (int pi = 0; pi < 2; pi++)
		for (int ai = 0; ai < 2; ai++) {
			obs_data_t *x = obs_data_create();
			obs_data_set_string(x, "time", "drift");
			obs_source_t *s = make_source("og_gdrift", place_id(PL[pi]), x);
			obs_data_release(x);
			view(s, "{\"time\":%.4f,\"t\":10}", AT[ai] - 0.05);
			static jumps j;
			memset(&j, 0, sizeof(j));
			for (int n = 1; n <= 20; n++) {
				view(s, "{\"t\":10}");
				frame f = step(s, n == 20, NULL);
				if (n == 20)
					jumps_frame(&j, f, 0);
				else
					frame_free(&f);
			}
			int snap = getenv("OG_JUMP_SNAP") ? atoi(getenv("OG_JUMP_SNAP")) : -1; /* writes frames snap-1, snap */
			int crossed = -1, changed = -1;
			for (int n = 1; n <= 420; n++) {
				if (crossed > 0 && n == crossed + 60) {
					set_str(s, "weather", "rain");
					changed = n;
				}
				view(s, "{\"t\":10}");
				frame f = step(s, 1, NULL);
				if (n == snap || n == snap - 1) {
					char nm[96];
					snprintf(nm, sizeof(nm), "jump_gdrift_%s_%.1f_%d", place_id(PL[pi]), AT[ai], n);
					write_ppm(&f, nm);
				}
				jumps_frame(&j, f, n);
				if (crossed < 0 && get_state(s).time > AT[ai])
					crossed = n;
			}
			double st, pa;
			int at;
			double sh = jumps_share(&j, &st, &pa, &at);
			int ok = sh <= JUMP_SHARE && changed > 0;
			printf("  %-9s through %.1f, rain at frame %d: worst share %.3f (tile step %.4f of path %.4f, frame %3d; "
			       "limit %.2f)  %s\n", place_id(PL[pi]), AT[ai], changed, sh, st, pa, at, JUMP_SHARE, ok ? "ok" : "OVER");
			if (!ok) {
				bad++;
				size_t l = strlen(why);
				snprintf(why + l, sizeof(why) - l, "%s%s at %.1f", bad > 1 ? "; " : "", place_id(PL[pi]), AT[ai]);
			}
			frame_free(&j.prev);
			obs_source_release(s);
		}
	if (bad)
		FAILF(c, "%d of 4 jump: %s", bad, why);
	printf("PASS %s\n", c);
out:
	return;
}

/* drift_birds: Drift on meadow (clear), flying at real speed (not pinned) from 0.05 before 3.5 and 4.5 for 7 s:
 * the on-screen birds and the on-screen fireflies the source drew (og_state "nb", "nf"; at 4.5 one thins while the
 * other fills, so their sum could hide a swap) each never change by more than BIRDS_STEP of that count's largest
 * value in the run (at least one: a single particle crossing the frame edge) in one frame: they thin out and
 * fill in with the eased night. */
#define BIRDS_STEP 0.25
static void case_drift_birds(void)
{
	const char *c = "drift_birds";
	static const double AT[2] = {3.5, 4.5};
	static const char *KIND[2] = {"birds", "fireflies"};
	int bad = 0;
	char why[256] = "";
	for (int ai = 0; ai < 2; ai++) {
		obs_data_t *x = obs_data_create();
		obs_data_set_string(x, "time", "drift");
		obs_data_set_string(x, "weather", "clear");
		obs_source_t *s = make_source("og_dbirds", place_id(6), x);
		obs_data_release(x);
		view(s, "{\"time\":%.4f}", AT[ai] - 0.05);
		for (int n = 1; n <= 20; n++) {
			frame f = step(s, 0, NULL);
			frame_free(&f);
		}
		og_state st = get_state(s);
		int prev[2] = {st.nb, st.nf}, mx[2] = {st.nb, st.nf}, worst[2] = {0, 0}, worst_at[2] = {-1, -1};
		int worst_from[2] = {0, 0}, worst_to[2] = {0, 0};
		for (int n = 1; n <= 420; n++) {
			frame f = step(s, 0, NULL);
			frame_free(&f);
			st = get_state(s);
			int k2[2] = {st.nb, st.nf};
			for (int t = 0; t < 2; t++) {
				int k = k2[t];
				if (k > mx[t])
					mx[t] = k;
				if (abs(k - prev[t]) > worst[t]) {
					worst[t] = abs(k - prev[t]);
					worst_at[t] = n;
					worst_from[t] = prev[t];
					worst_to[t] = k;
				}
				prev[t] = k;
			}
		}
		double tm = get_state(s).time;
		int ok_all = tm > AT[ai] + 0.01 && mx[0] + mx[1] > 0;
		for (int t = 0; t < 2; t++) {
			double lim = fmax(1.0, BIRDS_STEP * mx[t]);
			int ok = prev[t] >= 0 && worst[t] <= lim;
			ok_all = ok_all && ok;
			printf("  meadow through %.1f (now %.3f): %-9s largest one-frame change %d (%d -> %d at frame %d) of max %d "
			       "(limit %.1f = max(1, %.0f%%))  %s\n", AT[ai], tm, KIND[t], worst[t], worst_from[t], worst_to[t],
			       worst_at[t], mx[t], lim, BIRDS_STEP * 100, ok ? "ok" : "OVER");
		}
		if (!ok_all) {
			bad++;
			size_t l = strlen(why);
			snprintf(why + l, sizeof(why) - l, "%sat %.1f", bad > 1 ? "; " : "", AT[ai]);
		}
		obs_source_release(s);
	}
	if (bad)
		FAILF(c, "birds or fireflies swap in one frame: %s", why);
	printf("PASS %s\n", c);
out:
	return;
}

/* far_z: the same place at camZ 300 and camZ 1e5 (og_view t, the clock running): both frames in the luma and
 * colour bounds, and the steady step (frames 31-150) at 1e5 <= STEP_FACTOR x the step at 300 (no shimmer
 * from float precision far out). old_growth, dunes, bluebonnet. */
static void case_far_z(void)
{
	const char *c = "far_z";
	static const int PL[3] = {0, 13, 8};
	int bad = 0;
	char why[512] = "";
	for (int k = 0; k < 3; k++) {
		int p = PL[k];
		double stp[2], m[2];
		int nc[2];
		for (int far = 0; far < 2; far++) {
			obs_source_t *s = make_source("og_far", place_id(p), NULL);
			double z = far ? 1e5 : 300.0;
			view(s, "{\"t\":%.6f}", (z - 300.0) / OG_BASE);
			frame last = {0};
			stp[far] = max_step(s, far ? "far_1e5" : "far_300", 30, 120, &last);
			og_state st = get_state(s);
			int ok = last.rgb && frame_ok(&last, &m[far], &nc[far]);
			printf("  %-11s camZ %9.1f: steady step %.4f luma %.3f colours %d%s\n", place_id(p), st.camZ, stp[far],
			       m[far], nc[far], ok ? "" : "  <- out of bounds");
			if (!ok && !bad++)
				snprintf(why, sizeof(why), "%s at camZ %.0f: luma %.3f colours %d", place_id(p), z, m[far],
					 nc[far]);
			char nm[64];
			snprintf(nm, sizeof(nm), "far_%s_%s", place_id(p), far ? "1e5" : "300");
			write_ppm(&last, nm);
			frame_free(&last);
			obs_source_release(s);
		}
		int ok = stp[1] <= STEP_FACTOR * stp[0];
		printf("  %-11s step 1e5 / 300 = %.2f (want <= %.2f)%s\n", place_id(p), stp[1] / stp[0], STEP_FACTOR,
		       ok ? "" : "  <- shimmer");
		if (!ok && !bad++)
			snprintf(why, sizeof(why), "%s: step at 1e5 %.4f > %.2f x step at 300 %.4f", place_id(p), stp[1],
				 STEP_FACTOR, stp[0]);
	}
	if (bad)
		FAILF(c, "%d check(s) failed; first: %s", bad, why);
	printf("PASS %s\n", c);
out:;
}

/* camZ advance over 600 ticks of a fresh meadow source (music 100); counts ticks where camZ did not advance */
static double fly_run(int fed, double speed, double *maxd, int *nonincr)
{
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "music", 100);
	obs_data_set_double(x, "speed", speed);
	obs_source_t *s = make_source(fed ? "og_audio" : "og_silent", "meadow", x);
	obs_data_release(x);
	if (fed)
		feed(s, "kick120");
	frame prev = {0};
	double z0 = get_state(s).camZ, last = z0;
	*nonincr = 0;
	*maxd = 0;
	for (int n = 1; n <= 600; n++) {
		frame f = step(s, 1, NULL);
		double d = frame_diff(&prev, &f);
		diff_log(fed ? "audio" : "silent", n, d, s, &prev, &f);
		if (d > *maxd)
			*maxd = d;
		frame_free(&prev);
		prev = f;
		double z = get_state(s).camZ;
		if (!(z > last))
			(*nonincr)++;
		last = z;
	}
	frame_free(&prev);
	if (fed)
		feed(s, "off");
	obs_source_release(s);
	return last - z0;
}

static double silent_adv = -1.0;

/* silent: no audio, the flight still advances every tick (BASE x Speed) */
static void case_silent(void)
{
	const char *c = "silent";
	double maxd;
	int nonincr;
	silent_adv = fly_run(0, 1.0, &maxd, &nonincr);
	double want = OG_BASE * 600 * atof(FIXED_DT);
	printf("  camZ advance over 600 frames %.3f u (BASE x 10 s = %.3f; max consecutive diff %.4f)\n", silent_adv,
	       want, maxd);
	if (nonincr)
		FAILF(c, "camZ did not advance on %d of 600 frames", nonincr);
	if (fabs(silent_adv - want) > 0.01 * want)
		FAILF(c, "camZ advance %.3f u, want %.3f +- 1 %%", silent_adv, want);
	printf("PASS %s\n", c);
out:;
}

/* audio: the kick pattern at Music 100 pushes the flight (>= 1.4 x the silent advance) without a jolt: the
 * largest consecutive-frame diff of the fed run (600 frames from camZ 300) <= STEP_FACTOR x the steady step of
 * meadow flown over the same 600 frames at the fed run's effective speed (Speed = fed advance / silent advance,
 * audio off), so both cover the same stretch of path at the same mean rate */
static void case_audio(void)
{
	const char *c = "audio";
	double maxd, sd, ref;
	int nonincr;
	if (silent_adv < 0)
		silent_adv = fly_run(0, 1.0, &sd, &nonincr);
	double adv = fly_run(1, 1.0, &maxd, &nonincr);
	double eff = adv / silent_adv;
	double ref_adv = fly_run(0, eff, &ref, &nonincr);
	double lim = STEP_FACTOR * ref;
	printf("  camZ advance %.3f fed vs %.3f silent (x%.2f); the steady companion at Speed %.3f flew %.3f\n", adv,
	       silent_adv, eff, eff, ref_adv);
	printf("  max consecutive diff %.4f vs limit %.4f (%.2f x meadow's steady step %.4f at Speed %.2f, audio off, same"
	       " 600 frames); margin %.4f\n", maxd, lim, STEP_FACTOR, ref, eff, lim - maxd);
	if (!(adv >= 1.4 * silent_adv))
		FAILF(c, "camZ advance x%.2f of silent (want >= 1.4)", eff);
	if (!(maxd <= lim))
		FAILF(c, "consecutive-frame diff %.4f > %.4f (%.2f x the matched-speed steady step)", maxd, lim, STEP_FACTOR);
	printf("PASS %s\n", c);
out:;
}

/* migrate: og_migrate (src/obs/og_migrate.h, what the source runs at create) on obs_data blobs */
static void case_migrate(void)
{
	const char *c = "migrate";
	static const struct {
		const char *look; /* NULL: no user value */
		int ac;           /* -1: no user value */
		const char *place; /* the place after migration (default "old_growth" when no user value is set) */
	} T[] = {{"tide", -1, "dunes"},       {"tide", 0, "dunes"},       {"tide", 3, "journey"},
		 {NULL, 3, "journey"},        {NULL, 0, "old_growth"},     {NULL, -1, "old_growth"},
		 {"iris", 0, "meadow"},       {"nope", 0, "old_growth"},   {"frost", 2, "journey"}};
	int bad = 0;
	for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
		obs_data_t *st = obs_data_create();
		obs_data_set_default_string(st, "place", "old_growth");
		if (T[i].look)
			obs_data_set_string(st, "look", T[i].look);
		if (T[i].ac >= 0)
			obs_data_set_int(st, "autocycle_min", T[i].ac);
		og_migrate(st);
		const char *p = obs_data_get_string(st, "place");
		int left = obs_data_has_user_value(st, "look") || obs_data_has_user_value(st, "autocycle_min");
		/* a second run is a no-op */
		char *j1 = bstrdup(obs_data_get_json(st));
		og_migrate(st);
		int same = !strcmp(j1, obs_data_get_json(st));
		bfree(j1);
		printf("  look %-6s autocycle %2d -> place %-10s old keys left %d, second run no-op %d\n",
		       T[i].look ? T[i].look : "-", T[i].ac, p, left, same);
		if (strcmp(p, T[i].place) || left || !same)
			bad++;
		obs_data_release(st);
	}
	/* v0.1's transition and detail keys are erased */
	obs_data_t *st = obs_data_create();
	obs_data_set_int(st, "transition", 4);
	obs_data_set_string(st, "detail", "half");
	og_migrate(st);
	if (obs_data_has_user_value(st, "transition") || obs_data_has_user_value(st, "detail"))
		bad++;
	obs_data_release(st);
	/* a user place is never overwritten */
	st = obs_data_create();
	obs_data_set_string(st, "place", "alpine");
	obs_data_set_string(st, "look", "tide");
	obs_data_set_int(st, "autocycle_min", 5);
	og_migrate(st);
	if (strcmp(obs_data_get_string(st, "place"), "alpine") || obs_data_has_user_value(st, "look"))
		bad++;
	obs_data_release(st);
	if (bad)
		FAILF(c, "%d migration case(s) wrong", bad);
	printf("PASS %s\n", c);
out:;
}

/* compile (runs only when named; CI's default case list names it): compiles data/effects/pixel.effect directly (no source), logging
 * "[overgrowth] compiled pixel.effect in <ms> ms" (gs_effect_create: fxc on D3D11; on OpenGL the GLSL is
 * compiled there and linked at the first draw, logged separately), then draws both techniques once: Draw at
 * 480x270 with og_world's data textures and uniforms for a state, Upscale of that to 1280x720. Snaps
 * compile_draw.ppm / compile_up.ppm. The state defaults to the mockup's (Old-growth, day, summer, clear,
 * t = 0); OG_PIXEL_STATES="place,time,season,weather,t[;...]" or "@tools/parity_states.txt" draws more
 * (compile_draw_<i>.ppm), for parity checks against the reference (see tools/parity_ref.mjs). OG_PIXEL_TIMING=n
 * also times n Draw frames (wall, glFinish via readback). */
typedef og_pixel_fx pixel_fx;

/* the shared upload (src/obs/og_pixel.h, as the source uses it) for state s, reference-identical (LIFT 0, SWAY 1) */
static void pixel_upload(pixel_fx *fx, const og_wstate *s, int w, int h)
{
	static og_pixel_frame f;
	og_pixel_compute(s, w, h, &f);
	og_pixel_upload(fx, &f, w, h);
}

/* draws technique tech of fx->e into tr at w x h; reads it back into fr when fr != NULL */
static void pixel_pass(gs_effect_t *e, const char *tech, gs_texrender_t *tr, int w, int h, frame *fr)
{
	gs_texrender_reset(tr);
	if (!gs_texrender_begin(tr, w, h))
		return;
	struct vec4 clear;
	vec4_zero(&clear);
	gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
	gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
	while (gs_effect_loop(e, tech))
		gs_draw_sprite(NULL, 0, w, h);
	gs_texrender_end(tr);
	if (!fr)
		return;
	gs_stagesurf_t *stage = gs_stagesurface_create(w, h, GS_RGBA);
	gs_stage_texture(stage, gs_texrender_get_texture(tr));
	uint8_t *data;
	uint32_t ls;
	if (gs_stagesurface_map(stage, &data, &ls)) {
		fr->w = w;
		fr->h = h;
		fr->rgb = malloc((size_t)w * h * 3);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				memcpy(fr->rgb + ((size_t)y * w + x) * 3, data + (size_t)y * ls + x * 4, 3);
		gs_stagesurface_unmap(stage);
	}
	gs_stagesurface_destroy(stage);
}

static void pixel_state(og_wstate *s, float place, float time, float season, float weather, double t)
{
	og_world_init(s, 1);
	s->place = s->placeB = (int)place;
	s->time = time;
	s->season = (int)season;
	s->weather = (int)weather;
	s->T = t;
	s->camZ = 300.0 + t * OG_BASE;
}

static void case_compile(void)
{
	const char *c = "compile";
	enum { W = 480, H = 270, OW = 1280, OH = 720 };
	char path[1200], why[256] = "";
	snprintf(path, sizeof(path), "%s/effects/pixel.effect", data_dir);
	pixel_fx fx = {0};
	frame fd = {0}, fu = {0};
	char *err = NULL;
	double create_ms = 0, draw_ms = 0, up_ms = 0;
	obs_enter_graphics();
	/* OG_PIXEL_FILES="a.effect,b.effect": compile-time experiments, compiled (and timed) first */
	for (const char *l = getenv("OG_PIXEL_FILES"); l && *l;) {
		char nm[256], ep[1500];
		size_t n = strcspn(l, ",");
		snprintf(nm, sizeof(nm), "%.*s", (int)(n < 255 ? n : 255), l);
		snprintf(ep, sizeof(ep), "%s/effects/%s", data_dir, nm);
		char *e2 = NULL;
		uint64_t s0 = os_gettime_ns();
		gs_effect_t *x = gs_effect_create_from_file(ep, &e2);
		if (x)
			printf("[overgrowth] compiled %s in %.0f ms\n", nm, (os_gettime_ns() - s0) / 1e6);
		else
			printf("[overgrowth] (experiment) %s failed after %.0f ms: %.300s\n", nm, (os_gettime_ns() - s0) / 1e6,
			       e2 && *e2 ? e2 : "(no message)");
		gs_effect_destroy(x);
		bfree(e2);
		l += n;
		if (*l == ',')
			l++;
	}
	uint64_t t0 = os_gettime_ns();
	fx.e = gs_effect_create_from_file(path, &err);
	create_ms = (os_gettime_ns() - t0) / 1e6;
	if (!fx.e) {
		snprintf(why, sizeof(why), "pixel.effect did not compile");
		printf("[overgrowth] compile failed: pixel.effect: %s\n", err && *err ? err : "(no message)");
	} else {
		printf("[overgrowth] compiled pixel.effect in %.0f ms\n", create_ms);
		/* an earlier case's source may have compiled it first (D3D11 then caches it): the slowest compile logged */
		double fl = create_ms > first_load_ms ? create_ms : first_load_ms;
		printf("  first-load compile %.1f s, the slowest this run (limit %.0f s, one-time)\n", fl / 1000.0,
		       COMPILE_BUDGET_MS / 1000.0);
		if (fl > COMPILE_BUDGET_MS)
			snprintf(why, sizeof(why), "first-load compile %.1f s > %.0f s", fl / 1000.0, COMPILE_BUDGET_MS / 1000.0);
		if (!og_pixel_textures(&fx))
			snprintf(why, sizeof(why), "could not create the data textures");
		gs_texrender_t *td = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		gs_texrender_t *tu = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		gs_blend_state_push();
		gs_enable_blending(false);
		enum gs_cull_mode cull = gs_get_cull_mode();
		gs_set_cull_mode(GS_NEITHER);
		og_wstate s;
		pixel_state(&s, 0, 1, 1, 0, 0.0);
		pixel_upload(&fx, &s, W, H);
		t0 = os_gettime_ns();
		pixel_pass(fx.e, "Draw", td, W, H, &fd);
		draw_ms = (os_gettime_ns() - t0) / 1e6;
		gs_effect_set_texture(gs_effect_get_param_by_name(fx.e, "image"), gs_texrender_get_texture(td));
		struct vec2 v;
		vec2_set(&v, OW, OH);
		gs_effect_set_vec2(gs_effect_get_param_by_name(fx.e, "outSize"), &v);
		vec2_set(&v, W, H);
		gs_effect_set_vec2(gs_effect_get_param_by_name(fx.e, "inSize"), &v);
		t0 = os_gettime_ns();
		pixel_pass(fx.e, "Upscale", tu, OW, OH, &fu);
		up_ms = (os_gettime_ns() - t0) / 1e6;
		/* more states for parity checks */
		/* OG_PIXEL_STATES = "p,t,s,w,t;..." or "@file" (one state per line, e.g. tools/parity_states.txt) */
		static char sbuf[8192];
		const char *list = getenv("OG_PIXEL_STATES");
		if (list && list[0] == '@') {
			FILE *sf = fopen(list + 1, "rb");
			if (!sf)
				snprintf(why, sizeof(why), "OG_PIXEL_STATES: cannot read %s", list + 1);
			size_t n = sf ? fread(sbuf, 1, sizeof(sbuf) - 1, sf) : 0;
			if (sf)
				fclose(sf);
			sbuf[n] = 0;
			for (char *q = sbuf; *q; q++)
				if (*q == '\n' || *q == '\r')
					*q = ';';
			while (n && sbuf[n - 1] == ';')
				sbuf[--n] = 0;
			list = sbuf;
		}
		for (int i = 0; list && *list; i++) {
			float a[5] = {0, 1, 1, 0, 0};
			sscanf(list, "%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4]);
			pixel_state(&s, a[0], a[1], a[2], a[3], a[4]);
			pixel_upload(&fx, &s, W, H);
			frame f = {0};
			pixel_pass(fx.e, "Draw", td, W, H, &f);
			char nm[64];
			snprintf(nm, sizeof(nm), "compile_draw_%d", i);
			write_ppm(&f, nm);
			frame_free(&f);
			list = strchr(list, ';');
			while (list && *list == ';')
				list++;
		}
		int nt = getenv("OG_PIXEL_TIMING") ? atoi(getenv("OG_PIXEL_TIMING")) : 0;
		if (nt > 0) {
			pixel_state(&s, 0, 1, 1, 0, 0.0);
			pixel_upload(&fx, &s, W, H);
			frame f = {0};
			pixel_pass(fx.e, "Draw", td, W, H, &f); /* warm */
			frame_free(&f);
			t0 = os_gettime_ns();
			for (int i = 0; i < nt; i++)
				pixel_pass(fx.e, "Draw", td, W, H, i == nt - 1 ? &f : NULL);
			printf("  Draw 480x270: %.2f ms/frame over %d frames (wall, last one read back)\n",
			       (os_gettime_ns() - t0) / 1e6 / nt, nt);
			frame_free(&f);
		}
		gs_set_cull_mode(cull);
		gs_blend_state_pop();
		gs_texrender_destroy(td);
		gs_texrender_destroy(tu);
		og_pixel_textures_destroy(&fx);
		gs_effect_destroy(fx.e);
	}
	obs_leave_graphics();
	bfree(err);
	printf("  first Draw (480x270, incl. GL link) %.0f ms, first Upscale (1280x720) %.0f ms\n", draw_ms, up_ms);
	if (!*why && (!fd.rgb || !fu.rgb))
		snprintf(why, sizeof(why), "no frame read back");
	if (!*why) {
		double sd, m = luma_stats(&fd, &sd);
		/* Upscale: each output pixel is the internal texel under its centre */
		int bad = 0;
		for (int y = 0; y < OH && !bad; y++)
			for (int x = 0; x < OW; x++) {
				int ix = (int)floor((x + 0.5) * W / OW), iy = (int)floor((y + 0.5) * H / OH);
				if (memcmp(fu.rgb + ((size_t)y * OW + x) * 3, fd.rgb + ((size_t)iy * W + ix) * 3, 3)) {
					bad = 1;
					printf("  upscale mismatch at %d,%d\n", x, y);
					break;
				}
			}
		printf("  Draw luma %.3f sd %.3f\n", m, sd);
		if (!(m > 0.04 && sd > 0.03))
			snprintf(why, sizeof(why), "Draw frame looks blank (luma %.3f sd %.3f)", m, sd);
		else if (bad)
			snprintf(why, sizeof(why), "Upscale is not the nearest internal texel");
	}
	write_ppm(&fd, "compile_draw");
	write_ppm(&fu, "compile_up");
	frame_free(&fd);
	frame_free(&fu);
	if (*why) {
		printf("FAIL %s: %s\n", c, why);
		fails++;
		return;
	}
	printf("PASS %s\n", c);
}


/* resize: the defaults are 1080p and Pixel 480; 1080p takes effect within two frames and draws a healthy frame at 1920x1080; each Pixel setting
 * (320 / 640 / 480) renders at its size inside (og_state iw x ih) with a healthy first frame, no NaN/Inf */
static void case_resize(void)
{
	const char *c = "resize";
	obs_data_t *dd = obs_get_source_defaults("overgrowth_source");
	int def1080 = dd && !strcmp(obs_data_get_string(dd, "resolution"), "1080p") &&
		      !strcmp(obs_data_get_string(dd, "pixel"), "480");
	obs_data_release(dd);
	obs_source_t *s = make_source("og_resize", "gully", NULL);
	if (!def1080)
		FAILF(c, "defaults: want Resolution 1080p and Pixel 480 (an integer 4x)");
	frame f = run_frames(s, 120);
	frame_free(&f);
	compile_failed = 0;
	set_str(s, "resolution", "1080p");
	int got = -1;
	for (int n = 1; n <= 2 && got < 0; n++) {
		wait_tick();
		if (obs_source_get_width(s) == 1920 && obs_source_get_height(s) == 1080)
			got = n;
	}
	if (got < 0)
		FAILF(c, "size %ux%u two frames after the switch (want 1920x1080)", obs_source_get_width(s),
		      obs_source_get_height(s));
	f = step(s, 1, NULL);
	double m;
	int nc;
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (!f.rgb || f.w != 1920 || f.h != 1080)
		FAILF(c, "next frame %dx%d not read back at 1920x1080", f.w, f.h);
	if (!frame_ok(&f, &m, &nc))
		FAILF(c, "1080p frame luma %.3f colours %d", m, nc);
	write_ppm(&f, "resize_1080p");
	printf("  1920x1080 after %d frame(s); next frame luma %.3f colours %d\n", got, m, nc);
	static const struct {
		const char *px;
		int iw, ih;
	} PX[] = {{"320", 320, 180}, {"640", 640, 360}, {"480", 480, 270}};
	for (int k = 0; k < 3; k++) {
		set_str(s, "pixel", PX[k].px);
		frame_free(&f);
		wait_tick();
		f = render_ex(s, 1, 1, NULL);
		og_state st = get_state(s);
		if (st.iw != PX[k].iw || st.ih != PX[k].ih)
			FAILF(c, "pixel %s renders %dx%d inside (want %dx%d)", PX[k].px, st.iw, st.ih, PX[k].iw, PX[k].ih);
		if (compile_failed)
			FAILF(c, "%s", last_fail);
		if (!f.rgb || f.w != 1920 || f.h != 1080)
			FAILF(c, "pixel %s: frame %dx%d not read back at 1920x1080", PX[k].px, f.w, f.h);
		if (f.nan)
			FAILF(c, "pixel %s: %d NaN/Inf channels", PX[k].px, f.nan);
		if (!frame_ok(&f, &m, &nc))
			FAILF(c, "pixel %s: first frame luma %.3f colours %d", PX[k].px, m, nc);
		printf("  pixel %s -> %dx%d inside; first frame luma %.3f colours %d\n", PX[k].px, st.iw, st.ih, m, nc);
	}
	printf("PASS %s\n", c);
out:
	frame_free(&f);
	obs_source_release(s);
}

/* hide_show: deactivated for 60 frames, the first frame back is healthy (no stale or NaN frame) */
static void case_hide_show(void)
{
	const char *c = "hide_show";
	obs_source_t *s = make_source("og_hide", "dunes", NULL);
	obs_set_output_source(0, s);
	frame f240 = run_frames(s, 240), back = {0};
	double m240 = luma_stats(&f240, NULL);
	obs_set_output_source(0, NULL); /* deactivated, not drawn, for 60 frames */
	for (int n = 0; n < 60; n++)
		wait_tick();
	obs_set_output_source(0, s);
	wait_tick();
	back = render_ex(s, 1, 1, NULL); /* float readback: NaN shows */
	if (!back.rgb)
		FAILF(c, "first frame back not read back");
	double mb;
	int nc;
	int ok = frame_ok(&back, &mb, &nc);
	printf("  frame 240 luma %.3f, first frame back %.3f (colours %d), NaN/Inf channels %d\n", m240, mb, nc, back.nan);
	if (!ok)
		FAILF(c, "first frame back luma %.3f colours %d", mb, nc);
	if (fabs(mb - m240) > 0.1)
		FAILF(c, "first frame back luma %.3f vs frame 240's %.3f (more than 0.1 apart)", mb, m240);
	if (back.nan)
		FAILF(c, "%d NaN/Inf channels in the first frame back", back.nan);
	printf("PASS %s\n", c);
out:
	obs_set_output_source(0, NULL);
	frame_free(&f240);
	frame_free(&back);
	obs_source_release(s);
}

/* budget (FAIL over DRAW_BUDGET_MS; OG_NO_BUDGET=1 skips it). Per place, at Pixel 480 (480x270) and 640 (640x360):
 *   draw: the Draw technique alone (the direct effect path of `compile`, the place's state at t = 10),
 *     the best of 8 batches of 60 frames back to back, wall time per frame with each batch's last read
 *     back: the GPU cost; the DRAW_BUDGET_MS bound is on 480x270;
 *   source: median of frames 31-150 of a source at that Pixel, 720p output, draw + upscale + 720p readback
 *     (CPU frame build included): informational. OG_BUDGET_DRAW_ONLY=1 skips it (prints 0).
 * OG_BUDGET_PLACES=<id,...> times only those places; OG_BUDGET_WEATHER=<0..4> draws that weather (default clear). */
/* OG_BUDGET_PLACES=<id,id,...> times only those places (all when unset) */
static int budget_place(int p)
{
	const char *l = getenv("OG_BUDGET_PLACES");
	if (!l || !*l)
		return 1;
	size_t n = strlen(place_id(p));
	for (const char *q = strstr(l, place_id(p)); q; q = strstr(q + 1, place_id(p)))
		if ((q == l || q[-1] == ',') && (q[n] == 0 || q[n] == ','))
			return 1;
	return 0;
}

static double budget_draw(pixel_fx *fx, gs_texrender_t *td, int place, int w, int h)
{
	og_wstate s;
	const char *wx = getenv("OG_BUDGET_WEATHER"); /* e.g. 4: time the Draw under Petals */
	pixel_state(&s, (float)place, 1, 1, wx && *wx ? (float)atof(wx) : 0.0f, 10.0);
	pixel_upload(fx, &s, w, h);
	frame f = {0};
	pixel_pass(fx->e, "Draw", td, w, h, &f); /* warm */
	frame_free(&f);
	/* the best of 8 batches of 60: the GPU clock and other GPU work vary from run to run */
	const int N = 60;
	double ms = 1e9;
	for (int b = 0; b < 8; b++) {
		uint64_t t0 = os_gettime_ns();
		for (int i = 0; i < N; i++)
			pixel_pass(fx->e, "Draw", td, w, h, i == N - 1 ? &f : NULL);
		double m = (os_gettime_ns() - t0) / 1e6 / N;
		ms = m < ms ? m : ms;
		frame_free(&f);
	}
	return ms;
}

static double budget_source(int place, const char *px)
{
	obs_data_t *x = obs_data_create();
	obs_data_set_string(x, "pixel", px);
	obs_source_t *s = make_source("og_budget", place_id(place), x);
	obs_data_release(x);
	double t[120];
	int nt = 0;
	for (int n = 1; n <= 150; n++) {
		double ms = 0;
		wait_tick();
		frame f = render_ex(s, n > 30, 0, &ms);
		if (n > 30)
			t[nt++] = ms;
		frame_free(&f);
	}
	obs_source_release(s);
	return median(t, nt);
}

static void case_budget(void)
{
	const char *c = "budget";
	if (getenv("OG_NO_BUDGET") && *getenv("OG_NO_BUDGET") && strcmp(getenv("OG_NO_BUDGET"), "0")) {
		printf("SKIP %s (OG_NO_BUDGET)\n", c);
		return;
	}
	static double draw[OG_NPLACES][2];
	char path[1200];
	snprintf(path, sizeof(path), "%s/effects/pixel.effect", data_dir);
	pixel_fx fx = {0};
	char *err = NULL;
	obs_enter_graphics();
	fx.e = gs_effect_create_from_file(path, &err);
	int ok = fx.e && og_pixel_textures(&fx);
	if (ok) {
		gs_texrender_t *td = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		gs_blend_state_push();
		gs_enable_blending(false);
		enum gs_cull_mode cull = gs_get_cull_mode();
		gs_set_cull_mode(GS_NEITHER);
		for (int p = 0; p < OG_NPLACES; p++) {
			if (!budget_place(p))
				continue;
			draw[p][0] = budget_draw(&fx, td, p, 480, 270);
			draw[p][1] = budget_draw(&fx, td, p, 640, 360);
		}
		gs_set_cull_mode(cull);
		gs_blend_state_pop();
		gs_texrender_destroy(td);
		og_pixel_textures_destroy(&fx);
	}
	gs_effect_destroy(fx.e);
	obs_leave_graphics();
	bfree(err);
	if (!ok) {
		printf("FAIL budget: pixel.effect did not load for timing\n");
		fails++;
		return;
	}
	int over = 0;
	double worst = 0;
	int worst_p = 0;
	printf("  ms per frame. draw = Draw alone (GPU, back to back); source = draw + upscale + 720p readback, median\n");
	printf("  place          draw 480  draw 640  source 480  source 640   (bound %.1f ms on draw 480)\n",
	       DRAW_BUDGET_MS);
	int draw_only = getenv("OG_BUDGET_DRAW_ONLY") && strcmp(getenv("OG_BUDGET_DRAW_ONLY"), "0");
	for (int p = 0; p < OG_NPLACES; p++) {
		if (!budget_place(p))
			continue;
		double s4 = draw_only ? 0 : budget_source(p, "480"), s6 = draw_only ? 0 : budget_source(p, "640");
		int o = draw[p][0] > DRAW_BUDGET_MS;
		printf("  %-13s %8.2f%s %8.2f  %10.2f  %10.2f\n", place_id(p), draw[p][0], o ? "*" : " ", draw[p][1], s4,
		       s6);
		over += o;
		if (draw[p][0] > worst) {
			worst = draw[p][0];
			worst_p = p;
		}
	}
	if (over) {
		printf("FAIL %s: %d of %d places over %.1f ms at 480x270 (worst %s %.2f ms)\n", c, over, OG_NPLACES,
		       DRAW_BUDGET_MS, place_id(worst_p), worst);
		fails++;
	} else
		printf("PASS %s (worst %s %.2f ms)\n", c, place_id(worst_p), worst);
}

/* long_run: Journey with the kick pattern at Music 100 for OG_LONG_FRAMES (default 20000) frames: Journey
 * changes the place, the brightest of the last 120 frames is healthy, bmem is checked at shutdown */
static void case_long_run(void)
{
	const char *c = "long_run";
	int frames = getenv("OG_LONG_FRAMES") ? atoi(getenv("OG_LONG_FRAMES")) : 20000;
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "music", 100);
	obs_source_t *s = make_source("og_long", "journey", x);
	obs_data_release(x);
	feed(s, "kick120");
	compile_failed = 0;
	int changes = 0, last_place = get_state(s).place;
	double best_m = -1;
	int best_n = 0;
	frame f = {0}, best = {0};
	for (int n = 1; n <= frames; n++) {
		frame_free(&f);
		f = step(s, n > frames - 120, NULL);
		if (f.rgb) {
			double m = luma_stats(&f, NULL);
			if (m > best_m) {
				best_m = m;
				best_n = n;
				frame_free(&best);
				best = f;
				f.rgb = NULL;
			}
		}
		if (n % 60 == 0) {
			og_state st = get_state(s);
			if (st.place != last_place) {
				changes++;
				last_place = st.place;
			}
		}
	}
	feed(s, "off");
	og_state st = get_state(s);
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (!best.rgb)
		FAILF(c, "last frames not read back");
	double m;
	int nc;
	int ok = frame_ok(&best, &m, &nc);
	write_ppm(&best, "long_run_last");
	printf("  %d frames (OG_SEED=%s), %d Journey place changes, now %s (journey %d), camZ %.1f; brightest of the "
	       "last 120: frame %d luma %.3f colours %d\n",
	       frames, OG_SEED_VALUE, changes, st.place >= 0 ? place_id(st.place) : "?", st.journey, st.camZ, best_n, m,
	       nc);
	if (!ok)
		FAILF(c, "brightest of the last 120 frames: luma %.3f colours %d", m, nc);
	if (changes < 1)
		FAILF(c, "Journey never changed the place over %d frames", frames);
	printf("PASS %s (bmem checked at shutdown)\n", c);
out:
	frame_free(&f);
	frame_free(&best);
	obs_source_release(s);
}

/* sweep (diagnostic, only when named): luma and colours every 30 frames of one place (OG_SWEEP_PLACE, default
 * old_growth, or journey) over OG_SWEEP_FRAMES (default 3600), with the kick pattern when OG_SWEEP_AUDIO=1, at
 * OG_SWEEP_SPEED; OG_SWEEP_TIME / _SEASON / _WEATHER set those settings */
static void case_sweep(void)
{
	const char *place = getenv("OG_SWEEP_PLACE") ? getenv("OG_SWEEP_PLACE") : "old_growth";
	int frames = getenv("OG_SWEEP_FRAMES") ? atoi(getenv("OG_SWEEP_FRAMES")) : 3600;
	int fed = getenv("OG_SWEEP_AUDIO") && atoi(getenv("OG_SWEEP_AUDIO"));
	/* OG_SWEEP_SNAP=n: also snap every n-th frame (sweep_<place>_f<frame>.ppm), e.g. 1 for a motion strip */
	int snap_every = getenv("OG_SWEEP_SNAP") ? atoi(getenv("OG_SWEEP_SNAP")) : 0;
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "music", 100);
	if (getenv("OG_SWEEP_SPEED"))
		obs_data_set_double(x, "speed", atof(getenv("OG_SWEEP_SPEED")));
	if (getenv("OG_SWEEP_TIME"))
		obs_data_set_string(x, "time", getenv("OG_SWEEP_TIME"));
	if (getenv("OG_SWEEP_SEASON"))
		obs_data_set_string(x, "season", getenv("OG_SWEEP_SEASON"));
	if (getenv("OG_SWEEP_WEATHER"))
		obs_data_set_string(x, "weather", getenv("OG_SWEEP_WEATHER"));
	obs_source_t *s = make_source("og_sweep", place, x);
	obs_data_release(x);
	if (fed)
		feed(s, "kick120");
	int low = 0, n30 = 0;
	double lmin = 1, lmax = 0;
	for (int n = 1; n <= frames; n++) {
		int snap = snap_every > 0 && n % snap_every == 0;
		frame f = step(s, n % 30 == 0 || snap, NULL);
		if (f.rgb && snap) {
			char nm[96];
			snprintf(nm, sizeof(nm), "sweep_%s_f%05d", place, n);
			write_ppm(&f, nm);
		}
		if (f.rgb && n % 30 == 0) {
			double m;
			int nc;
			int bad = !frame_ok(&f, &m, &nc);
			og_state st = get_state(s);
			low += bad;
			n30++;
			lmin = m < lmin ? m : lmin;
			lmax = m > lmax ? m : lmax;
			printf("    sweep %s frame %d place %d->%d camZ %.1f luma %.3f colours %d%s\n", place, n, st.place,
			       st.placeB, st.camZ, m, nc, bad ? "  <- outside the bounds" : "");
			if (bad && low <= 3) {
				char nm[96];
				snprintf(nm, sizeof(nm), "sweep_%s_%d", place, n);
				write_ppm(&f, nm);
			}
		}
		frame_free(&f);
	}
	if (fed)
		feed(s, "off");
	obs_source_release(s);
	printf("INFO sweep %s: %d of %d samples outside the bounds (luma %.3f..%.3f)\n", place, low, n30, lmin, lmax);
}

/* steady (diagnostic, only when named): the consecutive-frame diffs of one place (OG_STEADY_PLACE, default
 * meadow) at OG_STEADY_SPEED (default 1) over OG_STEADY_FRAMES (default 600) after 60 warm frames, no audio:
 * max, 99th percentile and median, and the max of each 240-frame window */
static void case_steady(void)
{
	const char *place = getenv("OG_STEADY_PLACE") ? getenv("OG_STEADY_PLACE") : "meadow";
	int frames = getenv("OG_STEADY_FRAMES") ? atoi(getenv("OG_STEADY_FRAMES")) : 600;
	obs_data_t *x = obs_data_create();
	if (getenv("OG_STEADY_SPEED"))
		obs_data_set_double(x, "speed", atof(getenv("OG_STEADY_SPEED")));
	obs_source_t *s = make_source("og_steady_diag", place, x);
	obs_data_release(x);
	double *d = malloc(sizeof(double) * (size_t)frames), wmax = 0;
	frame prev = run_frames(s, 60);
	for (int n = 0; n < frames; n++) {
		frame f = step(s, 1, NULL);
		d[n] = frame_diff(&prev, &f);
		diff_log("steady", n + 1, d[n], s, &prev, &f);
		wmax = d[n] > wmax ? d[n] : wmax;
		if ((n + 1) % 240 == 0) {
			printf("    frames %d-%d: max %.4f\n", n - 238, n + 1, wmax);
			wmax = 0;
		}
		frame_free(&prev);
		prev = f;
	}
	frame_free(&prev);
	obs_source_release(s);
	qsort(d, (size_t)frames, sizeof(double), cmp_dbl);
	printf("INFO steady %s speed %s: max %.4f p99 %.4f median %.4f over %d frames\n", place,
	       getenv("OG_STEADY_SPEED") ? getenv("OG_STEADY_SPEED") : "1", d[frames - 1], d[frames * 99 / 100],
	       d[frames / 2], frames);
	free(d);
}

/* a state list from env var <name>: "place,time,season,weather,t[;...]" or "@file" (one state per line) */
static const char *state_list(const char *name)
{
	static char sbuf[16384];
	const char *list = getenv(name);
	if (!list || !*list)
		return NULL;
	if (list[0] == '@') {
		FILE *sf = fopen(list + 1, "rb");
		if (!sf) {
			printf("FAIL %s: cannot read %s\n", name, list + 1);
			fails++;
			return NULL;
		}
		size_t n = sf ? fread(sbuf, 1, sizeof(sbuf) - 1, sf) : 0;
		if (sf)
			fclose(sf);
		sbuf[n] = 0;
		for (char *q = sbuf; *q; q++)
			if (*q == '\n' || *q == '\r')
				*q = ';';
		list = sbuf;
	}
	return list;
}

/* looks (only when named): the source at 1080p output, Pixel 480, frozen at each state of OG_LOOK_STATES (the
 * parity format): look_<i>.ppm at 1920x1080, the size the look is judged at. */
static void case_looks(void)
{
	const char *c = "looks";
	const char *list = state_list("OG_LOOK_STATES");
	if (!list) {
		printf("FAIL %s: set OG_LOOK_STATES\n", c);
		fails++;
		return;
	}
	obs_data_t *x = obs_data_create();
	obs_data_set_string(x, "resolution", "1080p");
	obs_source_t *s = make_source("og_looks", "old_growth", x);
	obs_data_release(x);
	frame f = run_frames(s, 2);
	frame_free(&f);
	compile_failed = 0;
	int i = 0;
	while (list && *list) {
		while (*list == ';')
			list++;
		if (!*list)
			break;
		float a[5] = {0, 1, 1, 0, 0};
		sscanf(list, "%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4]);
		f = view_frame(s, (int)a[0], a[1], (int)a[2], (int)a[3], a[4]);
		if (!f.rgb || f.w != 1920 || f.h != 1080)
			FAILF(c, "state %d not read back at 1920x1080 (%dx%d)", i, f.w, f.h);
		char nm[64];
		snprintf(nm, sizeof(nm), "look_%d", i);
		write_ppm(&f, nm);
		frame_free(&f);
		i++;
		list = strchr(list, ';');
	}
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	printf("PASS %s (%d states)\n", c, i);
out:
	frame_free(&f);
	obs_source_release(s);
}

/* parity (only when named; tools/parity.sh runs it): the source itself, through og_view, at each state of
 * OG_PARITY_STATES ("place,time,season,weather,t[;...]" or "@file", one per line), frozen, Pixel 480, 720p.
 * The Upscale is nearest-texel (checked by `compile`), so the 480x270 Draw is read back from the 1280x720
 * output at each texel's centre: parity_<i>.ppm, to diff against tools/parity.mjs's ref_<i>.png. */
static void case_parity(void)
{
	const char *c = "parity";
	enum { W = 480, H = 270 };
	const char *list = state_list("OG_PARITY_STATES");
	if (!list) {
		printf("FAIL %s: set OG_PARITY_STATES\n", c);
		fails++;
		return;
	}
	obs_source_t *s = make_source("og_parity", "old_growth", NULL);
	frame f = run_frames(s, 2);
	frame_free(&f);
	compile_failed = 0;
	int i = 0;
	while (list && *list) {
		while (*list == ';')
			list++;
		if (!*list)
			break;
		float a[5] = {0, 1, 1, 0, 0};
		sscanf(list, "%f,%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3], &a[4]);
		f = view_frame(s, (int)a[0], a[1], (int)a[2], (int)a[3], a[4]);
		if (!f.rgb)
			FAILF(c, "state %d not read back", i);
		frame d = {W, H, malloc((size_t)W * H * 3), 0};
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				int ox = (int)floor((x + 0.5) * f.w / W), oy = (int)floor((y + 0.5) * f.h / H);
				memcpy(d.rgb + ((size_t)y * W + x) * 3, f.rgb + ((size_t)oy * f.w + ox) * 3, 3);
			}
		char nm[64];
		snprintf(nm, sizeof(nm), "parity_%d", i);
		write_ppm(&d, nm);
		frame_free(&d);
		frame_free(&f);
		i++;
		list = strchr(list, ';');
	}
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	printf("PASS %s (%d states)\n", c, i);
out:
	frame_free(&f);
	obs_source_release(s);
}

/* deriv_orient: the screen-space orientation convention on this backend. A 64x64 test effect drawn the way
 * the Draw pass is drawn (texrender, gs_ortho, gs_draw_sprite) writes R = ddx(uv.x) > 0, G = uv.y,
 * B = ddy(uv.y) > 0. pixel.effect reads uv with y = 0 at the top of the picture (as the reference's canvas
 * is read back); that holds on a backend when readback row 0 has uv.y near 0, and ddx/ddy run along +uv
 * (B and R set everywhere) for any effect that uses derivatives. */
static const char DERIV_EFFECT[] =
	"uniform float4x4 ViewProj;\n"
	"struct VertData { float4 pos : POSITION; float2 uv : TEXCOORD0; };\n"
	"VertData VSDefault(VertData v_in) { VertData o; o.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);"
	" o.uv = v_in.uv; return o; }\n"
	"float4 PSDeriv(VertData v_in) : TARGET { return float4(ddx(v_in.uv.x) > 0.0 ? 1.0 : 0.0, v_in.uv.y,"
	" ddy(v_in.uv.y) > 0.0 ? 1.0 : 0.0, 1.0); }\n"
	"technique Draw { pass { vertex_shader = VSDefault(v_in); pixel_shader = PSDeriv(v_in); } }\n";

static void case_deriv_orient(void)
{
	const char *c = "deriv_orient";
	enum { N = 64 };
	int ok_x = 0, ok_y = 0, top = -1, bottom = -1, read = 0;
	uint8_t mid[4] = {0};
	char *err = NULL;
	obs_enter_graphics();
	gs_effect_t *e = gs_effect_create(DERIV_EFFECT, "og_deriv_orient.effect", &err);
	gs_texrender_t *tr = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	gs_stagesurf_t *stage = gs_stagesurface_create(N, N, GS_RGBA);
	gs_blend_state_push(); /* as the Draw pass draws */
	gs_enable_blending(false);
	/* OBS renders sources with culling off; this case can run before the video thread has drawn a frame
	 * (and set it), and a sprite under gs_ortho's flipped y is back-facing */
	enum gs_cull_mode cull = gs_get_cull_mode();
	gs_set_cull_mode(GS_NEITHER);
	if (e && gs_texrender_begin(tr, N, N)) {
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0.0f, (float)N, 0.0f, (float)N, -100.0f, 100.0f);
		while (gs_effect_loop(e, "Draw"))
			gs_draw_sprite(NULL, 0, N, N);
		gs_texrender_end(tr);
		gs_stage_texture(stage, gs_texrender_get_texture(tr));
		uint8_t *data;
		uint32_t ls;
		if (gs_stagesurface_map(stage, &data, &ls)) {
			read = 1;
			for (int y = 0; y < N; y++)
				for (int x = 0; x < N; x++) {
					const uint8_t *px = data + (size_t)y * ls + x * 4;
					ok_x += px[0] > 127;
					ok_y += px[2] > 127;
				}
			memcpy(mid, data + (size_t)(N / 2) * ls + N / 2 * 4, 4);
			top = data[N / 2 * 4 + 1];
			bottom = data[(size_t)(N - 1) * ls + N / 2 * 4 + 1];
			gs_stagesurface_unmap(stage);
		}
	}
	gs_set_cull_mode(cull);
	gs_blend_state_pop();
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(tr);
	gs_effect_destroy(e);
	obs_leave_graphics();
	if (!e) {
		printf("FAIL %s: test effect did not compile: %s\n", c, err ? err : "(no message)");
		fails++;
		bfree(err);
		return;
	}
	bfree(err);
	printf("  ddx(uv.x) > 0 on %d/%d px, ddy(uv.y) > 0 on %d/%d px; uv.y at readback row 0 = %d/255, row %d = %d/255;"
	       " centre RGBA %d %d %d %d\n",
	       ok_x, N * N, ok_y, N * N, top, N - 1, bottom, mid[0], mid[1], mid[2], mid[3]);
	if (!read || ok_x != N * N || ok_y != N * N || top > 8 || bottom < 247) {
		printf("FAIL %s: want ddx(uv.x) and ddy(uv.y) > 0 everywhere and uv.y = 0 at the top row "
		       "(else the picture is flipped or derivatives run the other way on this backend)\n", c);
		fails++;
		return;
	}
	printf("PASS %s\n", c);
}

/* ------------------------------------------------------------------------------------------ main */

static int case_listed(const char *list, const char *name)
{
	size_t n = strlen(name);
	for (const char *p = list; (p = strstr(p, name)); p += n)
		if ((p == list || p[-1] == ',') && (p[n] == 0 || p[n] == ','))
			return 1;
	return 0;
}

/* ------------------------------------------------------------------------------------------ the controller */

static void pad_in(obs_source_t *s, const char *json)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "json", json);
	proc_handler_call(obs_source_get_proc_handler(s), "og_pad", &cd);
	calldata_free(&cd);
}

static void cue(obs_source_t *s, const char *what)
{
	calldata_t cd = {0};
	calldata_set_string(&cd, "what", what);
	proc_handler_call(obs_source_get_proc_handler(s), "og_cue", &cd);
	calldata_free(&cd);
}

/* pad_jump: every bend and button, applied then released, on old_growth, mushroom and dunes. The camera is pinned
 * (og_view t = 10 every frame) so only the pad moves the picture: 20 frames at rest, the bend for 1.5 s, released
 * for 2 s; no tile's largest one-frame step over JUMP_SHARE of its path (see jumps). The speed bend and surge move
 * nothing while pinned, so they fly unpinned and their per-step rate change (og_state speed_eff) must stay <= 5 %
 * (their share is gated like the rest). Then place_next + season_next + weather_next mashed within 0.5 s, pinned, 6 s. */
#define PAD_RATE_STEP 0.05
static void case_pad_jump(void)
{
	const char *c = "pad_jump";
	static const char *PL[3] = {"old_growth", "mushroom", "dunes"};
	static const struct {
		const char *name, *json, *cue; /* json held for the apply phase (NULL: none), cue sent at its start */
		int fly;
	} B[] = {{"steer_left", "{\"lx\":-1}", NULL, 0},
		 {"steer_right", "{\"lx\":1}", NULL, 0},
		 {"steer_up", "{\"ly\":1}", NULL, 0},
		 {"steer_down", "{\"ly\":-1}", NULL, 0},
		 {"look_left", "{\"rx\":-1}", NULL, 0},
		 {"look_right", "{\"rx\":1}", NULL, 0},
		 {"speed_up", "{\"ry\":1}", NULL, 1},
		 {"speed_down", "{\"ry\":-1}", NULL, 1},
		 {"surge", "{\"surge\":1}", NULL, 1},
		 {"mist", "{\"mist\":1}", NULL, 0},
		 {"bloom", NULL, "bloom", 0},
		 {"flash", NULL, "flash", 0},
		 {"home", "{\"lx\":1,\"ly\":1,\"rx\":1,\"mist\":1}", "home", 0}};
	const int NB = (int)(sizeof(B) / sizeof(B[0]));
	int bad = 0;
	char why[2048] = "";
	double worst_rate = 0;
	const char *dbg = getenv("OG_PAD_DEBUG"); /* <bend>: print that bend's frames (OG_PAD_DEBUG_PLACE: 0..2) */
	int dbg_pl = getenv("OG_PAD_DEBUG_PLACE") ? atoi(getenv("OG_PAD_DEBUG_PLACE")) : 0;
	for (int pi = 0; pi < 3; pi++) {
		for (int bi = 0; bi <= NB; bi++) {
			int mash = bi == NB, fly = !mash && B[bi].fly, home = !mash && !strcmp(B[bi].name, "home");
			if (dbg && (pi != dbg_pl || strcmp(dbg, mash ? "mash" : B[bi].name)))
				continue; /* debugging one bend */
			if (getenv("OG_PAD_ONLY") && !case_listed(getenv("OG_PAD_ONLY"), mash ? "mash" : B[bi].name))
				continue; /* OG_PAD_ONLY=<bend>[,<bend>...]: only those */
			obs_source_t *s = make_source("og_padj", PL[pi], NULL);
			static jumps j;
			memset(&j, 0, sizeof(j));
			for (int n = 1; n <= 20; n++) {
				if (!fly)
					view(s, "{\"t\":10}");
				frame f = step(s, n == 20, NULL);
				if (n == 20 && dbg)
					write_ppm(&f, "paddbg_000");
				if (n == 20)
					jumps_frame(&j, f, 0);
				else
					frame_free(&f);
			}
			og_state s0 = get_state(s);
			double prev_rate = s0.speed_eff, wr = 0, rlo = s0.speed_eff, rhi = s0.speed_eff;
			const int N = mash ? 360 : 210;
			for (int n = 1; n <= N; n++) {
				if (mash) {
					if (n == 1 || n == 13)
						cue(s, "place_next");
					if (n == 5 || n == 17)
						cue(s, "season_next");
					if (n == 9 || n == 29)
						cue(s, "weather_next");
				} else {
					/* home: the bends are held 1.5 s, then Home while still held, released 0.5 s later */
					int apply = home ? n <= 120 : n <= 90;
					if (B[bi].json)
						pad_in(s, apply ? B[bi].json : "{}");
					if (B[bi].cue && n == (home ? 90 : 1))
						cue(s, B[bi].cue);
				}
				if (!fly)
					view(s, "{\"t\":10}");
				frame f = step(s, 1, NULL);
				if (dbg && !strcmp(dbg, mash ? "mash" : B[bi].name) && pi == dbg_pl) {
					og_state ds = get_state(s);
					calldata_t dc = {0};
					proc_handler_call(obs_source_get_proc_handler(s), "og_state", &dc);
					const char *dj = calldata_string(&dc, "json");
					printf("    %3d tile %.4f lift %.3f mist %.4f camZ %.4f cam_y %.4f T %.4f\n", n,
					       tile_max_diff(&j.prev, &f), ds.lift, json_num(dj, "mist", -1), ds.camZ,
					       json_num(dj, "cam_y", -1), ds.T);
					calldata_free(&dc);
					if (n <= 3 || (n >= 88 && n <= 96)) {
						char nm[64];
						snprintf(nm, sizeof(nm), "paddbg_%03d", n);
						write_ppm(&f, nm);
					}
				}
				int dtile = getenv("OG_PAD_DEBUG_TILE") ? atoi(getenv("OG_PAD_DEBUG_TILE")) : 0;
				double l0 = j.L[dtile];
				jumps_frame(&j, f, n);
				if (dbg) /* OG_PAD_DEBUG_TILE=<ty x 8 + tx>: that tile's step each frame */
					printf("    %3d tile[%d] step %.4f\n", n, dtile, j.L[dtile] - l0);
				double r = get_state(s).speed_eff;
				if (prev_rate > 0) {
					double d = fabs(r / prev_rate - 1);
					wr = d > wr ? d : wr;
				}
				prev_rate = r;
				rlo = r < rlo ? r : rlo;
				rhi = r > rhi ? r : rhi;
			}
			double st, pa;
			int at;
			double sh = jumps_share(&j, &st, &pa, &at);
			if (dbg)
				for (int k = 0; k < TILES * TILES; k++)
					if (j.L[k] >= JUMP_MIN_PATH && j.S[k] / j.L[k] >= sh - 1e-9)
						printf("    worst tile x %d y %d\n", k % TILES, k / TILES);
			/* it did something: a pinned bend moved a tile (at >= 0), a flown one bent the rate by 30 %, the mash
			 * changed the place (asked for), the season and the weather */
			og_state s1 = get_state(s);
			int moved = mash ? (s1.placeB != s0.place || s1.pending >= 0) && s1.season != s0.season &&
						   s1.weather != s0.weather
				    : fly ? (rhi >= 1.3 * s0.speed_eff || rlo <= 0.7 * s0.speed_eff)
					  : at >= 0;
			int ok = sh <= JUMP_SHARE && wr <= PAD_RATE_STEP && moved;
			worst_rate = wr > worst_rate ? wr : worst_rate;
			printf("  %-10s %-12s worst share %.3f (tile step %.4f of path %.4f, frame %3d; limit %.2f%s) rate step %.4f "
			       "(rate %.2f..%.2f)  %s\n",
			       PL[pi], mash ? "mash" : B[bi].name, sh, st, pa, at, JUMP_SHARE, fly ? ", flight" : "", wr,
			       rlo, rhi, ok ? "ok" : moved ? "OVER" : "NO EFFECT");
			if (!ok) {
				bad++;
				size_t l = strlen(why);
				snprintf(why + l, sizeof(why) - l, "%s%s %s", bad > 1 ? "; " : "", PL[pi], mash ? "mash" : B[bi].name);
			}
			frame_free(&j.prev);
			obs_source_release(s);
		}
	}
	printf("  worst per-step rate change %.4f (limit %.2f)\n", worst_rate, PAD_RATE_STEP);
	if (bad)
		FAILF(c, "%d jump: %s", bad, why);
	printf("PASS %s\n", c);
out:
	return;
}

/* pad_clamp: steer held for 5 s in flight on old_growth, mushroom, dunes, gully and redwood, full down and then full
 * down-left (the radial dead zone puts a held corner on the unit circle: ~0.71 down, 0.71 left): the camera
 * (og_state cam_y) never goes under the ground bound at its x (og_pad_floor - clearance), and once the stick is fully
 * in (after 1 s) never under og_pad_floor (the bound + clearance); full down does get down to it (within 0.05 u) */
static void case_pad_clamp(void)
{
	const char *c = "pad_clamp";
	static const char *PL[5] = {"old_growth", "mushroom", "dunes", "gully", "redwood"};
	static const char *IN[2] = {"{\"ly\":-1}", "{\"lx\":-1,\"ly\":-1}"};
	for (int pk = 0; pk < 10; pk++) {
		int pi = pk / 2, down_only = !(pk % 2);
		obs_source_t *s = make_source("og_padc", PL[pi], NULL);
		double worst = 1e9, closest = 1e9;
		for (int n = 1; n <= 300; n++) {
			pad_in(s, IN[pk % 2]);
			wait_tick();
			calldata_t cd = {0};
			proc_handler_call(obs_source_get_proc_handler(s), "og_state", &cd);
			const char *jj = calldata_string(&cd, "json");
			double cy = json_num(jj, "cam_y", 0), fl = json_num(jj, "floor", 0);
			calldata_free(&cd);
			double m = cy - fl;
			if (cy < fl - OG_PAD_CLEAR - 1e-4) /* in the ground */
				worst = m < worst ? m : worst;
			if (n > 60) {
				worst = m < worst ? m : worst;
				closest = m < closest ? m : closest;
			}
		}
		printf("  %-10s %-9s camera over the floor: least %.4f u (after 1 s closest %.4f u)\n", PL[pi],
		       down_only ? "down" : "down-left", worst, closest);
		obs_source_release(s);
		if (!(worst >= -1e-3))
			FAILF(c, "%s %s: the camera went %.4f u under the floor", PL[pi], down_only ? "down" : "down-left", -worst);
		if (down_only && !(closest <= 0.05))
			FAILF(c, "%s: steer down never got the camera to the floor (closest %.4f u)", PL[pi], closest);
	}
	printf("PASS %s\n", c);
out:
	return;
}

/* pad_steer_sweep: the controller held at each steer extreme (left, right, up-left, up-right) for OG_SWEEP_SECS
 * (default 30) s of flight in every place (Speed 1, no music). A frame where more than SWEEP_SHARE of the 8 x 8 tiles
 * change by more than SWEEP_TILE (mean absolute difference from the frame before) pops: a card (trunk, crown,
 * sunflower) filled the frame and went. The rest camera pops too where crowns hang over the path (hill country's
 * live oaks and cedars), so each steered flight has a rest flight in lockstep (same place, seed, speed and frames,
 * created together, before the first tick): a steered pop counts only when the rest flight does not pop on that frame
 * or the next. Rest pops are printed per place. The first counted pop of a run is written as
 * sweep_<place>_<extreme>.ppm with the frame before it. */
#define SWEEP_TILE 0.10
#define SWEEP_SHARE 0.5
static int tiles_over(const frame *a, const frame *b, double t)
{
	if (!a->rgb || !b->rgb || a->w != b->w || a->h != b->h)
		return 0;
	int n = 0;
	for (int ty = 0; ty < TILES; ty++)
		for (int tx = 0; tx < TILES; tx++) {
			int x0 = a->w * tx / TILES, x1 = a->w * (tx + 1) / TILES, y0 = a->h * ty / TILES, y1 = a->h * (ty + 1) / TILES;
			long long d = 0;
			for (int y = y0; y < y1; y++) {
				const uint8_t *pa = a->rgb + ((size_t)y * a->w + x0) * 3, *pb = b->rgb + ((size_t)y * b->w + x0) * 3;
				for (int i = 0; i < (x1 - x0) * 3; i++)
					d += abs((int)pa[i] - (int)pb[i]);
			}
			n += (double)d / ((double)(x1 - x0) * (y1 - y0) * 3 * 255.0) > t;
		}
	return n;
}
static int sweep_pop(const frame *a, const frame *b)
{
	return (double)tiles_over(a, b, SWEEP_TILE) / (TILES * TILES) > SWEEP_SHARE;
}

typedef struct {
	int steer_pops, rest_pops, counted, first; /* first counted pop's frame (-1 none) */
	double worst;                              /* the steered flight's worst changed-tile share */
} sweep_result;

/* the steered source s (json held) and its rest twin r, ticked together for warm + n frames; pops measured over the
 * last n. A steered pop on frame f counts unless the rest flight pops on f or f + 1 (the pop is the shader's own). */
static sweep_result sweep_pair(obs_source_t *s, obs_source_t *r, const char *json, int warm, int n, const char *dump)
{
	sweep_result res = {0, 0, 0, -1, 0};
	frame ps = {0}, pr = {0}, held = {0}, held_prev = {0};
	int pending = -1; /* a steered pop waiting for the rest flight's next frame */
	for (int f = 0; f < warm + n; f++) {
		pad_in(s, json);
		pad_in(r, "{}");
		wait_tick();
		int keep = f >= warm - 1;
		frame fs = render(s, keep), fr = render(r, keep);
		int sp = 0, rp = 0;
		if (f >= warm && ps.rgb && pr.rgb) {
			double share = (double)tiles_over(&ps, &fs, SWEEP_TILE) / (TILES * TILES);
			res.worst = share > res.worst ? share : res.worst;
			sp = share > SWEEP_SHARE;
			rp = sweep_pop(&pr, &fr);
			res.steer_pops += sp;
			res.rest_pops += rp;
		}
		if (pending >= 0) { /* the frame after a steered pop: the rest flight popping now excuses it */
			if (!rp) {
				res.counted++;
				if (res.first < 0) {
					res.first = pending;
					if (dump) {
						char nm[200];
						snprintf(nm, sizeof(nm), "%s_before", dump);
						write_ppm(&held_prev, nm);
						write_ppm(&held, dump);
					}
				}
			}
			pending = -1;
			frame_free(&held);
			frame_free(&held_prev);
		}
		if (sp && !rp) { /* keep the pair for the dump until the next frame decides */
			pending = f - warm;
			held_prev = ps;
			held = (frame){fs.w, fs.h, NULL, 0};
			if (fs.rgb) {
				held.rgb = malloc((size_t)fs.w * fs.h * 3);
				memcpy(held.rgb, fs.rgb, (size_t)fs.w * fs.h * 3);
			}
			ps.rgb = NULL;
		}
		frame_free(&ps);
		frame_free(&pr);
		ps = fs;
		pr = fr;
	}
	if (pending >= 0) { /* a pop on the last frame: no next rest frame to excuse it */
		res.counted++;
		if (res.first < 0)
			res.first = pending;
	}
	frame_free(&held);
	frame_free(&held_prev);
	frame_free(&ps);
	frame_free(&pr);
	return res;
}

static void case_pad_steer_sweep(void)
{
	const char *c = "pad_steer_sweep";
	static const char *EX[4] = {"{\"lx\":-1}", "{\"lx\":1}", "{\"lx\":-0.7071,\"ly\":0.7071}", "{\"lx\":0.7071,\"ly\":0.7071}"};
	static const char *EN[4] = {"left", "right", "up_left", "up_right"};
	double secs = getenv("OG_SWEEP_SECS") ? atof(getenv("OG_SWEEP_SECS")) : 30.0;
	int n = (int)(secs * 60), bad = 0;
	char first[200] = "";
	for (int pi = 0; pi < OG_NPLACES; pi++) {
		const char *pl = place_id(pi);
		if (getenv("OG_SWEEP_PLACE") && strcmp(getenv("OG_SWEEP_PLACE"), pl))
			continue;
		int rest_total = 0;
		printf("  %-13s", pl);
		for (int e = 0; e < 4; e++) {
			char dump[100];
			snprintf(dump, sizeof(dump), "sweep_%s_%s", pl, EN[e]);
			/* created together before the first tick: identical flights but for the stick */
			obs_source_t *s = make_source("og_sweep", pl, NULL), *r = make_source("og_sweep_rest", pl, NULL);
			/* 1.5 s for the stick's ease, then the hold */
			sweep_result res = sweep_pair(s, r, EX[e], 90, n, dump);
			obs_source_release(s);
			obs_source_release(r);
			rest_total += res.rest_pops;
			printf("  %s %.2f (%d pops, %d of them the rest flight's too)", EN[e], res.worst, res.steer_pops,
			       res.steer_pops - res.counted);
			if (res.counted) {
				printf(" COUNTED %d, first frame %d", res.counted, res.first);
				if (!first[0])
					snprintf(first, sizeof(first), "%s %s: %d pops the rest flight does not have (frame %d)", pl, EN[e],
						 res.counted, res.first);
				bad += res.counted;
			}
		}
		printf("  | rest pops %d\n", rest_total);
	}
	printf("  (share = the worst steered frame's tiles changed by > %.2f; a pop is > %.2f)\n", SWEEP_TILE, SWEEP_SHARE);
	if (bad)
		FAILF(c, "%d steered pops the rest flight does not have; first: %s", bad, first);
	printf("PASS %s\n", c);
out:
	return;
}

/* pad_rest: two sources flown in lockstep (created together), one sent og_pad {} every frame (and once a key with
 * only unknown names): 600 frames, with a weather change on both at frame 200, bit-identical */
static void case_pad_rest(void)
{
	const char *c = "pad_rest";
	obs_source_t *a = make_source("og_rest_a", "old_growth", NULL), *b = make_source("og_rest_b", "old_growth", NULL);
	int diff_at = -1;
	for (int n = 1; n <= 600 && diff_at < 0; n++) {
		pad_in(b, n == 50 ? "{\"nope\":1}" : "{}");
		if (n == 200) {
			set_str(a, "weather", "rain");
			set_str(b, "weather", "rain");
		}
		wait_tick();
		frame fa = render(a, 1), fb = render(b, 1);
		if (fa.w != fb.w || fa.h != fb.h || memcmp(fa.rgb, fb.rgb, (size_t)fa.w * fa.h * 3))
			diff_at = n;
		frame_free(&fa);
		frame_free(&fb);
	}
	obs_source_release(a);
	obs_source_release(b);
	printf("  600 frames: %s\n", diff_at < 0 ? "bit-identical" : "differ");
	if (diff_at >= 0)
		FAILF(c, "frames differ from frame %d", diff_at);
	printf("PASS %s\n", c);
out:
	return;
}

/* gamepad: Overgrowth's own reader thread in the real libobs with no pad (macOS: its start / stop are looked up in
 * the bundle; Windows exports neither, so it prints SKIP). A fake global pad_owner answers "" (free: asked at
 * once and every 500 ms, SDL up) and then "recur" (the reader steps aside); stop joins at once, also mid-pump in 20
 * quick start / stop cycles. */
static volatile long owner_calls;
static const char *owner_answer = "";
static void fake_pad_owner(void *data, calldata_t *cd)
{
	(void)data;
	os_atomic_inc_long(&owner_calls);
	calldata_set_string(cd, "name", owner_answer);
}

static void case_gamepad(void)
{
	const char *c = "gamepad";
	void (*start)(void) = (void (*)(void))os_dlsym(obs_get_module_lib(og_mod), "og_gamepad_start");
	void (*stop)(void) = (void (*)(void))os_dlsym(obs_get_module_lib(og_mod), "og_gamepad_stop");
	if (!start || !stop) {
		printf("SKIP %s (the reader's start / stop are not exported here: not run)\n", c);
		return;
	}
	static int registered;
	if (!registered) {
		proc_handler_add(obs_get_proc_handler(), "void pad_owner(out string name)", fake_pad_owner, NULL);
		registered = 1;
	}
	/* free: asked at once, then every 500 ms */
	owner_answer = "";
	os_atomic_set_long(&owner_calls, 0);
	start();
	os_sleep_ms(1100);
	uint64_t t0 = os_gettime_ns();
	stop();
	double stop_ms = (os_gettime_ns() - t0) / 1e6;
	long calls = os_atomic_load_long(&owner_calls);
	if (calls < 2 || calls > 4)
		FAILF(c, "pad_owner asked %ld times in 1.1 s, want 2..4 (at once and every 500 ms)", calls);
	if (stop_ms > 100)
		FAILF(c, "stop took %.1f ms to join, want <= 100", stop_ms);
	/* owned by another plugin: the reader steps aside */
	owner_answer = "recur";
	os_atomic_set_long(&pad_steps_aside, 0);
	start();
	os_sleep_ms(700);
	stop();
	if (os_atomic_load_long(&pad_steps_aside) < 1)
		FAILF(c, "with pad_owner answering \"recur\" the reader did not step aside");
	/* quick start / stop: the join never waits on a sleeping pump */
	owner_answer = "";
	t0 = os_gettime_ns();
	for (int i = 0; i < 20; i++) {
		start();
		os_sleep_ms((uint32_t)(i * 3));
		stop();
	}
	double cyc_ms = (os_gettime_ns() - t0) / 1e6;
	if (cyc_ms > 20 * 30 + 2000)
		FAILF(c, "20 start / stop cycles took %.0f ms", cyc_ms);
	printf("PASS %s (pad_owner asked %ld times in 1.1 s, stop joined in %.1f ms, 20 cycles in %.0f ms)\n", c, calls,
	       stop_ms, cyc_ms);
out:
	stop();
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: %s <overgrowth.plugin|dll> <out_dir> [case[,case...]]\n", argv[0]);
		return 2;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	const char *plugin = argv[1], *only = argc > 3 ? argv[3] : NULL;
	out_dir = argv[2];
#ifdef _WIN32
	_putenv_s("OG_FIXED_DT", FIXED_DT);
	_putenv_s("OG_SEED", OG_SEED_VALUE);
#else
	setenv("OG_FIXED_DT", FIXED_DT, 1);
	setenv("OG_SEED", OG_SEED_VALUE, 1);
#endif
	os_mkdirs(out_dir);
	base_set_log_handler(log_handler, NULL);
	pthread_mutex_init(&ui_mutex, NULL);
	ui_thread = pthread_self();
	char cfg[1024];
	snprintf(cfg, sizeof(cfg), "%s/obs-config", out_dir);
	os_mkdirs(cfg);
	if (!obs_startup("en-US", cfg, NULL)) {
		printf("FAIL obs_startup\n");
		return 1;
	}
	obs_set_ui_task_handler(ui_handler);
#ifdef _WIN32
	const char *root = getenv("OBS_ROOT");
	if (!root) {
		printf("FAIL: set OBS_ROOT to the OBS folder (the one containing bin/ and data/)\n");
		return 1;
	}
	char dp[1024];
	snprintf(dp, sizeof(dp), "%s/data/libobs/", root);
	obs_add_data_path(dp);
#else
	obs_add_data_path(OBS_APP "/Frameworks/libobs.framework/Versions/A/Resources/");
#endif
	struct obs_audio_info ai = {.samples_per_sec = 48000, .speakers = SPEAKERS_STEREO};
	obs_reset_audio(&ai);
	struct obs_video_info vi = {0};
#ifdef _WIN32
	vi.graphics_module = "libobs-d3d11";
#else
	vi.graphics_module = OBS_APP "/Frameworks/libobs-opengl.dylib";
#endif
	vi.fps_num = 60;
	vi.fps_den = 1;
	vi.base_width = vi.output_width = CANVAS_W;
	vi.base_height = vi.output_height = CANVAS_H;
	vi.output_format = VIDEO_FORMAT_NV12;
	vi.colorspace = VIDEO_CS_709;
	vi.range = VIDEO_RANGE_PARTIAL;
	vi.scale_type = OBS_SCALE_BICUBIC;
	vi.gpu_conversion = true;
	if (obs_reset_video(&vi) != OBS_VIDEO_SUCCESS) {
		printf("FAIL obs_reset_video\n");
		return 1;
	}
	char bin[1024], data[1024];
#ifdef _WIN32
	/* libobs names a module after the text past the last '/', as OBS's own loader passes it */
	snprintf(bin, sizeof(bin), "%s", plugin);
	snprintf(data, sizeof(data), "%s", getenv("OG_DATA") ? getenv("OG_DATA") : "data");
	for (char *q = bin; *q; q++)
		if (*q == '\\')
			*q = '/';
	for (char *q = data; *q; q++)
		if (*q == '\\')
			*q = '/';
#else
	snprintf(bin, sizeof(bin), "%s/Contents/MacOS/overgrowth", plugin);
	snprintf(data, sizeof(data), "%s/Contents/Resources", plugin);
#endif
	snprintf(data_dir, sizeof(data_dir), "%s", data);
	obs_module_t *mod = NULL;
	int r = obs_open_module(&mod, bin, data);
	if (r != MODULE_SUCCESS || !obs_init_module(mod)) {
		printf("FAIL load %s (%d)\n", bin, r);
		return 1;
	}
	og_mod = mod;

	gate_start();
	static const struct {
		const char *name;
		void (*fn)(void);
	} cases[] = {{"migrate", case_migrate},
		     {"deriv_orient", case_deriv_orient},
		     {"places_render", case_places_render},
		     {"places_distinct", case_places_distinct},
		     {"axes", case_axes},
		     {"growin", case_growin},
		     {"place_spam", case_place_spam},
		     {"drift", case_drift},
		     {"glide", case_glide},
		     {"drift_rt", case_drift_rt},
		     {"glide_chain", case_glide_chain},
		     {"hotkey_latency", case_hotkey_latency},
		     {"band_rt", case_band_rt},
		     {"hotkey_journey", case_hotkey_journey},
		     {"glide_drift", case_glide_drift},
		     {"drift_birds", case_drift_birds},
		     {"far_z", case_far_z},
		     {"silent", case_silent},
		     {"audio", case_audio},
		     {"resize", case_resize},
		     {"hide_show", case_hide_show},
		     {"budget", case_budget},
		     {"long_run", case_long_run},
		     {"sweep", case_sweep},
		     {"steady", case_steady},
		     {"compile", case_compile},
		     {"parity", case_parity},
		     {"looks", case_looks},
		     {"pad_jump", case_pad_jump},
		     {"pad_clamp", case_pad_clamp},
		     {"pad_rest", case_pad_rest},
		     {"pad_steer_sweep", case_pad_steer_sweep},
		     {"gamepad", case_gamepad}};
	int ran = 0;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		if ((!strcmp(cases[i].name, "sweep") || !strcmp(cases[i].name, "steady") || !strcmp(cases[i].name, "compile") ||
		     !strcmp(cases[i].name, "parity") || !strcmp(cases[i].name, "looks")) &&
		    !(only && case_listed(only, cases[i].name)))
			continue; /* diagnostic: only when named */
		if (only && !case_listed(only, cases[i].name) &&
		    !(!strcmp(cases[i].name, "places_render") && case_listed(only, "places_distinct")))
			continue;
		uint64_t t0 = os_gettime_ns();
		cases[i].fn();
		if (getenv("OG_VERBOSE"))
			printf("  (%s took %.1f s)\n", cases[i].name, (os_gettime_ns() - t0) / 1e9);
		ran++;
	}
	if (!ran) {
		printf("FAIL: unknown case %s\n", only);
		fails++;
	}
	printf("ticks %ld\n", ticks_total);
	for (int p = 0; p < OG_NPLACES; p++)
		frame_free(&place_frames[p]);

	obs_set_output_source(0, NULL);
	gate_stop();
	ui_drain();
	obs_shutdown();
	os_sem_destroy(gate_arrived); /* after the video thread has gone */
	os_sem_destroy(gate_permit);
	long leaks = bnum_allocs();
	if (leaks > HOST_BASE_ALLOCS) {
		printf("FAIL shutdown: %ld bmem allocations left after obs_shutdown, want %d\n", leaks,
		       HOST_BASE_ALLOCS);
		fails++;
	}
	printf(fails ? "OVERGROWTH HOST TEST FAILED (%d)\n" : "OVERGROWTH HOST TEST PASSED\n", fails);
	return fails ? 1 : 0;
}
