/* Test-only SDL replacement so the ARM build can run under qemu-arm without
 * any armhf SDL/GL libraries. Provides no video, no input, silent audio. */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
int SDL_Init(Uint32 f) { (void)f; return 0; }
const char *SDL_GetError(void) { return "fake"; }
int SDL_GL_SetAttribute(SDL_GLattr a, int v) { (void)a; (void)v; return 0; }
int SDL_GetDesktopDisplayMode(int i, SDL_DisplayMode *m) { (void)i; memset(m, 0, sizeof(*m)); m->w = 720; m->h = 480; return 0; }
SDL_Window *SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 f) { (void)t; (void)x; (void)y; (void)w; (void)h; (void)f; return (SDL_Window *)1; }
SDL_GLContext SDL_GL_CreateContext(SDL_Window *w) { (void)w; return (SDL_GLContext)1; }
int SDL_GL_SetSwapInterval(int i) { (void)i; return 0; }
void SDL_GL_GetDrawableSize(SDL_Window *w, int *x, int *y) { (void)w; *x = 720; *y = 480; }
int SDL_ShowCursor(int t) { (void)t; return 0; }
int SDL_NumJoysticks(void) { return 0; }
SDL_bool SDL_IsGameController(int i) { (void)i; return SDL_FALSE; }
SDL_GameController *SDL_GameControllerOpen(int i) { (void)i; return NULL; }
const char *SDL_GameControllerNameForIndex(int i) { (void)i; return ""; }
int SDL_PollEvent(SDL_Event *e) { (void)e; return 0; }
Uint32 SDL_GetTicks(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
void SDL_GL_SwapWindow(SDL_Window *w) { (void)w; usleep(1000); }
void SDL_Delay(Uint32 ms) { usleep(ms * 1000); }
void SDL_Quit(void) {}
SDL_bool SDL_SetHint(const char *a, const char *b) { (void)a; (void)b; return SDL_TRUE; }
void *SDL_GL_GetProcAddress(const char *n) { (void)n; return NULL; }
static SDL_AudioCallback cb; static void *ud;
static void *athread(void *x) { (void)x; static Uint8 buf[4096]; for (;;) { cb(ud, buf, sizeof buf); usleep(23000); } return NULL; }
SDL_AudioDeviceID SDL_OpenAudioDevice(const char *d, int c, const SDL_AudioSpec *w, SDL_AudioSpec *h, int a) {
    (void)d; (void)c; (void)a; *h = *w; cb = w->callback; ud = w->userdata; pthread_t t; pthread_create(&t, NULL, athread, NULL); return 1; }
void SDL_PauseAudioDevice(SDL_AudioDeviceID d, int p) { (void)d; (void)p; }
int SDL_InitSubSystem(Uint32 f) { (void)f; return 0; }
void SDL_GetVersion(SDL_version *v) { v->major = 2; v->minor = 0; v->patch = 0; }
int SDL_GetNumVideoDrivers(void) { return 0; }
const char *SDL_GetVideoDriver(int i) { (void)i; return ""; }
const char *SDL_GetCurrentVideoDriver(void) { return "fake"; }
void SDL_CloseAudioDevice(SDL_AudioDeviceID d) { (void)d; }
void SDL_QuitSubSystem(Uint32 f) { (void)f; }
