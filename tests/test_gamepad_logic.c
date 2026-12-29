/* og_padlogic tests (no SDL, no OBS): the button table, the SELECT + START chord, the pad_owner hand-off, all-rest on
 * a disconnect or a target change, and the stick / trigger dead zones. */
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
static int ask(const fake_owner *f) { return og_padlogic_owner(f->found, f->found ? f->answer : NULL); }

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

static void axis_deadzone(void)
{
	float x, y;
	og_padlogic_stick(0.11f, 0, &x, &y);
	CHECK(x == 0 && y == 0, "inside the stick dead zone: 0 (%g, %g)", x, y);
	og_padlogic_stick(0.08f, 0.08f, &x, &y); /* radius 0.113 */
	CHECK(x == 0 && y == 0, "radial: (0.08, 0.08) is inside (%g, %g)", x, y);
	og_padlogic_stick(0.1f, -0.1f, &x, &y); /* radius 0.141 */
	CHECK(x > 0 && y < 0, "radial: (0.1, -0.1) is outside (%g, %g)", x, y);
	og_padlogic_stick(OG_PADLOGIC_STICK_DEAD + 1e-4f, 0, &x, &y);
	CHECK(x >= 0 && x < 0.01f, "the edge of the dead zone rescales to ~0 (%g)", x);
	og_padlogic_stick(1, 0, &x, &y);
	CHECK(fabsf(x - 1) < 1e-5f && y == 0, "full right: 1 (%g)", x);
	og_padlogic_stick(-1, -1, &x, &y);
	CHECK(fabsf(x * x + y * y - 1) < 1e-4f, "a corner is clamped to the unit circle (%g, %g)", x, y);
	og_padlogic_stick(NAN, 0.5f, &x, &y);
	CHECK(x == 0 && y == 0, "NaN is centre");
	CHECK(og_padlogic_trigger(0.04f) == 0, "inside the trigger dead zone: 0");
	CHECK(og_padlogic_trigger(1) == 1.0f, "full trigger: 1");
	CHECK(og_padlogic_trigger(2) == 1.0f && og_padlogic_trigger(-1) == 0 && og_padlogic_trigger(NAN) == 0,
	      "triggers clamp to 0..1");
	float t = og_padlogic_trigger(0.525f);
	CHECK(fabsf(t - 0.5f) < 1e-4f, "half way past the dead zone: 0.5 (%g)", t);
	og_pad_in in = og_padlogic_input(0.1f, 0, 0, 0.05f, 0.03f, 0.049f);
	CHECK(og_padlogic_rest(&in), "jitter at rest is exactly rest");
	in = og_padlogic_input(0, 1, -1, 0, 1, 0);
	CHECK(in.ly == 1 && in.rx == -1 && in.surge == 0 && in.mist == 1, "L2 = mist, R2 = surge, axes kept");
	in = og_padlogic_input(0.123456f, 0.9f, 0, 0, 0, 0);
	CHECK(fabsf(in.lx * 1000 - roundf(in.lx * 1000)) < 1e-3f, "values round to 1/1000 (%g)", in.lx);
	printf("axis_deadzone: done\n");
}

int main(void)
{
	chord_suppresses();
	mapping_table();
	owner_yields();
	disconnect_rests();
	axis_deadzone();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("gamepad_logic: all passed\n");
	return 0;
}
