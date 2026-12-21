/* og_host_test — loads overgrowth.plugin into the real libobs (throwaway config, 1280x720 canvas; OpenGL on
 * macOS, D3D11 on Windows) and checks the source frame by frame. Windows: set OBS_ROOT to the OBS folder (the
 * one holding bin/ and data/), OG_DATA to the plugin's data dir, and run it from OBS's bin/64bit. Skeleton from Recur's tools/recur_host_test.c.
 *
 *   og_host_test <overgrowth.plugin|dll> <out_dir> [case[,case...]]
 *
 * Prints `PASS <case>` or `FAIL <case>: why` per case and exits non-zero on any FAIL. Every source runs
 * with OG_FIXED_DT=0.0166667 (one fixed step per OBS tick) and OG_SEED=1 (a reproducible auto-cycle). The harness waits for each OBS tick before it
 * draws, so consecutive frames are consecutive steps. OG_NO_BUDGET=1 skips `budget` (informational: it prints WARN, never FAIL). Snaps (.ppm) go to
 * <out_dir> for tools/contact.sh. */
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

#define OBS_APP "/Applications/OBS.app/Contents"
#define CANVAS_W 1280
#define CANVAS_H 720
#define HOST_BASE_ALLOCS 2 /* bmem allocations libobs itself leaves after obs_shutdown in this harness */
#define FIXED_DT "0.0166667"
#define OG_SEED_VALUE "1" /* seeds the source's auto-cycle generator: long_run is reproducible */
#define NLOOKS 12
/* no hard cut: during a change, the largest consecutive-frame diff stays within this factor of the largest
 * steady step (40 steady frames, no audio, same detail) of the looks involved. A cut measures 0.1-0.3
 * against steady steps of 0.02-0.04 (grain and the flight's own motion). */
#define STEP_FACTOR 1.25
#define LOOK_BUDGET_MS 8.0
#define TRANS_BUDGET_MS 10.0

static const char *const LOOKS[NLOOKS] = {"frost", "lichen", "roots", "tide", "grass", "canopy",
					  "fern", "oldgrowth", "meadow", "poppy", "iris", "bluebonnet"};

static const char *out_dir;
static char data_dir[1024]; /* the plugin's data dir (effects/ lives here) */
static int compile_failed;
static char last_fail[4096];
static int fails;

static void log_handler(int lvl, const char *fmt, va_list args, void *p)
{
	(void)p;
	char buf[8192];
	vsnprintf(buf, sizeof(buf), fmt, args);
	if (strstr(buf, "[overgrowth] compile failed")) {
		compile_failed = 1;
		snprintf(last_fail, sizeof(last_fail), "%s", buf);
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

static void mean_rgb(const frame *f, double out[3])
{
	double a[3] = {0, 0, 0};
	size_t n = (size_t)f->w * f->h;
	for (size_t i = 0; i < n; i++)
		for (int k = 0; k < 3; k++)
			a[k] += f->rgb[i * 3 + k];
	for (int k = 0; k < 3; k++)
		out[k] = a[k] / (double)n / 255.0;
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

static obs_source_t *make_source(const char *name, const char *look, obs_data_t *extra)
{
	obs_data_t *st = obs_data_create();
	obs_data_set_string(st, "audio_source", ""); /* no audio unless a case feeds it */
	obs_data_set_string(st, "look", look);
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

typedef struct {
	int look_old, look_new, w, h, iw, ih;
	double mix, phase;
} og_state;

static og_state get_state(obs_source_t *s)
{
	og_state r = {-1, -1, 0, 0, 0, 0, -1, -1};
	calldata_t cd = {0};
	proc_handler_call(obs_source_get_proc_handler(s), "og_state", &cd);
	const char *j = calldata_string(&cd, "json");
	if (j)
		sscanf(j, "{\"look_old\":%d,\"look_new\":%d,\"mix\":%lf,\"phase\":%lf,\"w\":%d,\"h\":%d,\"iw\":%d,\"ih\":%d}",
		       &r.look_old, &r.look_new, &r.mix, &r.phase, &r.w, &r.h, &r.iw, &r.ih);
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

/* OG_DIFF_LOG=<min>: prints every consecutive-frame diff at or above <min> (frame, diff, mix, luma before/after) */
static void diff_log(const char *tag, int n, double d, obs_source_t *s, const frame *a, const frame *b)
{
	const char *e = getenv("OG_DIFF_LOG");
	if (!e || !*e || d < atof(e))
		return;
	og_state st = get_state(s);
	printf("    %s frame %d diff %.4f mix %.3f looks %d->%d luma %.4f -> %.4f\n", tag, n, d, st.mix, st.look_old,
	       st.look_new, a->rgb ? luma_stats(a, NULL) : -1.0, b->rgb ? luma_stats(b, NULL) : -1.0);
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

/* the luma window of a healthy frame */
static int luma_ok(const frame *f, double *m, double *sd)
{
	*m = luma_stats(f, sd);
	return *m >= 0.04 && *m <= 0.85 && *sd > 0.05;
}

/* ------------------------------------------------------------------------------------------ steady steps */

/* A look's steady step: the largest consecutive-frame diff over frames 201-240 of a fresh source at the
 * default detail with no audio (no transition). looks_render fills these; steady_of measures on demand. */
static double steady[NLOOKS] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};

/* runs a fresh source of look i for 240 frames; returns the steady step, keeps frames 200 and 240 */
static double steady_run(int i, const char *detail, frame *f200, frame *f240)
{
	obs_data_t *x = NULL;
	if (detail) {
		x = obs_data_create();
		obs_data_set_string(x, "detail", detail);
	}
	obs_source_t *s = make_source("og_look", LOOKS[i], x);
	obs_data_release(x);
	double maxstep = 0;
	frame prev = {0};
	for (int n = 1; n <= 240; n++) {
		frame f = step(s, n >= 200, NULL);
		if (n > 200) {
			double d = frame_diff(&prev, &f);
			diff_log(LOOKS[i], n, d, s, &prev, &f);
			maxstep = d > maxstep ? d : maxstep;
		}
		frame_free(&prev);
		if (n >= 200 && n < 240 && f.rgb) {
			prev.w = f.w;
			prev.h = f.h;
			prev.rgb = malloc((size_t)f.w * f.h * 3);
			memcpy(prev.rgb, f.rgb, (size_t)f.w * f.h * 3);
		}
		if (n == 200 && f200)
			*f200 = f;
		else if (n == 240 && f240)
			*f240 = f;
		else
			frame_free(&f);
	}
	frame_free(&prev);
	obs_source_release(s);
	return maxstep;
}

static double steady_of(int i)
{
	if (steady[i] < 0)
		steady[i] = steady_run(i, NULL, NULL, NULL);
	return steady[i];
}

/* the largest steady step among the looks flagged in seen[] */
static double steady_max(const int *seen, char *names, size_t nn)
{
	double m = 0;
	names[0] = 0;
	for (int i = 0; i < NLOOKS; i++)
		if (seen[i]) {
			double v = steady_of(i);
			m = v > m ? v : m;
			size_t l = strlen(names);
			snprintf(names + l, nn - l, "%s%s %.4f", l ? ", " : "", LOOKS[i], v);
		}
	return m;
}

static void see_looks(obs_source_t *s, int *seen)
{
	og_state st = get_state(s);
	if (st.look_old >= 0 && st.look_old < NLOOKS)
		seen[st.look_old] = 1;
	if (st.look_new >= 0 && st.look_new < NLOOKS)
		seen[st.look_new] = 1;
}

/* ------------------------------------------------------------------------------------------ cases */

static double look_rgb[NLOOKS][3];
static int looks_rendered;

static void case_looks_render(void)
{
	const char *c = "looks_render";
	obs_source_t *s = NULL;
	frame f200 = {0}, f240 = {0};
	printf("  look        luma    sd    diff200-240  max step  mean rgb   (detail standard)\n");
	for (int i = 0; i < NLOOKS; i++) {
		compile_failed = 0;
		double maxstep = steady_run(i, NULL, &f200, &f240); /* steady motion, frames 200-240 */
		steady[i] = maxstep;
		if (compile_failed)
			FAILF(c, "%s: %s", LOOKS[i], last_fail);
		if (!f240.rgb || !f200.rgb)
			FAILF(c, "%s: frames not read back", LOOKS[i]);
		double m, sd, d = frame_diff(&f200, &f240);
		int ok = luma_ok(&f240, &m, &sd);
		mean_rgb(&f240, look_rgb[i]);
		{
			char nm[64];
			snprintf(nm, sizeof(nm), "look_%s", LOOKS[i]);
			write_ppm(&f240, nm);
		}
		printf("  %-10s  %.3f  %.3f  %.4f       %.4f    %.3f %.3f %.3f\n", LOOKS[i], m, sd, d, maxstep, look_rgb[i][0],
		       look_rgb[i][1], look_rgb[i][2]);
		if (!ok)
			FAILF(c, "%s: frame 240 luma %.3f sd %.3f (want 0.04..0.85, sd > 0.05)", LOOKS[i], m, sd);
		if (!(d > 0.004))
			FAILF(c, "%s: frames 200 and 240 differ by %.4f (want > 0.004)", LOOKS[i], d);
		frame_free(&f200);
		frame_free(&f240);
	}
	/* full detail, for the contact sheet's softness comparison */
	static const int FULL_SNAPS[] = {9, 5}; /* poppy, canopy */
	for (int k = 0; k < 2; k++) {
		int i = FULL_SNAPS[k];
		double st = steady_run(i, "full", NULL, &f240);
		double m = 0, sd = 0;
		int ok = f240.rgb && luma_ok(&f240, &m, &sd);
		char nm[64];
		snprintf(nm, sizeof(nm), "look_%s_full", LOOKS[i]);
		write_ppm(&f240, nm);
		printf("  %-10s  full detail: luma %.3f sd %.3f, max step %.4f\n", LOOKS[i], m, sd, st);
		if (!ok)
			FAILF(c, "%s at full detail: frame 240 luma %.3f sd %.3f", LOOKS[i], m, sd);
		frame_free(&f240);
	}
	looks_rendered = 1;
	printf("PASS %s\n", c);
out:
	frame_free(&f200);
	frame_free(&f240);
	obs_source_release(s);
}

static void case_looks_distinct(void)
{
	const char *c = "looks_distinct";
	if (!looks_rendered)
		FAILF(c, "needs looks_render (run it first)");
	double best = 1e9;
	int bi = 0, bj = 0;
	for (int i = 0; i < NLOOKS; i++)
		for (int j = i + 1; j < NLOOKS; j++) {
			double d = 0;
			for (int k = 0; k < 3; k++)
				d += (look_rgb[i][k] - look_rgb[j][k]) * (look_rgb[i][k] - look_rgb[j][k]);
			d = sqrt(d);
			if (d < best) {
				best = d;
				bi = i;
				bj = j;
			}
		}
	printf("  closest pair %s / %s: mean RGB distance %.4f\n", LOOKS[bi], LOOKS[bj], best);
	if (!(best > 0.02))
		FAILF(c, "%s and %s mean RGB differ by %.4f (want > 0.02)", LOOKS[bi], LOOKS[bj], best);
	printf("PASS %s\n", c);
out:;
}

static double trans_median_ms = -1.0;

static void case_transition(void)
{
	const char *c = "transition";
	obs_data_t *x = obs_data_create();
	obs_data_set_double(x, "transition", 4.0);
	obs_source_t *s = make_source("og_trans", "grass", x);
	obs_data_release(x);
	frame prev = run_frames(s, 120);
	double maxd = 0, times[600];
	int nt = 0, settled_at = -1, seen[NLOOKS] = {0};
	set_str(s, "look", "poppy");
	/* 4.2 s after the change, plus a few frames of the steady new look */
	for (int n = 1; n <= 260; n++) {
		double ms = 0;
		wait_tick();
		frame f = render_ex(s, 1, 0, &ms);
		if (n <= 240 && nt < 600)
			times[nt++] = ms;
		double d = frame_diff(&prev, &f);
		diff_log("transition", n, d, s, &prev, &f);
		if (d > maxd)
			maxd = d;
		if (n == 60 || n == 120 || n == 180) {
			char nm[64];
			snprintf(nm, sizeof(nm), "transition_%ds", n / 60);
			write_ppm(&f, nm);
		}
		og_state st = get_state(s);
		see_looks(s, seen);
		if (settled_at < 0 && st.look_old == 9 && st.look_new == 9)
			settled_at = n;
		frame_free(&prev);
		prev = f;
	}
	frame_free(&prev);
	trans_median_ms = median(times, nt);
	char names[256];
	double lim = STEP_FACTOR * steady_max(seen, names, sizeof(names));
	printf("  max consecutive diff %.4f vs limit %.4f (%.2f x steady: %s)\n", maxd, lim, STEP_FACTOR, names);
	printf("  settled on poppy at +%.2f s, transition frame median %.2f ms\n", settled_at / 60.0, trans_median_ms);
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (!(maxd <= lim))
		FAILF(c, "consecutive-frame diff %.4f > %.4f (%.2f x the looks' steady step)", maxd, lim, STEP_FACTOR);
	if (settled_at < 0 || settled_at > 252) /* 4.2 s = 252 ticks */
		FAILF(c, "og_state not look_old == look_new == 9 by +4.2 s (settled at frame %d)", settled_at);
	printf("PASS %s\n", c);
out:
	obs_source_release(s);
}

static obs_hotkey_id next_id = OBS_INVALID_HOTKEY_ID;
static obs_source_t *hk_owner;
static bool hk_enum(void *d, obs_hotkey_id id, obs_hotkey_t *k)
{
	(void)d;
	if (!strcmp(obs_hotkey_get_name(k), "overgrowth.next") &&
	    obs_hotkey_get_registerer_type(k) == OBS_HOTKEY_REGISTERER_SOURCE) {
		obs_weak_source_t *w = obs_hotkey_get_registerer(k);
		obs_source_t *o = obs_weak_source_get_source(w);
		if (o == hk_owner)
			next_id = id;
		obs_source_release(o);
	}
	return true;
}

static void press_next(void)
{
	obs_hotkey_trigger_routed_callback(next_id, true);
	obs_hotkey_trigger_routed_callback(next_id, false);
}

static void case_transition_spam(void)
{
	const char *c = "transition_spam";
	const double T = 4.0;
	obs_data_t *x = obs_data_create();
	obs_data_set_double(x, "transition", T);
	obs_source_t *s = make_source("og_spam", "grass", x);
	obs_data_release(x);
	hk_owner = s;
	next_id = OBS_INVALID_HOTKEY_ID;
	obs_enum_hotkeys(hk_enum, NULL);
	frame prev = run_frames(s, 60);
	double maxd = 0;
	int seen[NLOOKS] = {0};
	see_looks(s, seen);
	int target = (4 + 10) % NLOOKS; /* grass + 10 x next */
	int settled_at = -1, n = 0;
	/* settle bound after the 10th press: the rest of the first transition, then T for the deferred look */
	int bound = (int)llround((T - 0.9 + T + 0.2) * 60.0);
	if (next_id == OBS_INVALID_HOTKEY_ID)
		FAILF(c, "no overgrowth.next hotkey registered for the source");
	obs_hotkey_enable_callback_rerouting(true);
	for (int p = 0; p < 10; p++) {
		press_next();
		for (int k = 0; k < 6; k++) {
			wait_tick();
			frame f = render(s, 1);
			double d = frame_diff(&prev, &f);
			diff_log("spam", p * 6 + k + 1, d, s, &prev, &f);
			see_looks(s, seen);
			if (d > maxd)
				maxd = d;
			frame_free(&prev);
			prev = f;
		}
	}
	/* the 10th press was 6 ticks ago */
	for (n = 7; n <= bound + 120; n++) {
		wait_tick();
		frame f = render(s, 1);
		double d = frame_diff(&prev, &f);
		diff_log("spam+", n, d, s, &prev, &f);
		if (d > maxd)
			maxd = d;
		frame_free(&prev);
		prev = f;
		og_state st = get_state(s);
		see_looks(s, seen);
		if (settled_at < 0 && st.look_old == target && st.look_new == target)
			settled_at = n;
	}
	{
		obs_data_t *cur = obs_source_get_settings(s);
		char names[256];
		double lim = STEP_FACTOR * steady_max(seen, names, sizeof(names));
		printf("  max consecutive diff %.4f vs limit %.4f (%.2f x steady: %s)\n", maxd, lim, STEP_FACTOR, names);
		printf("  settled on %s %.2f s after the 10th press (bound %.2f s), look setting now '%s'\n",
		       LOOKS[target], settled_at / 60.0, bound / 60.0, obs_data_get_string(cur, "look"));
		int wb = !strcmp(obs_data_get_string(cur, "look"), LOOKS[target]);
		obs_data_release(cur);
		if (!(maxd <= lim))
			FAILF(c, "consecutive-frame diff %.4f > %.4f (%.2f x the looks' steady step)", maxd, lim,
			      STEP_FACTOR);
		if (settled_at < 0 || settled_at > bound)
			FAILF(c, "not settled on %s within %.2f s of the 10th press (at %d frames)", LOOKS[target],
			      bound / 60.0, settled_at);
		if (!wb)
			FAILF(c, "the look setting was not written back to %s", LOOKS[target]);
	}
	printf("PASS %s\n", c);
out:
	frame_free(&prev);
	obs_source_release(s);
}

/* phase advance over 600 ticks of a fresh meadow source; -1 when the phase ever fails to increase */
static double phase_run(int fed, double *maxd, int *nonincr)
{
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "music", 100);
	obs_source_t *s = make_source(fed ? "og_audio" : "og_silent", "meadow", x);
	obs_data_release(x);
	if (fed)
		feed(s, "kick120");
	frame prev = {0};
	double p0 = get_state(s).phase, last = p0;
	*nonincr = 0;
	*maxd = 0;
	for (int n = 1; n <= 600; n++) {
		wait_tick();
		frame f = render(s, 1);
		double d = frame_diff(&prev, &f);
		diff_log(fed ? "audio" : "silent", n, d, s, &prev, &f);
		if (d > *maxd)
			*maxd = d;
		frame_free(&prev);
		prev = f;
		double ph = get_state(s).phase;
		if (!(ph > last))
			(*nonincr)++;
		last = ph;
	}
	frame_free(&prev);
	if (fed)
		feed(s, "off");
	obs_source_release(s);
	return last - p0;
}

static double silent_adv = -1.0;

static void case_silent(void)
{
	const char *c = "silent";
	double maxd;
	int nonincr;
	silent_adv = phase_run(0, &maxd, &nonincr);
	printf("  phase advance over 600 frames %.4f (max consecutive diff %.4f)\n", silent_adv, maxd);
	if (nonincr)
		FAILF(c, "phase did not increase on %d of 600 frames", nonincr);
	printf("PASS %s\n", c);
out:;
}

static void case_audio(void)
{
	const char *c = "audio";
	double maxd, sd;
	int nonincr;
	if (silent_adv < 0)
		silent_adv = phase_run(0, &sd, &nonincr);
	double adv = phase_run(1, &maxd, &nonincr);
	/* thin margin (0.0286 vs 0.0294 when written): a change to the flash or the grain may trip this */
	double lim = STEP_FACTOR * steady_of(8); /* meadow, audio off */
	printf("  phase advance %.4f fed vs %.4f silent (x%.2f)\n", adv, silent_adv, adv / silent_adv);
	printf("  max consecutive diff %.4f vs limit %.4f (%.2f x meadow's steady step %.4f, audio off)\n", maxd, lim,
	       STEP_FACTOR, steady_of(8));
	if (!(adv >= 1.4 * silent_adv))
		FAILF(c, "phase advance x%.2f of silent (want >= 1.4)", adv / silent_adv);
	if (!(maxd <= lim))
		FAILF(c, "consecutive-frame diff %.4f > %.4f (%.2f x meadow's steady step)", maxd, lim, STEP_FACTOR);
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
typedef struct {
	gs_effect_t *e;
	gs_texture_t *pal, *par, *pt;
} pixel_fx;

static void pixel_upload(pixel_fx *fx, const og_wstate *s, int w, int h)
{
	static float pal[OG_NRAMPS * OG_RAMP][3], pa[OG_NPARAM][4], pb[OG_NPARAM][4], pt[OG_NPART][4], pf[OG_NPART][4];
	static float pal4[OG_NRAMPS * OG_RAMP * 4], par4[OG_NPARAM * 2 * 4], pt4[OG_NPART * 2 * 4];
	float fogc[3];
	og_frame_uniforms u;
	og_cam cam;
	og_frame(s, w, h, &u, &cam);
	og_palette(s, &cam, pal, fogc);
	og_world_params(s, pa, pb);
	memset(pt, 0, sizeof(pt));
	memset(pf, 0, sizeof(pf));
	int np = og_particles(s, &cam, w, h, h * 0.9f, u.hz_px, pt, pf);
	for (int i = 0; i < OG_NRAMPS * OG_RAMP; i++) {
		memcpy(pal4 + i * 4, pal[i], sizeof(float) * 3);
		pal4[i * 4 + 3] = 1.0f;
	}
	memcpy(par4, pa, sizeof(pa));
	memcpy(par4 + OG_NPARAM * 4, pb, sizeof(pb));
	memcpy(pt4, pt, sizeof(pt));
	memcpy(pt4 + OG_NPART * 4, pf, sizeof(pf));
	gs_texture_set_image(fx->pal, (const uint8_t *)pal4, OG_NRAMPS * OG_RAMP * 16, false);
	gs_texture_set_image(fx->par, (const uint8_t *)par4, OG_NPARAM * 16, false);
	gs_texture_set_image(fx->pt, (const uint8_t *)pt4, OG_NPART * 16, false);
	gs_effect_t *e = fx->e;
	struct vec2 v2;
	struct vec4 v4;
#define P1(n, x) gs_effect_set_float(gs_effect_get_param_by_name(e, n), (float)(x))
#define P2(n, a, b) (vec2_set(&v2, (float)(a), (float)(b)), gs_effect_set_vec2(gs_effect_get_param_by_name(e, n), &v2))
#define P4(n, a) (vec4_set(&v4, (a)[0], (a)[1], (a)[2], (a)[3]), gs_effect_set_vec4(gs_effect_get_param_by_name(e, n), &v4))
	P2("R", w, h);
	P1("T", s->T);
	vec4_set(&v4, cam.x, cam.y, (float)cam.z, cam.yaw);
	gs_effect_set_vec4(gs_effect_get_param_by_name(e, "CAM"), &v4);
	P1("HZ", u.hz_px);
	P4("CLD", u.cld);
	P4("XTRA", u.xtra);
	P4("BKA", u.bka);
	P4("BKB", u.bkb);
	P4("BKA2", u.bka2);
	P4("BKB2", u.bkb2);
	P2("BAND", s->band0, s->band1);
	P2("SEED", u.seed[0], u.seed[1]);
	P4("SUN", u.sun);
	P4("SEA", u.sea);
	P4("WX", u.wx);
	P2("FOG", u.fog[0], u.fog[1]);
	P1("RAY", u.ray);
	gs_effect_set_int(gs_effect_get_param_by_name(e, "NP"), np);
	P1("ONE", 1.0);
	gs_effect_set_texture(gs_effect_get_param_by_name(e, "palTex"), fx->pal);
	gs_effect_set_texture(gs_effect_get_param_by_name(e, "parTex"), fx->par);
	gs_effect_set_texture(gs_effect_get_param_by_name(e, "ptTex"), fx->pt);
#undef P1
#undef P2
#undef P4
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
		fx.pal = gs_texture_create(OG_NRAMPS * OG_RAMP, 1, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
		fx.par = gs_texture_create(OG_NPARAM, 2, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
		fx.pt = gs_texture_create(OG_NPART, 2, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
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
		gs_texture_destroy(fx.pal);
		gs_texture_destroy(fx.par);
		gs_texture_destroy(fx.pt);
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

static void case_resize(void)
{
	const char *c = "resize";
	obs_source_t *s = make_source("og_resize", "fern", NULL);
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
	double m, sd;
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (!f.rgb || f.w != 1920 || f.h != 1080)
		FAILF(c, "next frame %dx%d not read back at 1920x1080", f.w, f.h);
	if (!luma_ok(&f, &m, &sd))
		FAILF(c, "1080p frame luma %.3f sd %.3f (want 0.04..0.85, sd > 0.05)", m, sd);
	write_ppm(&f, "resize_1080p");
	printf("  1920x1080 after %d frame(s); next frame luma %.3f sd %.3f\n", got, m, sd);
	{
		og_state st = get_state(s);
		if (st.iw != 960 || st.ih != 540)
			FAILF(c, "1080p standard detail renders %dx%d inside (want 960x540)", st.iw, st.ih);
	}
	/* detail changes: a fresh internal pair at the new size, still a healthy frame, no NaN */
	static const struct {
		const char *detail;
		int iw, ih;
	} DET[] = {{"full", 1920, 1080}, {"high", 1440, 810}, {"standard", 960, 540}};
	for (int k = 0; k < 3; k++) {
		set_str(s, "detail", DET[k].detail);
		frame_free(&f);
		wait_tick();
		f = render_ex(s, 1, 1, NULL);
		og_state st = get_state(s);
		if (st.iw != DET[k].iw || st.ih != DET[k].ih)
			FAILF(c, "detail %s renders %dx%d inside (want %dx%d)", DET[k].detail, st.iw, st.ih, DET[k].iw,
			      DET[k].ih);
		if (compile_failed)
			FAILF(c, "%s", last_fail);
		if (!f.rgb || f.w != 1920 || f.h != 1080)
			FAILF(c, "detail %s: frame %dx%d not read back at 1920x1080", DET[k].detail, f.w, f.h);
		if (f.nan)
			FAILF(c, "detail %s: %d NaN/Inf channels", DET[k].detail, f.nan);
		if (!luma_ok(&f, &m, &sd))
			FAILF(c, "detail %s: first frame luma %.3f sd %.3f", DET[k].detail, m, sd);
		printf("  detail %-8s -> %dx%d inside; first frame luma %.3f sd %.3f\n", DET[k].detail, st.iw, st.ih, m,
		       sd);
	}
	printf("PASS %s\n", c);
out:
	frame_free(&f);
	obs_source_release(s);
}

static void case_hide_show(void)
{
	const char *c = "hide_show";
	obs_source_t *s = make_source("og_hide", "tide", NULL);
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
	double mb = luma_stats(&back, NULL);
	printf("  frame 240 luma %.3f, first frame back %.3f, NaN/Inf channels %d\n", m240, mb, back.nan);
	if (!(mb < m240 + 0.1))
		FAILF(c, "first frame back luma %.3f >= frame 240's %.3f + 0.1 (stale burn-in)", mb, m240);
	if (back.nan)
		FAILF(c, "%d NaN/Inf channels in the first frame back", back.nan);
	printf("PASS %s\n", c);
out:
	obs_set_output_source(0, NULL);
	frame_free(&f240);
	frame_free(&back);
	obs_source_release(s);
}

/* median draw + readback ms of frames 60-240 of look i at `detail` (best of up to `tries` sources) */
static double budget_look(int i, const char *detail, int tries)
{
	double best = 1e9;
	for (int attempt = 0; attempt < tries && best > LOOK_BUDGET_MS; attempt++) {
		obs_data_t *x = obs_data_create();
		obs_data_set_string(x, "detail", detail);
		obs_source_t *s = make_source("og_budget", LOOKS[i], x);
		obs_data_release(x);
		double t[181];
		int nt = 0;
		for (int n = 1; n <= 240; n++) {
			double ms = 0;
			wait_tick();
			frame f = render_ex(s, n >= 60, 0, &ms);
			if (n >= 60)
				t[nt++] = ms;
			frame_free(&f);
		}
		obs_source_release(s);
		double md = median(t, nt);
		best = md < best ? md : best;
	}
	return best;
}

/* median ms of the 240 frames of a 4 s grass -> poppy transition at `detail` */
static double budget_transition(const char *detail, int tries)
{
	double best = 1e9;
	for (int attempt = 0; attempt < tries && best > TRANS_BUDGET_MS; attempt++) {
		obs_data_t *x = obs_data_create();
		obs_data_set_double(x, "transition", 4.0);
		obs_data_set_string(x, "detail", detail);
		obs_source_t *s = make_source("og_budget_t", "grass", x);
		obs_data_release(x);
		frame f = run_frames(s, 60);
		frame_free(&f);
		set_str(s, "look", "poppy");
		double t[240];
		int nt = 0;
		for (int n = 1; n <= 240; n++) {
			double ms = 0;
			wait_tick();
			f = render_ex(s, 1, 0, &ms);
			t[nt++] = ms;
			frame_free(&f);
		}
		obs_source_release(s);
		double md = median(t, nt);
		best = md < best ? md : best;
	}
	return best;
}

static void case_budget(void)
{
	const char *c = "budget";
	if (getenv("OG_NO_BUDGET") && *getenv("OG_NO_BUDGET") && strcmp(getenv("OG_NO_BUDGET"), "0")) {
		printf("SKIP %s (OG_NO_BUDGET)\n", c);
		return;
	}
	int over = 0;
	char why[512] = "";
	printf("  median ms, frames 60-240, 720p output, draw + readback; budget is on standard, full is reference\n");
	printf("  look        standard   full\n");
	for (int i = 0; i < NLOOKS; i++) {
		double st = budget_look(i, "standard", 3), fu = budget_look(i, "full", 1);
		printf("  %-10s  %6.2f%s  %6.2f   (target %.0f ms)\n", LOOKS[i], st, st > LOOK_BUDGET_MS ? " OVER" : "     ", fu,
		       LOOK_BUDGET_MS);
		if (st > LOOK_BUDGET_MS && !over++)
			snprintf(why, sizeof(why), "%s median %.2f ms > %.1f", LOOKS[i], st, LOOK_BUDGET_MS);
	}
	double st = budget_transition("standard", 3), fu = budget_transition("full", 1);
	printf("  transition  %6.2f%s  %6.2f   (budget %.0f ms)\n", st, st > TRANS_BUDGET_MS ? " OVER" : "     ", fu,
	       TRANS_BUDGET_MS);
	if (st > TRANS_BUDGET_MS && !over++)
		snprintf(why, sizeof(why), "transition median %.2f ms > %.1f", st, TRANS_BUDGET_MS);
	/* informational: the render-time check is made in real OBS at install */
	if (over)
		printf("WARN budget: %s (%d over the %.0f ms / %.0f ms targets)\n", why, over, LOOK_BUDGET_MS,
		       TRANS_BUDGET_MS);
	else
		printf("PASS %s\n", c);
}

static void case_long_run(void)
{
	const char *c = "long_run";
	int frames = getenv("OG_LONG_FRAMES") ? atoi(getenv("OG_LONG_FRAMES")) : 20000;
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "autocycle_min", 1);
	obs_data_set_int(x, "music", 100);
	obs_source_t *s = make_source("og_long", "meadow", x);
	obs_data_release(x);
	feed(s, "kick120");
	compile_failed = 0;
	int changes = 0, last_new = get_state(s).look_new;
	/* the brightest of the last 120 frames is judged (a look can sit dark for a moment) */
	double best_m = -1, best_sd = 0;
	int best_n = 0;
	frame f = {0}, best = {0};
	for (int n = 1; n <= frames; n++) {
		frame_free(&f);
		f = step(s, n > frames - 120, NULL);
		if (f.rgb) {
			double sd, m = luma_stats(&f, &sd);
			if (m > best_m) {
				best_m = m;
				best_sd = sd;
				best_n = n;
				frame_free(&best);
				best = f;
				f.rgb = NULL;
			}
		}
		if (n % 60 == 0) {
			og_state st = get_state(s);
			if (st.look_new != last_new) {
				changes++;
				last_new = st.look_new;
			}
		}
	}
	feed(s, "off");
	double m = best_m, sd = best_sd;
	og_state st = get_state(s);
	if (compile_failed)
		FAILF(c, "%s", last_fail);
	if (!best.rgb)
		FAILF(c, "last frames not read back");
	int ok = m >= 0.04 && m <= 0.85 && sd > 0.05;
	write_ppm(&best, "long_run_last");
	printf("  %d frames (OG_SEED=%s), %d auto-cycle look changes, now %s, phase %.2f; brightest of the last 120: "
	       "frame %d luma %.3f sd %.3f\n",
	       frames, OG_SEED_VALUE, changes, st.look_new >= 0 && st.look_new < NLOOKS ? LOOKS[st.look_new] : "?",
	       st.phase, best_n, m, sd);
	if (!ok)
		FAILF(c, "brightest of the last 120 frames: luma %.3f sd %.3f (want 0.04..0.85, sd > 0.05)", m, sd);
	if (changes < 1)
		FAILF(c, "auto-cycle (1 min) never changed the look over %d frames", frames);
	printf("PASS %s (bmem checked at shutdown)\n", c);
out:
	frame_free(&f);
	frame_free(&best);
	obs_source_release(s);
}

/* earlyout_equiv: the flight pass's early-outs must not change the picture. Each look's steady frame 240
 * and a grass -> poppy frame at +2 s, rendered with early-outs and without (OG_NO_EARLYOUT=1 at create):
 * max channel difference <= 2/255, mean <= 0.5/255. */
static void og_setenv(const char *k, const char *v)
{
#ifdef _WIN32
	_putenv_s(k, v);
#else
	setenv(k, v, 1);
#endif
}

static frame equiv_frame(int look, int trans, int no_eo)
{
	og_setenv("OG_NO_EARLYOUT", no_eo ? "1" : "0");
	obs_data_t *x = obs_data_create();
	obs_data_set_double(x, "transition", 4.0);
	obs_source_t *s = make_source("og_equiv", LOOKS[look], x);
	obs_data_release(x);
	og_setenv("OG_NO_EARLYOUT", "0");
	frame f = run_frames(s, trans ? 120 : 240);
	if (trans) {
		frame_free(&f);
		set_str(s, "look", "poppy");
		f = run_frames(s, 120);
	}
	obs_source_release(s);
	return f;
}

static void case_earlyout_equiv(void)
{
	const char *c = "earlyout_equiv";
	frame a = {0}, b = {0};
	double worst_mean = 0;
	int worst_max = 0;
	for (int i = 0; i <= NLOOKS; i++) {
		int trans = i == NLOOKS;
		int look = trans ? 4 : i; /* grass -> poppy at +2 s */
		const char *name = trans ? "grass>poppy+2s" : LOOKS[i];
		compile_failed = 0;
		a = equiv_frame(look, trans, 0);
		b = equiv_frame(look, trans, 1);
		if (compile_failed)
			FAILF(c, "%s", last_fail);
		if (!a.rgb || !b.rgb || a.w != b.w || a.h != b.h)
			FAILF(c, "%s: frames not read back", name);
		long long sum = 0;
		int mx = 0;
		size_t n = (size_t)a.w * a.h * 3;
		for (size_t k = 0; k < n; k++) {
			int d = abs((int)a.rgb[k] - (int)b.rgb[k]);
			sum += d;
			mx = d > mx ? d : mx;
		}
		double mean = (double)sum / (double)n;
		printf("  %-15s max %d/255  mean %.4f/255\n", name, mx, mean);
		worst_mean = mean > worst_mean ? mean : worst_mean;
		worst_max = mx > worst_max ? mx : worst_max;
		if (mx > 2 || mean > 0.5)
			FAILF(c, "%s: early-outs change the picture (max %d/255, mean %.4f/255; want <= 2, <= 0.5)", name,
			      mx, mean);
		frame_free(&a);
		frame_free(&b);
	}
	printf("PASS %s (worst max %d/255, worst mean %.4f/255)\n", c, worst_max, worst_mean);
out:
	frame_free(&a);
	frame_free(&b);
}

/* deriv_orient: the screen-space derivative convention the flight pass's relief relies on, on this backend.
 * A 64x64 test effect drawn the way the flight pass is drawn (texrender, gs_ortho, gs_draw_sprite) writes
 * R = ddx(uv.x) > 0, G = uv.y, B = ddy(uv.y) > 0. flight.effect negates ddy because ddy runs along +uv.y
 * (down the picture, as OBS's uv has y = 0 at the top); that holds on a backend when B is set everywhere
 * and readback row 0 (the top) has uv.y near 0. */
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
	gs_blend_state_push(); /* as the flight pass draws */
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
		       "(else flip the relief's ddy sign in flight.effect on this backend)\n", c);
		fails++;
		return;
	}
	printf("PASS %s\n", c);
}

/* sweep (diagnostic, only when named): luma and sd every 30 frames of one look (OG_SWEEP_LOOK, default
 * roots) over OG_SWEEP_FRAMES (default 3600), with the kick pattern when OG_SWEEP_AUDIO=1, at OG_SWEEP_SPEED */
static void case_sweep(void)
{
	const char *look = getenv("OG_SWEEP_LOOK") ? getenv("OG_SWEEP_LOOK") : "roots";
	int frames = getenv("OG_SWEEP_FRAMES") ? atoi(getenv("OG_SWEEP_FRAMES")) : 3600;
	int fed = getenv("OG_SWEEP_AUDIO") && atoi(getenv("OG_SWEEP_AUDIO"));
	/* OG_SWEEP_SNAP=n: also snap every n-th frame (sweep_<look>_f<frame>.ppm), e.g. 1 for a motion strip */
	int snap_every = getenv("OG_SWEEP_SNAP") ? atoi(getenv("OG_SWEEP_SNAP")) : 0;
	obs_data_t *x = obs_data_create();
	obs_data_set_int(x, "music", 100);
	if (getenv("OG_SWEEP_SPEED"))
		obs_data_set_double(x, "speed", atof(getenv("OG_SWEEP_SPEED")));
	obs_source_t *s = make_source("og_sweep", look, x);
	obs_data_release(x);
	if (fed)
		feed(s, "kick120");
	int low = 0, n30 = 0;
	double lmin = 1, lmax = 0;
	for (int n = 1; n <= frames; n++) {
		int snap = snap_every > 0 && n % snap_every == 0;
		frame f = step(s, n % 30 == 0 || snap, NULL);
		if (f.rgb && snap) {
			char nm[64];
			snprintf(nm, sizeof(nm), "sweep_%s_f%05d", look, n);
			write_ppm(&f, nm);
		}
		if (f.rgb && n % 30 == 0) {
			double sd, m = luma_stats(&f, &sd);
			int bad = !(m >= 0.04 && m <= 0.85 && sd > 0.05);
			low += bad;
			n30++;
			lmin = m < lmin ? m : lmin;
			lmax = m > lmax ? m : lmax;
			printf("    sweep %s frame %d phase %.3f luma %.3f sd %.3f%s\n", look, n, get_state(s).phase, m, sd,
			       bad ? "  <- outside the luma check" : "");
			if (bad && low <= 3) {
				char nm[64];
				snprintf(nm, sizeof(nm), "sweep_%s_%d", look, n);
				write_ppm(&f, nm);
			}
		}
		frame_free(&f);
	}
	if (fed)
		feed(s, "off");
	obs_source_release(s);
	printf("INFO sweep %s: %d of %d samples outside the luma check (luma %.3f..%.3f)\n", look, low, n30, lmin, lmax);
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

	gate_start();
	static const struct {
		const char *name;
		void (*fn)(void);
	} cases[] = {{"deriv_orient", case_deriv_orient},
		     {"looks_render", case_looks_render},
		     {"looks_distinct", case_looks_distinct},
		     {"earlyout_equiv", case_earlyout_equiv},
		     {"transition", case_transition},
		     {"transition_spam", case_transition_spam},
		     {"silent", case_silent},
		     {"audio", case_audio},
		     {"resize", case_resize},
		     {"hide_show", case_hide_show},
		     {"budget", case_budget},
		     {"long_run", case_long_run},
		     {"sweep", case_sweep},
		     {"compile", case_compile}};
	int ran = 0;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		/* looks_distinct compares looks_render's frames */
		if ((!strcmp(cases[i].name, "sweep") || !strcmp(cases[i].name, "compile")) &&
		    !(only && case_listed(only, cases[i].name)))
			continue; /* diagnostic: only when named */
		if (only && !case_listed(only, cases[i].name) &&
		    !(!strcmp(cases[i].name, "looks_render") && case_listed(only, "looks_distinct")))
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
