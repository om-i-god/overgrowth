/* og_padlogic tests (no SDL, no OBS): the button table, the SELECT + START chord, the pad_owner hand-off, all-rest on
 * a disconnect or a target change, and the raw axis clamp (og_pad owns the dead zone). */
#include "check.h"
#include "core/og_padlogic.h"
#include <math.h>
#include <string.h>

static int streq(const char *a, const char *b) { return a && b && !strcmp(a, b); }
static const char *show(const char *s) { return s ? s : "(none)"; }

static void chord_suppresses(void)
{
	og_padlogic_chord c = {0};
	/* together, either release order: nothing */
	CHECK(!og_padlogic_down(&c, OG_BTN_SELECT), "SELECT down sends nothing");
	CHECK(!og_padlogic_down(&c, OG_BTN_START), "START down (chord) sends nothing");
	CHECK(!og_padlogic_up(&c, OG_BTN_SELECT), "SELECT up after the chord sends nothing");
	CHECK(!og_padlogic_up(&c, OG_BTN_START), "START up after the chord sends nothing");
	CHECK(!og_padlogic_down(&c, OG_BTN_START), "START down");
	CHECK(!og_padlogic_down(&c, OG_BTN_SELECT), "SELECT down (chord)");
	CHECK(!og_padlogic_up(&c, OG_BTN_SELECT), "SELECT up first after the chord");
	CHECK(!og_padlogic_up(&c, OG_BTN_START), "START up last after the chord");
	/* alone, on release */
	CHECK(!og_padlogic_down(&c, OG_BTN_SELECT), "SELECT down alone sends nothing yet");
	const char *s = og_padlogic_up(&c, OG_BTN_SELECT);
	CHECK(streq(s, "place_random"), "SELECT alone on release: %s", show(s));
	CHECK(!og_padlogic_down(&c, OG_BTN_START), "START down alone sends nothing yet");
	s = og_padlogic_up(&c, OG_BTN_START);
	CHECK(streq(s, "journey"), "START alone on release: %s", show(s));
	/* a release with no press (opened mid-hold) sends nothing */
	CHECK(!og_padlogic_up(&c, OG_BTN_START), "START up with no press sends nothing");
	/* other buttons during a held SELECT act and do not chord */
	og_padlogic_down(&c, OG_BTN_SELECT);
	s = og_padlogic_down(&c, OG_BTN_EAST);
	CHECK(streq(s, "flash"), "A while SELECT is held: %s", show(s));
	s = og_padlogic_up(&c, OG_BTN_SELECT);
	CHECK(streq(s, "place_random"), "SELECT still a tap after A: %s", show(s));
	printf("chord_suppresses: done\n");
}

static void mapping_table(void)
{
	static const struct {
		int btn;
		const char *cue;
	} T[] = {{OG_BTN_LEFT, "place_prev"},     {OG_BTN_RIGHT, "place_next"},  {OG_BTN_UP, "season_next"},
		 {OG_BTN_DOWN, "season_prev"},    {OG_BTN_L, "weather_prev"},    {OG_BTN_R, "weather_next"},
		 {OG_BTN_EAST, "flash"},          {OG_BTN_NORTH, "hold"},        {OG_BTN_WEST, "bloom"},
		 {OG_BTN_SOUTH, "home"},          {OG_BTN_SELECT, "place_random"}, {OG_BTN_START, "journey"},
		 {OG_BTN_LSTICK, "time_next"},    {OG_BTN_RSTICK, "keep_speed"}};
	CHECK(sizeof(T) / sizeof(T[0]) == OG_BTN_COUNT, "every button in the table");
	for (unsigned i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
		const char *c = og_padlogic_cue(T[i].btn);
		CHECK(streq(c, T[i].cue), "button %d -> %s (want %s)", T[i].btn, show(c), T[i].cue);
		if (T[i].btn == OG_BTN_SELECT || T[i].btn == OG_BTN_START)
			continue;
		og_padlogic_chord ch = {0};
		const char *d = og_padlogic_down(&ch, T[i].btn);
		CHECK(streq(d, T[i].cue), "button %d acts on press: %s", T[i].btn, show(d));
		CHECK(!og_padlogic_up(&ch, T[i].btn), "button %d does nothing on release", T[i].btn);
	}
	CHECK(!og_padlogic_cue(-1) && !og_padlogic_cue(OG_BTN_COUNT), "unknown buttons send nothing");
	printf("mapping_table: done\n");
}

/* a fake global pad_owner: found = registered, answer = what it says */
typedef struct {
	int found;
	const char *answer;
} fake_owner;
static int ask(const fake_owner *f) { return og_padlogic_owner(f->found, f->found ? f->answer : NULL, 0); }
static int ask_recur(const fake_owner *f) { return og_padlogic_owner(f->found, f->found ? f->answer : NULL, 1); }

static void owner_yields(void)
{
	fake_owner recur = {1, "recur"}, empty = {1, ""}, missing = {0, NULL}, self = {1, "overgrowth"},
		   null_answer = {1, NULL}, other = {1, "text_animation"};
	CHECK(ask(&recur) == OG_OWN_CLOSE, "\"recur\": close the pad, do not open");
	CHECK(ask(&other) == OG_OWN_CLOSE, "any other owner: close");
	CHECK(ask(&empty) == OG_OWN_OPEN, "\"\": open");
	CHECK(ask(&missing) == OG_OWN_OPEN, "no pad_owner proc: open");
	CHECK(ask(&null_answer) == OG_OWN_OPEN, "no answer: open");
	CHECK(ask(&self) == OG_OWN_OPEN, "\"overgrowth\": open");
	/* the recur module loaded: with no pad_owner proc (a Recur from before the hand-off) the pad is Recur's; with
	 * the proc, its answer decides as above */
	CHECK(ask_recur(&missing) == OG_OWN_CLOSE, "Recur loaded, no pad_owner proc: close, do not open");
	CHECK(ask_recur(&empty) == OG_OWN_OPEN, "Recur loaded, pad_owner \"\": open");
	CHECK(ask_recur(&null_answer) == OG_OWN_OPEN, "Recur loaded, no answer: open");
	CHECK(ask_recur(&recur) == OG_OWN_CLOSE, "Recur loaded, \"recur\": close");
	CHECK(ask_recur(&self) == OG_OWN_OPEN, "Recur loaded, \"overgrowth\": open");
	printf("owner_yields: done\n");
}

static int is_rest_msg(const og_padlogic_msg *m, const char *uuid)
{
	return streq(m->uuid, uuid) && og_padlogic_rest(&m->in);
}

static void disconnect_rests(void)
{
	og_padlogic_route r = {{0}};
	og_padlogic_msg out[2];
	og_pad_in bent = og_padlogic_input(0.8f, 0, 0, 0, 0, 1);
	CHECK(!og_padlogic_rest(&bent), "a bent input is not rest");
	int n = og_padlogic_send(&r, "src-a", &bent, out);
	CHECK(n == 1 && streq(out[0].uuid, "src-a") && out[0].in.lx == bent.lx && out[0].in.surge == 1.0f,
	      "first bend goes to the target (n=%d)", n);
	CHECK(og_padlogic_send(&r, "src-a", &bent, out) == 0, "the same input is not sent again");
	/* disconnect: {} to the one we drove */
	n = og_padlogic_release(&r, out);
	CHECK(n == 1 && is_rest_msg(&out[0], "src-a"), "disconnect sends all-rest to the target (n=%d)", n);
	CHECK(og_padlogic_release(&r, out) == 0, "a second release sends nothing");
	/* a source at rest is not sent {} again */
	og_pad_in rest = og_padlogic_input(0, 0, 0, 0, 0, 0);
	CHECK(og_padlogic_send(&r, "src-a", &rest, out) == 0, "rest to a fresh target sends nothing");
	CHECK(og_padlogic_release(&r, out) == 0, "release at rest sends nothing");
	/* target change: the old one hears {} first, then the new one hears the bend */
	og_padlogic_send(&r, "src-a", &bent, out);
	n = og_padlogic_send(&r, "src-b", &bent, out);
	CHECK(n == 2 && is_rest_msg(&out[0], "src-a") && streq(out[1].uuid, "src-b") && out[1].in.lx == bent.lx,
	      "target change: {} to the old, the bend to the new (n=%d)", n);
	/* the target goes off air: the old one hears {} and nothing else is sent */
	n = og_padlogic_send(&r, "", &bent, out);
	CHECK(n == 1 && is_rest_msg(&out[0], "src-b"), "no target: {} to the old (n=%d)", n);
	CHECK(og_padlogic_send(&r, NULL, &bent, out) == 0, "no target: nothing more");
	printf("disconnect_rests: done\n");
}

/* the reader sends raw axes (og_pad owns the dead zone): clamped, rounded to 1/1000, never zeroed */
static void axis_clamp(void)
{
	og_pad_in in = og_padlogic_input(0.11f, -0.05f, 0.02f, -0.11f, 0.03f, 0.049f);
	CHECK(in.lx == 0.11f && in.ly == -0.05f && in.rx == 0.02f && in.ry == -0.11f && in.mist == 0.03f &&
		  in.surge == 0.049f,
	      "small values pass through raw (%g %g %g %g mist %g surge %g)", in.lx, in.ly, in.rx, in.ry, in.mist, in.surge);
	in = og_padlogic_input(1.5f, -2, 1, -1, 2, -1);
	CHECK(in.lx == 1 && in.ly == -1 && in.rx == 1 && in.ry == -1, "sticks clamp to -1..1");
	CHECK(in.mist == 1 && in.surge == 0, "triggers clamp to 0..1 (mist %g surge %g)", in.mist, in.surge);
	in = og_padlogic_input(NAN, INFINITY, 0, 0, NAN, 0.5f);
	CHECK(in.lx == 0 && in.ly == 0 && in.mist == 0 && in.surge == 0.5f, "non-finite reads 0");
	in = og_padlogic_input(0, 1, -1, 0, 1, 0);
	CHECK(in.ly == 1 && in.rx == -1 && in.surge == 0 && in.mist == 1, "L2 = mist, R2 = surge, axes kept");
	in = og_padlogic_input(0.123456f, -0.0004f, 0, 0, 0, 0);
	CHECK(in.lx == 0.123f && in.ly == 0 && !signbit(in.ly), "values round to 1/1000, no -0 (%g %g)", in.lx, in.ly);
	in = og_padlogic_input(0, 0, 0, 0, 0, 0);
	CHECK(og_padlogic_rest(&in), "zero is rest");
	printf("axis_clamp: done\n");
}

int main(void)
{
	chord_suppresses();
	mapping_table();
	owner_yields();
	disconnect_rests();
	axis_clamp();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("gamepad_logic: all passed\n");
	return 0;
}
