/* The twelve looks of the portal: which two procedures grow each one, its palette and parameters. */
#pragma once

#define OG_NLOOKS 12
#define OG_NPROCS 18 /* process ids 0..17, numbered exactly as in look-reference.html */

typedef struct og_look {
	const char *id;   /* settings value + hotkey suffix */
	const char *name; /* display name */
	int proc_a, proc_b; /* KA[i], KB[i] */
	float prob_b;       /* PB[i] */
	float pal[4][3];    /* bg, c1, c2, light — PALS[i] / 255 */
	float sky, fall, feedback, bump, shafts; /* PAR[i] */
} og_look;

const og_look *og_look_get(int i); /* NULL outside 0..OG_NLOOKS-1 */
int og_look_find(const char *id);  /* -1 when unknown */
