/* The twelve looks: procedure pair, palette and look parameters, copied from
 * docs/superpowers/specs/look-reference.html (KA, KB, PB, PALS, PAR), except where a comment says so. */
#include "og_looks.h"
#include <string.h>

#define C(v) ((v) / 255.0f)

static const og_look LOOKS[OG_NLOOKS] = {
	{"frost", "Frost Hollow", 1, 0, 0.45f,
	 {{C(4), C(18), C(26)}, {C(29), C(111), C(138)}, {C(191), C(232), C(239)}, {C(255), C(106), C(61)}},
	 0.25f, 3.5f, 0.65f, 9.0f, 0.35f},
	{"lichen", "Lichen Throat", 2, 0, 0.45f,
	 {{C(20), C(17), C(11)}, {C(155), C(181), C(31)}, {C(209), C(84), C(28)}, {C(242), C(227), C(176)}},
	 0.25f, 3.5f, 0.6f, 9.0f, 0.3f},
	/* tuned off the reference (Task 7): its mycelium layers barely show (ridged() rarely passes .8), so
	 * runs of them sat near-black. More venation layers (.45 -> .6) and a wider amber glow
	 * (sky .3 -> .55, fall 3.5 -> 2.2) lift the floor; the processes and palette are unchanged. */
	{"roots", "Root Choir", 3, 0, 0.6f,
	 {{C(7), C(6), C(5)}, {C(122), C(42), C(26)}, {C(233), C(220), C(192)}, {C(227), C(154), C(36)}},
	 0.55f, 2.2f, 0.6f, 8.0f, 0.35f},
	{"tide", "Tide Glass", 4, 5, 0.45f,
	 {{C(2), C(10), C(44)}, {C(31), C(69), C(255)}, {C(200), C(247), C(255)}, {C(255), C(92), C(122)}},
	 0.25f, 3.5f, 0.65f, 7.0f, 0.4f},
	{"grass", "Tall Grass", 6, 11, 0.3f,
	 {{C(11), C(20), C(8)}, {C(47), C(107), C(31)}, {C(216), C(210), C(106)}, {C(255), C(179), C(71)}},
	 0.7f, 2.2f, 0.3f, 8.0f, 0.8f},
	{"canopy", "Canopy Light", 7, 8, 0.3f,
	 {{C(10), C(26), C(16)}, {C(18), C(48), C(26)}, {C(184), C(224), C(74)}, {C(255), C(241), C(184)}},
	 1.15f, 1.1f, 0.3f, 6.0f, 1.3f},
	{"fern", "Fern Hollow", 9, 11, 0.35f,
	 {{C(5), C(13), C(12)}, {C(15), C(77), C(58)}, {C(111), C(208), C(140)}, {C(232), C(240), C(200)}},
	 0.45f, 2.6f, 0.5f, 8.0f, 0.7f},
	{"oldgrowth", "Old Growth", 10, 12, 0.35f,
	 {{C(12), C(8), C(5)}, {C(58), C(36), C(20)}, {C(143), C(179), C(57)}, {C(232), C(217), C(168)}},
	 0.3f, 3.0f, 0.45f, 10.0f, 0.45f},
	/* prob_b .55 -> .6 (Task 7): at .55 the layer sequence has runs of 7 grass-only layers (up to ~19 s
	 * with no flower layer readable); at .6 the longest run is 6, so one of the 7 layers is always flowers */
	{"meadow", "Wildflower Meadow", 6, 13, 0.6f,
	 {{C(14), C(22), C(10)}, {C(52), C(104), C(34)}, {C(246), C(238), C(214)}, {C(255), C(190), C(60)}},
	 0.7f, 2.2f, 0.35f, 8.0f, 0.9f},
	{"poppy", "Poppy Fall", 14, 15, 0.3f,
	 {{C(18), C(4), C(8)}, {C(110), C(10), C(16)}, {C(255), C(62), C(30)}, {C(255), C(196), C(140)}},
	 0.6f, 2.4f, 0.4f, 6.0f, 0.8f},
	{"iris", "Iris Throat", 16, 15, 0.3f,
	 {{C(10), C(4), C(20)}, {C(59), C(26), C(120)}, {C(190), C(160), C(255)}, {C(255), C(210), C(63)}},
	 0.4f, 3.0f, 0.45f, 9.0f, 0.5f},
	{"bluebonnet", "Bluebonnet Field", 17, 17, 0.0f,
	 {{C(5), C(12), C(30)}, {C(24), C(50), C(170)}, {C(120), C(150), C(255)}, {C(245), C(241), C(228)}},
	 0.6f, 2.4f, 0.35f, 8.0f, 0.8f},
};

const og_look *og_look_get(int i)
{
	return (i >= 0 && i < OG_NLOOKS) ? &LOOKS[i] : NULL;
}

int og_look_find(const char *id)
{
	if (!id)
		return -1;
	for (int i = 0; i < OG_NLOOKS; i++)
		if (strcmp(LOOKS[i].id, id) == 0)
			return i;
	return -1;
}
