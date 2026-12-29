/* og_pixel — feeding data/effects/pixel.effect from og_world, shared by the source (og_source.c) and the
 * host test (tools/og_host_test.c). Header-only (the host test links og_core and libobs, not the plugin).
 *
 * og_pixel_compute() is everything the reference's draw() computes for a state; og_pixel_upload() sets the
 * Draw technique's uniforms and data textures from it (graphics thread, inside obs_enter_graphics or a
 * render callback). The source edits a computed frame between the two (palette glide, eased night, LIFT,
 * SWAY); the host test uploads it as is. */
#pragma once
#include <obs-module.h>
#include <graphics/graphics.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <string.h>
#include "core/og_world.h"

typedef struct og_pixel_fx {
	gs_effect_t *e;
	gs_texture_t *pal, *par, *pt; /* palTex 216x1, parTex 11x2, ptTex 40x2, all RGBA32F */
} og_pixel_fx;

typedef struct og_pixel_frame {
	og_frame_uniforms u;
	og_cam cam;
	float pal[OG_NRAMPS * OG_RAMP][3], fog[3];
	float pa[OG_NPARAM][4], pb[OG_NPARAM][4];
	float pt[OG_NPART][4], pf[OG_NPART][4];
	int np;
	int pid[OG_NPART]; /* the particles' spawn ids (the glide's cross-fade keys) */
	double T, band0, band1;
	float band_e; /* og_band_ease: the shader's BANDE */
	float lift, sway; /* the plugin's two shader additions: 0 and 1 give the reference picture */
	float seb[4], seg; /* glide: SEA before the change and the glide weight (u.sea and 1 at rest) */
	float cldb[4], covb; /* glide: CLD and SUN.w before the change (u.cld and u.sun[3] at rest) */
	float covw;          /* Drift: the cover's change over the last second (0 at a fixed time) */
	float spa[4], spb[4]; /* glide: seasonParams' fern, flower, grass height before the change, A and B */
} og_pixel_frame;

/* graphics thread: the three data textures (0 on failure, nothing left allocated) */
static inline int og_pixel_textures(og_pixel_fx *fx)
{
	fx->pal = gs_texture_create(OG_NRAMPS * OG_RAMP, 1, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
	fx->par = gs_texture_create(OG_NPARAM, 2, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
	fx->pt = gs_texture_create(OG_NPART, 2, GS_RGBA32F, 1, NULL, GS_DYNAMIC);
	if (fx->pal && fx->par && fx->pt)
		return 1;
	gs_texture_destroy(fx->pal);
	gs_texture_destroy(fx->par);
	gs_texture_destroy(fx->pt);
	fx->pal = fx->par = fx->pt = NULL;
	return 0;
}

static inline void og_pixel_textures_destroy(og_pixel_fx *fx)
{
	gs_texture_destroy(fx->pal);
	gs_texture_destroy(fx->par);
	gs_texture_destroy(fx->pt);
	fx->pal = fx->par = fx->pt = NULL;
}

/* the seasonParams entries a season glide changes: fern PA[1].x, flowers PA[1].w, grass height PA[2].y */
static inline void og_pixel_season_params(const float p[OG_NPARAM][4], float out[4])
{
	out[0] = p[1][0];
	out[1] = p[1][3];
	out[2] = p[2][1];
	out[3] = 0.0f;
}

/* draw()'s CPU half for state s at w x h (any thread; no graphics calls) */
static inline void og_pixel_compute(const og_wstate *s, int w, int h, og_pixel_frame *f)
{
	og_frame(s, w, h, &f->u, &f->cam);
	og_palette(s, &f->cam, f->pal, f->fog);
	og_world_params(s, f->pa, f->pb);
	memset(f->pt, 0, sizeof(f->pt));
	memset(f->pf, 0, sizeof(f->pf));
	f->np = og_particles_ids(s, &f->cam, w, h, h * 0.9f, f->u.hz_px, f->pt, f->pf, f->pid);
	f->T = s->T;
	f->band0 = s->band0;
	f->band1 = s->band1;
	f->band_e = og_band_ease(s);
	f->lift = 0.0f;
	f->sway = 1.0f;
	memcpy(f->seb, f->u.sea, sizeof(f->seb));
	f->seg = 1.0f;
	memcpy(f->cldb, f->u.cld, sizeof(f->cldb));
	f->covb = f->u.sun[3];
	f->covw = 0.0f;
	og_pixel_season_params(f->pa, f->spa);
	og_pixel_season_params(f->pb, f->spb);
}

static inline void og_pixel_set_f(gs_effect_t *e, const char *n, float v)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, n);
	if (p)
		gs_effect_set_float(p, v);
}

static inline void og_pixel_set_v2(gs_effect_t *e, const char *n, float a, float b)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, n);
	if (p) {
		struct vec2 v;
		vec2_set(&v, a, b);
		gs_effect_set_vec2(p, &v);
	}
}

static inline void og_pixel_set_v4(gs_effect_t *e, const char *n, float a, float b, float c, float d)
{
	gs_eparam_t *p = gs_effect_get_param_by_name(e, n);
	if (p) {
		struct vec4 v;
		vec4_set(&v, a, b, c, d);
		gs_effect_set_vec4(p, &v);
	}
}

static inline void og_pixel_set_a4(gs_effect_t *e, const char *n, const float a[4])
{
	og_pixel_set_v4(e, n, a[0], a[1], a[2], a[3]);
}

/* graphics thread: every Draw uniform and data texture from f at w x h. Every draw (libobs clears effect
 * params at the end of a technique). ONE stays at its default 1.0. */
static inline void og_pixel_upload(og_pixel_fx *fx, const og_pixel_frame *f, int w, int h)
{
	static float pal4[OG_NRAMPS * OG_RAMP * 4], par4[OG_NPARAM * 2 * 4], pt4[OG_NPART * 2 * 4];
	for (int i = 0; i < OG_NRAMPS * OG_RAMP; i++) {
		memcpy(pal4 + i * 4, f->pal[i], sizeof(float) * 3);
		pal4[i * 4 + 3] = 1.0f;
	}
	memcpy(par4, f->pa, sizeof(f->pa));
	memcpy(par4 + OG_NPARAM * 4, f->pb, sizeof(f->pb));
	memcpy(pt4, f->pt, sizeof(f->pt));
	memcpy(pt4 + OG_NPART * 4, f->pf, sizeof(f->pf));
	gs_texture_set_image(fx->pal, (const uint8_t *)pal4, OG_NRAMPS * OG_RAMP * 16, false);
	gs_texture_set_image(fx->par, (const uint8_t *)par4, OG_NPARAM * 16, false);
	gs_texture_set_image(fx->pt, (const uint8_t *)pt4, OG_NPART * 16, false);
	gs_effect_t *e = fx->e;
	const og_frame_uniforms *u = &f->u;
	og_pixel_set_v2(e, "R", (float)w, (float)h);
	og_pixel_set_f(e, "T", (float)f->T);
	og_pixel_set_v4(e, "CAM", f->cam.x, f->cam.y, (float)f->cam.z, f->cam.yaw);
	og_pixel_set_f(e, "HZ", u->hz_px);
	og_pixel_set_a4(e, "CLD", u->cld);
	og_pixel_set_a4(e, "XTRA", u->xtra);
	og_pixel_set_a4(e, "BKA", u->bka);
	og_pixel_set_a4(e, "BKB", u->bkb);
	og_pixel_set_a4(e, "BKA2", u->bka2);
	og_pixel_set_a4(e, "BKB2", u->bkb2);
	og_pixel_set_v2(e, "BAND", (float)f->band0, (float)f->band1);
	og_pixel_set_f(e, "BANDE", f->band_e);
	og_pixel_set_v2(e, "SEED", u->seed[0], u->seed[1]);
	og_pixel_set_a4(e, "SUN", u->sun);
	og_pixel_set_a4(e, "SEA", u->sea);
	og_pixel_set_a4(e, "WX", u->wx);
	og_pixel_set_v2(e, "FOG", u->fog[0], u->fog[1]);
	og_pixel_set_f(e, "RAY", u->ray);
	gs_eparam_t *p = gs_effect_get_param_by_name(e, "NP");
	if (p)
		gs_effect_set_int(p, f->np);
	og_pixel_set_f(e, "ONE", 1.0f);
	og_pixel_set_f(e, "LIFT", f->lift);
	og_pixel_set_f(e, "SWAY", f->sway);
	og_pixel_set_a4(e, "SEB", f->seb);
	og_pixel_set_f(e, "SEG", f->seg);
	og_pixel_set_a4(e, "CLDB", f->cldb);
	og_pixel_set_f(e, "COVB", f->covb);
	og_pixel_set_f(e, "COVW", f->covw);
	og_pixel_set_a4(e, "SPA", f->spa);
	og_pixel_set_a4(e, "SPB", f->spb);
	og_pixel_set_f(e, "PMAX", (float)(OG_PETAL_MAX_SCALE * og_particle_scl(h)));
	p = gs_effect_get_param_by_name(e, "palTex");
	if (p)
		gs_effect_set_texture(p, fx->pal);
	p = gs_effect_get_param_by_name(e, "parTex");
	if (p)
		gs_effect_set_texture(p, fx->par);
	p = gs_effect_get_param_by_name(e, "ptTex");
	if (p)
		gs_effect_set_texture(p, fx->pt);
}
