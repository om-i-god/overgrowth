/* og_pad_probe: what SDL (the same static SDL3 the plugin links) sees of your game controllers, read from a thread
 * that is not the main one, as Overgrowth's reader reads them. Prints the SDL version, each pad (name, type, GUID),
 * then button and axis events as text. Handles hotplug.
 * Usage: og_pad_probe [--seconds N]   (default 30; Ctrl+C stops early) */
#include <SDL3/SDL.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int seconds = 30;
static SDL_ThreadID main_id;
static int result;

static void print_pad(SDL_JoystickID id)
{
	char guid[64];
	SDL_GUIDToString(SDL_GetGamepadGUIDForID(id), guid, (int)sizeof guid);
	const char *name = SDL_GetGamepadNameForID(id);
	const char *type = SDL_GetGamepadStringForType(SDL_GetGamepadTypeForID(id));
	printf("pad %u: \"%s\"  type=%s  guid=%s\n", (unsigned)id, name ? name : "?", type ? type : "unknown", guid);
}

/* the reader: SDL_Init, the pump and SDL_Quit all on this thread, as in the plugin (a plain OS thread, not an SDL one) */
static int read_pads(void)
{
	printf("reader thread %llu, main thread %llu: %s\n", (unsigned long long)SDL_GetCurrentThreadID(),
	       (unsigned long long)main_id, SDL_GetCurrentThreadID() == main_id ? "SAME (wrong)" : "not the main thread");
	/* OBS is not an SDL window: pads must report while another app has focus (the plugin sets the same) */
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	if (!SDL_Init(SDL_INIT_GAMEPAD)) {
		fprintf(stderr, "SDL_Init(GAMEPAD) failed: %s\n", SDL_GetError());
		return 1;
	}
	int count = 0;
	SDL_JoystickID *ids = SDL_GetGamepads(&count);
	printf("%d pad%s\n", count, count == 1 ? "" : "s");
	for (int i = 0; ids && i < count; i++)
		print_pad(ids[i]);
	SDL_free(ids);
	printf("listening for %d s (Ctrl+C to stop)\n", seconds);
	fflush(stdout);

	/* SDL_EVENT_GAMEPAD_ADDED arrives for every pad already connected, which opens it */
	Uint64 end = SDL_GetTicks() + (Uint64)seconds * 1000;
	int quit = 0;
	while (!quit && SDL_GetTicks() < end) {
		SDL_Event e;
		while (SDL_PollEvent(&e)) {
			switch (e.type) {
			case SDL_EVENT_QUIT:
				quit = 1;
				break;
			case SDL_EVENT_GAMEPAD_ADDED:
				if (SDL_OpenGamepad(e.gdevice.which)) {
					printf("+ connected  ");
					print_pad(e.gdevice.which);
				} else {
					printf("+ pad %u could not be opened: %s\n", (unsigned)e.gdevice.which, SDL_GetError());
				}
				break;
			case SDL_EVENT_GAMEPAD_REMOVED: {
				SDL_Gamepad *g = SDL_GetGamepadFromID(e.gdevice.which);
				printf("- disconnected pad %u\n", (unsigned)e.gdevice.which);
				if (g)
					SDL_CloseGamepad(g);
				break;
			}
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			case SDL_EVENT_GAMEPAD_BUTTON_UP:
				printf("pad %u button %-14s %s\n", (unsigned)e.gbutton.which,
				       SDL_GetGamepadStringForButton((SDL_GamepadButton)e.gbutton.button),
				       e.gbutton.down ? "down" : "up");
				break;
			case SDL_EVENT_GAMEPAD_AXIS_MOTION:
				printf("pad %u axis   %-14s %6d\n", (unsigned)e.gaxis.which,
				       SDL_GetGamepadStringForAxis((SDL_GamepadAxis)e.gaxis.axis), e.gaxis.value);
				break;
			default:
				break;
			}
		}
		fflush(stdout);
		SDL_Delay(8); /* the plugin's pump interval with a pad */
	}
	SDL_Quit();
	return 0;
}

#ifdef _WIN32
static DWORD WINAPI reader(LPVOID arg)
#else
static void *reader(void *arg)
#endif
{
	(void)arg;
	result = read_pads();
	return 0;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
			seconds = atoi(argv[++i]);
			if (seconds < 0)
				seconds = 0;
		} else {
			fprintf(stderr, "usage: %s [--seconds N]\n", argv[0]);
			return 2;
		}
	}
	int v = SDL_GetVersion();
	printf("SDL %d.%d.%d (%s)\n", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v),
	       SDL_GetRevision());
	fflush(stdout);
	main_id = SDL_GetCurrentThreadID();
#ifdef _WIN32
	HANDLE t = CreateThread(NULL, 0, reader, NULL, 0, NULL);
	if (!t) {
		fprintf(stderr, "could not start the reader thread\n");
		return 1;
	}
	WaitForSingleObject(t, INFINITE);
	CloseHandle(t);
#else
	pthread_t t;
	if (pthread_create(&t, NULL, reader, NULL) != 0) {
		fprintf(stderr, "could not start the reader thread\n");
		return 1;
	}
	pthread_join(t, NULL);
#endif
	return result;
}
