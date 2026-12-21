/* og_migrate — the one-time v0.1 settings migration, shared by the source (og_source.c, at create) and the
 * host test's `migrate` case. Header-only: the host test links libobs and og_core, not the plugin.
 *
 * v0.1 had `look` (default "grass", so often no user value) and `autocycle_min` (0 = off). A blob with either
 * as a user value migrates once: autocycle_min > 0 -> place "journey" whatever the look; else a user `look`
 * -> its mapped place; else (only autocycle_min = 0) the new default stays. An existing user `place` is never
 * overwritten. Both old keys are erased, so a second run does nothing. v0.1's `transition` and `detail` are
 * erased too (always: nothing reads them). */
#pragma once
#include <obs-module.h>
#include "core/og_world.h"

static inline void og_migrate(obs_data_t *st)
{
	if (!st)
		return;
	/* v0.1's other keys, gone in v0.2: Transition (s) and Detail */
	obs_data_erase(st, "transition");
	obs_data_erase(st, "detail");
	int has_look = obs_data_has_user_value(st, "look"), has_ac = obs_data_has_user_value(st, "autocycle_min");
	if (!has_look && !has_ac)
		return;
	if (!obs_data_has_user_value(st, "place")) {
		long long ac = has_ac ? obs_data_get_int(st, "autocycle_min") : 0;
		const char *look = has_look ? obs_data_get_string(st, "look") : NULL;
		if (ac > 0 || has_look) {
			const char *place = og_migrate_place(look, ac);
			obs_data_set_string(st, "place", place);
			blog(LOG_INFO, "[overgrowth] migrated look '%s' (auto-cycle %lld min) to place '%s'",
			     look ? look : "(default)", ac, place);
		}
	}
	obs_data_erase(st, "look");
	obs_data_erase(st, "autocycle_min");
}
