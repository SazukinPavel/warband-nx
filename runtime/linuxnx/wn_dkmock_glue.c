/* MODE=nxdkmock (x86 host): the game's window and GL context on the deko3d GL layer, which runs on the
 * hazard-checking deko3d stand-in (tools/dk/mock). Nothing is drawn; the hazard counts are printed at exit.
 * Shaders: $WN_DKSHADERS or ~/warband-nx-out/dkshaders. */
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include "../nx/dkgl/wn_dkgl.h"
#include "dkmock.h"

static int win_w = 1280, win_h = 720;
static void report(void) { dkmock_report(); }
SDL_Window *wnx_SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 flags) {
    if (w > 0 && h > 0) { win_w = w; win_h = h; }
    return SDL_CreateWindow(t, x, y, w, h, flags & ~(Uint32)SDL_WINDOW_OPENGL);
}
void wnx_SDL_DestroyWindow(SDL_Window *w) { SDL_DestroyWindow(w); }
SDL_GLContext wnx_SDL_GL_CreateContext(SDL_Window *w) {
    (void)w;
    char dir[512];
    extern const char *dkgl_mod_shaders;
    dkgl_mod_shaders = getenv("WN_DKSHADERS_MOD");
    const char *d = getenv("WN_DKSHADERS");
    if (!d) { snprintf(dir, sizeof dir, "%s/warband-nx-out/dkshaders", getenv("HOME")); d = dir; }
    if (!dkgl_init((void *)1, win_w, win_h, d)) return NULL;
    atexit(report);
    return (SDL_GLContext)(uintptr_t)1;
}
void wnx_SDL_GL_DeleteContext(SDL_GLContext c) { (void)c; }
int wnx_SDL_GL_MakeCurrent(SDL_Window *w, SDL_GLContext c) { (void)w; (void)c; return 0; }
int wnx_SDL_GL_SetSwapInterval(int n) { dkgl_set_swap_interval(n); return 0; }
void wnx_present(SDL_Window *w) {
    dkgl_swap();
    /* WN_SWAPHOOK=1: also call SDL_GL_SwapWindow (it fails on this window) so that an LD_PRELOAD profiler that
     * hooks it (~/warband_tools/prof/wbprof.so) sees the frames */
    static int hook = -1;
    if (hook < 0) hook = getenv("WN_SWAPHOOK") != NULL;
    if (hook) SDL_GL_SwapWindow(w);
}
