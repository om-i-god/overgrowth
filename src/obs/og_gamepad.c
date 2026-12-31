/* og_gamepad — Overgrowth's own game controller reader (see og_gamepad.h). */
#include "obs/og_gamepad.h"

#ifndef OG_HAVE_GAMEPAD

void og_gamepad_load(void) {}
void og_gamepad_unload(void) {}

#else

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <util/threading.h>
#include <SDL3/SDL.h>
#include <errno.h>
#include <string.h>

#include "core/og_padlogic.h"
#include "obs/og_source.h"

#define OG_GP_PAD_MS 8      /* ~120 Hz while a pad is open */
#define OG_GP_IDLE_MS 500   /* otherwise SDL's hotplug check and the pad_owner check, 2 Hz */
#define OG_GP_LOOK_MS 250   /* the target is looked up this often while a pad is open (and on every press) */

/* the reader thread's state (only that thread touches it) */
typedef struct {
	SDL_Gamepad *pad;
	SDL_JoystickID id;
	og_padlogic_chord chord;
	og_padlogic_route route;       /* the source the stick payloads go to and what it last heard */
	char target[OG_PADLOGIC_UUID]; /* the target last looked up ("" = none on air) */
	uint64_t look_ms;              /* when it was */
	char owner[64];                /* the last owner logged ("" = free) */
} og_reader;

/* start / stop run on the UI thread (frontend events, module unload) */
static pthread_t g_thread;
static bool g_running;
static os_event_t *g_stop;
static bool g_hooked; /* og_gamepad_event is on the frontend's list (removed in its own EXIT, else at unload) */

static uint64_t now_ms(void)
{
	return os_gettime_ns() / 1000000;
}

/* ------------------------------------------------------------------------------------------- the target */

static bool is_overgrowth(obs_source_t *s)
{
	const char *id = s ? obs_source_get_unversioned_id(s) : NULL;
	return id && !strcmp(id, OG_SOURCE_ID);
}

/* the first visible Overgrowth item in a scene, its visible groups included */
static bool scene_item_cb(obs_scene_t *scene, obs_sceneitem_t *item, void *param)
{
	(void)scene;
	char *found = param;
	if (!obs_sceneitem_visible(item))
		return true; /* a hidden item (or group) is off air */
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, scene_item_cb, param);
	obs_source_t *s = obs_sceneitem_get_source(item);
	if (!found[0] && is_overgrowth(s))
		snprintf(found, OG_PADLOGIC_UUID, "%s", obs_source_get_uuid(s));
	return !found[0];
}

/* on the program output, however deep (a scene inside the program scene; never Studio Mode's preview alone) */
static bool active_cb(void *param, obs_source_t *s)
{
	char *found = param;
	if (is_overgrowth(s) && obs_source_active(s) && !obs_source_removed(s))
		snprintf(found, OG_PADLOGIC_UUID, "%s", obs_source_get_uuid(s));
	return !found[0];
}

static bool showing_cb(void *param, obs_source_t *s)
{
	char *found = param;
	if (is_overgrowth(s) && obs_source_showing(s) && !obs_source_removed(s))
		snprintf(found, OG_PADLOGIC_UUID, "%s", obs_source_get_uuid(s));
	return !found[0];
}

/* the source to play: the Overgrowth source in the program scene, else the first one live on the program output
 * (in a nested scene), else the first one showing (preview, projector), else "". The program scene is output channel 0's (the frontend's transition: its active source), the scene obs_frontend_get_current_scene
 * names in and out of Studio Mode, read through libobs because it is safe off the UI thread. */
static void look_up_target(char out[OG_PADLOGIC_UUID])
{
	out[0] = 0;
	obs_source_t *prog = obs_get_output_source(0);
	if (prog && obs_source_get_type(prog) == OBS_SOURCE_TYPE_TRANSITION) {
		obs_source_t *active = obs_transition_get_active_source(prog);
		obs_source_release(prog);
		prog = active;
	}
	if (prog) {
		obs_scene_t *scene = obs_scene_from_source(prog);
		if (scene)
			obs_scene_enum_items(scene, scene_item_cb, out);
		obs_source_release(prog);
	}
	if (!out[0])
		obs_enum_sources(active_cb, out);
	if (!out[0])
		obs_enum_sources(showing_cb, out);
}

/* a strong reference for this one call: og_source_pad / og_source_cue on the source with that uuid */
static void send_pad(const char *uuid, const og_pad_in *in)
{
	obs_source_t *s = uuid && uuid[0] ? obs_get_source_by_uuid(uuid) : NULL;
	if (!s)
		return;
	if (!obs_source_removed(s) && is_overgrowth(s))
		og_source_pad(obs_obj_get_data(s), in);
	obs_source_release(s);
}

static void send_cue(const char *uuid, const char *what)
{
	obs_source_t *s = uuid && uuid[0] ? obs_get_source_by_uuid(uuid) : NULL;
	if (!s)
		return;
	if (!obs_source_removed(s) && is_overgrowth(s))
		og_source_cue(obs_obj_get_data(s), what);
	obs_source_release(s);
}

static void send_msgs(const og_padlogic_msg *m, int n)
{
	for (int i = 0; i < n; i++)
		send_pad(m[i].uuid, &m[i].in);
}

/* ------------------------------------------------------------------------------------------- the hand-off */

/* the global pad_owner's answer into who ("" when there is no proc or no answer); OG_OWN_OPEN / OG_OWN_CLOSE.
 * With no pad_owner proc but the recur module loaded (a Recur from before the hand-off, which reads the pad on its
 * own), the pad is Recur's: who names it so the reader logs once that it stays off. */
static int ask_owner(char who[64])
{
	who[0] = 0;
	calldata_t cd = {0};
	bool found = proc_handler_call(obs_get_proc_handler(), "pad_owner", &cd);
	const char *name = found ? calldata_string(&cd, "name") : NULL;
	if (name)
		snprintf(who, 64, "%s", name);
	int recur = !found && obs_get_module("recur") != NULL;
	if (recur)
		snprintf(who, 64, "%s", "an older Recur without the controller hand-off");
	int own = og_padlogic_owner(found, name, recur); /* before the free: name lives in cd */
	calldata_free(&cd);
	return own;
}

/* ------------------------------------------------------------------------------------------- the pad */

static int button_for(int b)
{
	switch (b) {
	case SDL_GAMEPAD_BUTTON_SOUTH: return OG_BTN_SOUTH;
	case SDL_GAMEPAD_BUTTON_EAST: return OG_BTN_EAST;
	case SDL_GAMEPAD_BUTTON_WEST: return OG_BTN_WEST;
	case SDL_GAMEPAD_BUTTON_NORTH: return OG_BTN_NORTH;
	case SDL_GAMEPAD_BUTTON_BACK: return OG_BTN_SELECT;
	case SDL_GAMEPAD_BUTTON_START: return OG_BTN_START;
	case SDL_GAMEPAD_BUTTON_LEFT_STICK: return OG_BTN_LSTICK;
	case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return OG_BTN_RSTICK;
	case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return OG_BTN_L;
	case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return OG_BTN_R;
	case SDL_GAMEPAD_BUTTON_DPAD_UP: return OG_BTN_UP;
	case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return OG_BTN_DOWN;
	case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return OG_BTN_LEFT;
	case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return OG_BTN_RIGHT;
	default: return -1;
	}
}

static float axis(SDL_Gamepad *g, SDL_GamepadAxis a)
{
	float v = SDL_GetGamepadAxis(g, a) / 32767.0f;
	return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
}

/* let go of the pad: the source it drove hears all-rest */
static void pad_close(og_reader *r)
{
	og_padlogic_msg m[1];
	send_msgs(m, og_padlogic_release(&r->route, m));
	if (r->pad) {
		const char *n = SDL_GetGamepadName(r->pad);
		blog(LOG_INFO, "[overgrowth] controller let go: %s", n ? n : "?");
		SDL_CloseGamepad(r->pad);
	}
	r->pad = NULL;
	r->id = 0;
	memset(&r->chord, 0, sizeof(r->chord));
}

static void pad_open(og_reader *r, SDL_JoystickID id)
{
	char who[64];
	if (r->pad || ask_owner(who) != OG_OWN_OPEN) /* checked before every open */
		return;
	SDL_Gamepad *g = SDL_OpenGamepad(id);
	if (!g) {
		blog(LOG_WARNING, "[overgrowth] controller %u could not be opened: %s", (unsigned)id, SDL_GetError());
		return;
	}
	r->pad = g;
	r->id = id;
	memset(&r->chord, 0, sizeof(r->chord));
	r->look_ms = 0;
	const char *n = SDL_GetGamepadName(g);
	blog(LOG_INFO, "[overgrowth] controller connected: %s", n ? n : "?");
}

static void pad_open_first(og_reader *r)
{
	int n = 0;
	SDL_JoystickID *ids = SDL_GetGamepads(&n);
	for (int i = 0; ids && i < n && !r->pad; i++)
		pad_open(r, ids[i]);
	SDL_free(ids);
}

static void cue(og_reader *r, const char *what, uint64_t now)
{
	if (!what)
		return;
	look_up_target(r->target); /* a press goes where the show is now */
	r->look_ms = now;
	send_cue(r->target, what);
}

/* one pump: SDL's events (hotplug, buttons), then the sticks and triggers */
static void pump(og_reader *r, uint64_t now)
{
	SDL_Event e;
	while (SDL_PollEvent(&e)) {
		switch (e.type) {
		case SDL_EVENT_GAMEPAD_ADDED: /* also sent for every pad already connected at SDL_Init */
			if (!r->pad)
				pad_open(r, e.gdevice.which);
			break;
		case SDL_EVENT_GAMEPAD_REMOVED:
			if (r->pad && e.gdevice.which == r->id) {
				pad_close(r);
				pad_open_first(r); /* a second pad waiting takes over */
			}
			break;
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			if (r->pad && e.gbutton.which == r->id)
				cue(r, og_padlogic_down(&r->chord, button_for(e.gbutton.button)), now);
			break;
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
			if (r->pad && e.gbutton.which == r->id)
				cue(r, og_padlogic_up(&r->chord, button_for(e.gbutton.button)), now);
			break;
		default:
			break;
		}
	}
	if (!r->pad)
		return;
	SDL_Gamepad *g = r->pad;
	og_pad_in in = og_padlogic_input(axis(g, SDL_GAMEPAD_AXIS_LEFTX), -axis(g, SDL_GAMEPAD_AXIS_LEFTY),
					 axis(g, SDL_GAMEPAD_AXIS_RIGHTX), -axis(g, SDL_GAMEPAD_AXIS_RIGHTY),
					 axis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), axis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
	/* the target every 250 ms (and on every press): a scene change lets the old source go within 250 ms, and the
	 * scene / sources locks are not taken at the pump rate */
	if (now - r->look_ms >= OG_GP_LOOK_MS) {
		look_up_target(r->target);
		r->look_ms = now;
	}
	og_padlogic_msg m[2];
	send_msgs(m, og_padlogic_send(&r->route, r->target, &in, m));
}

/* ------------------------------------------------------------------------------------------- the thread */

static bool sdl_up(void)
{
	/* OBS is not an SDL window: pads must report while another window has focus; and OBS owns the signals */
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
	if (!SDL_Init(SDL_INIT_GAMEPAD)) {
		blog(LOG_WARNING, "[overgrowth] game controller off: SDL_Init failed: %s", SDL_GetError());
		return false;
	}
	return true;
}

static void *og_gamepad_thread(void *arg)
{
	(void)arg;
	os_set_thread_name("overgrowth: gamepad");
	og_reader r;
	memset(&r, 0, sizeof(r));
	bool sdl = false, sdl_failed = false;
	uint64_t own_next = 0;
	while (os_event_try(g_stop) == EAGAIN) {
		uint64_t now = now_ms();
		if (now >= own_next) { /* the hand-off, every 500 ms */
			own_next = now + OG_GP_IDLE_MS;
			char who[64];
			int is_free = ask_owner(who) == OG_OWN_OPEN;
			if (!is_free && strcmp(who, r.owner)) {
				blog(LOG_INFO, "[overgrowth] controller: %s owns the pad, Overgrowth's reader steps aside", who);
				snprintf(r.owner, sizeof(r.owner), "%s", who);
			} else if (is_free && r.owner[0]) {
				blog(LOG_INFO, "[overgrowth] controller: the pad is free, Overgrowth's reader takes it");
				r.owner[0] = 0;
			}
			if (!is_free && sdl) { /* read nothing while another plugin owns the pad */
				pad_close(&r);
				SDL_Quit();
				sdl = false;
			} else if (is_free && !sdl && !sdl_failed) {
				sdl = sdl_up();
				sdl_failed = !sdl; /* logged once; the pad stays off this session */
			}
		}
		if (sdl)
			pump(&r, now);
		os_event_timedwait(g_stop, r.pad ? OG_GP_PAD_MS : OG_GP_IDLE_MS);
	}
	pad_close(&r);
	if (sdl)
		SDL_Quit();
	return NULL;
}

void og_gamepad_start(void)
{
	if (g_running)
		return;
	if (os_event_init(&g_stop, OS_EVENT_TYPE_MANUAL) != 0) {
		blog(LOG_WARNING, "[overgrowth] game controller off: could not create its stop event");
		g_stop = NULL;
		return;
	}
	if (pthread_create(&g_thread, NULL, og_gamepad_thread, NULL) != 0) {
		blog(LOG_WARNING, "[overgrowth] game controller off: could not start its thread");
		os_event_destroy(g_stop);
		g_stop = NULL;
		return;
	}
	g_running = true;
}

void og_gamepad_stop(void)
{
	if (!g_running)
		return;
	os_event_signal(g_stop); /* wakes the wait at once; a pump under way finishes first */
	pthread_join(g_thread, NULL);
	os_event_destroy(g_stop);
	g_stop = NULL;
	g_running = false;
}

static void og_gamepad_event(enum obs_frontend_event event, void *data)
{
	(void)data;
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		og_gamepad_start();
	} else if (event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN) {
		/* OBS 33's close fires this before ClearSceneData (EXIT comes after it): the source still exists to hear
		 * all-rest */
		og_gamepad_stop();
	} else if (event == OBS_FRONTEND_EVENT_EXIT) {
		og_gamepad_stop(); /* fallback (already stopped on a normal close) */
		/* while the frontend still has its callbacks (it clears them before modules unload; reverse iteration makes
		 * removing the running callback safe, as Recur does) */
		obs_frontend_remove_event_callback(og_gamepad_event, NULL);
		g_hooked = false;
	}
}

void og_gamepad_load(void)
{
	obs_frontend_add_event_callback(og_gamepad_event, NULL);
	g_hooked = true;
}

void og_gamepad_unload(void)
{
	if (g_hooked) { /* no EXIT came (e.g. a headless host): unhook here */
		obs_frontend_remove_event_callback(og_gamepad_event, NULL);
		g_hooked = false;
	}
	og_gamepad_stop(); /* fallback; never calls into the frontend */
}

#endif
