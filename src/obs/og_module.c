/* Overgrowth — OBS module entry: registers the Overgrowth source and hooks its own game controller reader. */
#include <obs-module.h>
#include "obs/og_gamepad.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("overgrowth", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Overgrowth: an endless pixel-art flight through eighteen places, music-reactive";
}

extern struct obs_source_info og_source_info; /* og_source.c */

bool obs_module_load(void)
{
	obs_register_source(&og_source_info);
	og_gamepad_load(); /* the reader starts on FINISHED_LOADING */
	blog(LOG_INFO, "[overgrowth] loaded");
	return true;
}

void obs_module_unload(void)
{
	og_gamepad_unload();
}
