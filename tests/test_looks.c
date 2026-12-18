#include "check.h"
#include "core/og_looks.h"
#include <math.h>
#include <string.h>

static int near(float a, float b) { return fabsf(a - b) < 1e-5f; }

int main(void)
{
	CHECK(og_look_get(0) && strcmp(og_look_get(0)->id, "frost") == 0, "look 0 is frost");
	CHECK(og_look_get(11) && strcmp(og_look_get(11)->id, "bluebonnet") == 0, "look 11 is bluebonnet");
	CHECK(og_look_get(12) == NULL, "12 is out of range");
	CHECK(og_look_get(-1) == NULL, "-1 is out of range");
	CHECK(og_look_find("poppy") == 9, "poppy is 9");
	CHECK(og_look_find("nope") == -1, "unknown id is -1");
	CHECK(og_look_find(NULL) == -1, "NULL id is -1");

	const og_look *c = og_look_get(5);
	CHECK(c && near(c->pal[3][0], 1.f) && near(c->pal[3][1], 241.f / 255.f) && near(c->pal[3][2], 184.f / 255.f),
	      "canopy light");
	CHECK(c && near(c->sky, 1.15f) && near(c->shafts, 1.3f), "canopy sky/shafts");
	const og_look *b = og_look_get(11);
	CHECK(b && b->proc_a == 17 && b->proc_b == 17 && b->prob_b == 0.f, "bluebonnet procs");
	CHECK(og_look_get(4) && near(og_look_get(4)->feedback, 0.3f), "grass feedback");
	CHECK(og_look_get(8) && og_look_get(8)->proc_b == 13 && near(og_look_get(8)->prob_b, 0.6f), "meadow");
	const og_look *r = og_look_get(2);
	CHECK(r && r->proc_a == 3 && r->proc_b == 0 && near(r->prob_b, 0.6f) && near(r->sky, 0.55f) && near(r->fall, 2.2f),
	      "roots (tuned: more venation, wider glow)");

	for (int i = 0; i < OG_NLOOKS; i++) {
		const og_look *l = og_look_get(i);
		CHECK(l != NULL && l->id && l->name, "look %d present", i);
		if (!l)
			continue;
		CHECK(og_look_find(l->id) == i, "id %s unique and findable", l->id);
		CHECK(l->proc_a >= 0 && l->proc_a < OG_NPROCS && l->proc_b >= 0 && l->proc_b < OG_NPROCS,
		      "look %d procs in range", i);
		CHECK(l->prob_b >= 0.f && l->prob_b <= 1.f, "look %d prob_b", i);
		for (int k = 0; k < 4; k++)
			for (int j = 0; j < 3; j++)
				CHECK(l->pal[k][j] >= 0.f && l->pal[k][j] <= 1.f, "look %d pal[%d][%d]", i, k, j);
	}
	if (fails)
		printf("%d failure(s)\n", fails);
	else
		printf("looks: ok\n");
	return fails ? 1 : 0;
}
