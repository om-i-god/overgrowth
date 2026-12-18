/* Overgrowth — OBS module entry: registers the Overgrowth source. */
#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("overgrowth", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Overgrowth: an endless flight through a grown nature portal, music-reactive, twelve looks";
}

extern struct obs_source_info og_source_info; /* og_source.c */

bool obs_module_load(void)
{
	obs_register_source(&og_source_info);
	blog(LOG_INFO, "[overgrowth] loaded");
	return true;
}
