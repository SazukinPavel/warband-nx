/* Switch entry point: log to the SD card, set up the game directory, start the lifted game. */
#include <switch.h>
#include <time.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <stdint.h>
#include <stdalign.h>
#include "wn_decls.h"
#include "wn_host.h"

/* the heap must hold the game (1.4-1.7 GB): run as an application (title takeover), not as an applet */
u32 __nx_applet_type = AppletType_Default;

FILE *wnx_stdout, *wnx_stdin;

/* the tour's second line "#logsync": the log and the journal are committed to the card every second, so that a crash of
 * the whole console leaves them (a file's data after its last fsync is lost with it: exp7's log on 12-28) */
int wnx_log_commit;
static void log_flusher(void *p) {
    (void)p;
    for (;;) { svcSleepThread(1000000000ull); fflush(stderr); if (wnx_log_commit) fsync(fileno(stderr)); }
}
void wnx_log_open(void) {
#ifdef WN_DKGL      /* a log of its own: a run of the Mesa build after it would overwrite wn_log.txt */
#ifndef WN_BENCH_TAG
#define WN_BENCH_TAG ""
#endif
#ifdef WN_FINAL      /* the log of the run before is kept beside the journals, if they are on (wn_nx_playlog.c) */
    {
        struct stat st_; char keep[128];
        if (!stat(WN_NX_GAMEDIR "play", &st_) && !stat(WN_NX_GAMEDIR "wn_log_dk" WN_BENCH_TAG ".txt", &st_) && st_.st_size > 0) {
            snprintf(keep, sizeof keep, WN_NX_GAMEDIR "play/log_%lld.txt", (long long)time(NULL));
            rename(WN_NX_GAMEDIR "wn_log_dk" WN_BENCH_TAG ".txt", keep);
        }
    }
#endif
    freopen(WN_NX_GAMEDIR "wn_log_dk" WN_BENCH_TAG ".txt", "w", stderr);     /* a variant build (VARIANT=): a log of its own */
#else
    freopen(WN_NX_GAMEDIR "wn_log.txt", "w", stderr);
#endif
    /* the log is written by a thread of its own once a second, not line by line from the game's threads: each
     * line was a card write inside a frame (the [wn] statistics every few seconds on the logic thread). The exit,
     * the watchdog and the crash handler flush it (wnx_exit_process, __libnx_exception_handler). */
    static char logbuf[64 << 10];
    static Thread flusher;
    /* 0x3f was outside what the homebrew loader allows its programs (28..59, nx-hbloader's hbl.json): that thread was
     * never made, and a run that ended without the exit or the crash handler lost up to 64 KB of its log */
    Result frc = threadCreate(&flusher, log_flusher, NULL, NULL, 0x8000, 0x3b, 2);
    if (R_SUCCEEDED(frc)) frc = threadStart(&flusher);
    setvbuf(stderr, logbuf, R_SUCCEEDED(frc) ? _IOFBF : _IOLBF, sizeof logbuf);
    if (R_FAILED(frc)) fprintf(stderr, "[wn] log thread: %#x, the log is written line by line\n", (unsigned)frc);
    else fprintf(stderr, "[wn] log thread: on, the log goes to the card every second\n");
}

/* what is in the log so far goes to the card now: the steps of the start that can end the program at once (a failed
 * deko3d or system call aborts past the crash handler) */
void wnx_log_sync(void) { fflush(stderr); fsync(fileno(stderr)); }

/* quit with other threads still running: logs to the card, then the kernel ends every thread at once */
void wnx_exit_process(int status) __attribute__((noreturn));
void wnx_exit_process(int status) {
    fprintf(stderr, "[wn] exit %d\n", status);
    fflush(NULL);
    fsync(fileno(stderr));
    /* tell the applet manager first that this is an orderly exit (what libnx does for an NSO: the application's
     * SelfExit / the library applet's ExitProcessAndReturn, then it waits to be ended); a bare svcExitProcess made
     * the system report an error after every quit (12-12). __nx_applet_exit_mode=1: appletExit sets that exit up as
     * the loader's return function, which then runs it. */
    extern u32 __nx_applet_exit_mode;
    __nx_applet_exit_mode = 1;
    LoaderReturnFn hb = envGetExitFuncPtr(), ret = hb;
    for (int i = 0; i < 4 && ret == hb; i++) {     /* the last reference to the applet service runs that set-up */
        appletExit();
        ret = envGetExitFuncPtr();
    }
    if (ret && ret != hb) ret(status);              /* never back into hbloader with the game's threads running */
    svcExitProcess();
    __builtin_unreachable();
}

static const char *tour_module;     /* the tour's own choice of mod */
static void *game_thread(void *p) {
    (void)p;
    extern void wnx_pin_core(int, const char *);
    wnx_pin_core(0, "logic");
    /* the mod chosen in the launcher: one argument "-sm <module>" (the game joins its arguments without spaces) */
    extern const char *ctl_module_arg(void);
    static char *gargv[] = {"mb_warband_linux", NULL, NULL};
    gargv[1] = (char *)(tour_module ? tour_module : ctl_module_arg());
    fprintf(stderr, "[wn] module: %s\n", gargv[1] ? gargv[1] : "Native");
    int r = wn_runtime_start(gargv[1] ? 2 : 1, gargv, WN_NX_GAMEDIR "mb_warband_linux", 8 << 20);
    return (void *)(intptr_t)r;
}

int main(int argc, char **argv) {
    wnx_log_open();
#ifdef WN_FASTALLOC
    { extern void wnx_alloc_setup(void); wnx_alloc_setup(); }     /* small allocations from size classes (wn_nx_alloc.c) */
#endif
#ifdef WN_PGO      /* profile-recording build: libgcov writes <GCOV_PREFIX>/<object name>.gcda (the build path's parts dropped: WN_GCOV_STRIP) */
    mkdir("sdmc:/switch/warband/pgo", 0777);
    setenv("GCOV_PREFIX", "sdmc:/switch/warband/pgo", 1);
#ifndef WN_GCOV_STRIP
#define WN_GCOV_STRIP "5"
#endif
    setenv("GCOV_PREFIX_STRIP", WN_GCOV_STRIP, 1);      /* the depth of GENOUT (build/Makefile.nx) */
    fprintf(stderr, "[wn] PGO: recording the profile\n");
#endif
    /* the game keeps its options and saves in $HOME/.mbwarband */
    /* without the device: the game mkdirs every prefix of $HOME/.mbwarband, and newlib crashes on a
     * mkdir("/sdmc:") (FindDevice -1 indexes the devoptab table). The default device is sdmc after chdir */
    const char *dir = strchr(WN_NX_GAMEDIR, ':') ? strchr(WN_NX_GAMEDIR, ':') + 1 : WN_NX_GAMEDIR;
    char home[256];
    snprintf(home, sizeof home, "%shome", dir);
#ifndef WN_BENCH_TAG
#define WN_BENCH_TAG ""
#endif
    {   /* the tour (wn_nx_tour.c) plays in a home of its own: its own options and a copy of a save, the player's untouched */
        FILE *t = fopen(WN_NX_GAMEDIR "tour" WN_BENCH_TAG ".txt", "r");
        if (t) {      /* its first line may be "#module <folder>": that mod, and the launcher is not shown */
            char l[96], m[64];
            if (fgets(l, sizeof l, t) && sscanf(l, "#module %63[^\r\n]", m) == 1) {
                static char a[80];
                snprintf(a, sizeof a, "-sm %s", m);
                tour_module = a;
                setenv("WN_NO_LAUNCHER", "1", 1);
                if (fgets(l, sizeof l, t) && !strncmp(l, "#logsync", 8)) wnx_log_commit = 1;
            }
            fclose(t); snprintf(home, sizeof home, "%stourhome", dir); extern int wnx_heap_count; wnx_heap_count = 1;
        }
    }
    setenv("HOME", home, 1);
    /* the controls screen (press - in the first two seconds), before SDL and the renderer take the screen */
    extern void wnx_controls_setup(void);
    wnx_controls_setup();
    wnx_stdout = stdout;
    wnx_stdin = stdin;
    u64 heap = 0;
    svcGetInfo(&heap, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    fprintf(stderr, "[wn] Warband (lifted) for Switch: applet type %d, memory %llu MB, image at %p (mod 64K %#llx vs %#llx)\n",
            (int)appletGetAppletType(), (unsigned long long)(heap >> 20), (void *)wn_image_base(),
            (unsigned long long)((uintptr_t)wn_image_base() & 0xffff), (unsigned long long)(WN_IMG_LO & 0xffff));
    wnx_log_sync();
    if (chdir(WN_NX_GAMEDIR) != 0) fprintf(stderr, "[wn] chdir %s failed\n", WN_NX_GAMEDIR);
    (void)argc; (void)argv;
    /* lifted code recurses as deep as the original, on host frames: give it a big native stack */
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64 << 20);
    pthread_t t;
    if (pthread_create(&t, &a, game_thread, NULL)) { fprintf(stderr, "[wn] cannot create the game thread\n"); return 1; }
    void *r;
    pthread_join(t, &r);
    return (int)(intptr_t)r;
}

/* SDL_GL_SwapWindow: cursor and frame statistics (wn_nx_prof.c) */
#include <SDL2/SDL.h>
void wnx_prof_swap(SDL_Window *w);
void wnx_SDL_GL_SwapWindow(SDL_Window *w) { wnx_prof_swap(w); }

/* the GL context: Mesa through SDL, or the deko3d layer, which presents to the default window itself */
#ifdef WN_DKGL
#include "dkgl/wn_dkgl.h"
/* no SDL window at all: SDL for the Switch always creates its window with OpenGL (SDL_video.c forces
 * SDL_WINDOW_OPENGL on __SWITCH__) and connects an EGL surface to the default native window, which deko3d's
 * swapchain then cannot take (dkSwapchainCreate failed in the game build, also with the flag cleared).
 * The game passes its window only to the SDL_GL_* functions and SDL_DestroyWindow, all of which are ours;
 * input runs through SDL_PollEvent, which needs no window. */
static int win_w = 1280, win_h = 720;
static char fake_window;
SDL_Window *wnx_SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 flags) {
    (void)t; (void)x; (void)y; (void)flags;
    if (w > 0 && h > 0) { win_w = w; win_h = h; }
    return (SDL_Window *)&fake_window;
}
void wnx_SDL_DestroyWindow(SDL_Window *w) { (void)w; }
void wnx_window_size(int *w, int *h) { *w = win_w; *h = win_h; }
SDL_GLContext wnx_SDL_GL_CreateContext(SDL_Window *w) {
    (void)w;
    extern int wnx_aa_mode(void);      /* the launcher (wn_nx_setup.c): 2 = MSAA 4x, made by the layer (wn_nx_post.c stands aside) */
    dkgl_request_msaa(wnx_aa_mode() == 2 ? 4 : 0);
    {   /* a mod with GLSL of its own: its programs, translated on the PC (tools/dk), are in its folder */
        extern const char *dkgl_mod_shaders, *ctl_module_arg(void);
        static char d[160];
        const char *m = tour_module ? tour_module : ctl_module_arg();
        if (m) {
            snprintf(d, sizeof d, "%sModules/%s/dkshaders/programs.bin", WN_NX_GAMEDIR, m + 4);
            if (!access(d, R_OK)) { *strrchr(d, '/') = 0; dkgl_mod_shaders = d; }
        }
    }
    if (!dkgl_init(nwindowGetDefault(), win_w, win_h, WN_NX_GAMEDIR "dkshaders")) return NULL;
    return (SDL_GLContext)(uintptr_t)1;
}
void wnx_SDL_GL_DeleteContext(SDL_GLContext c) { (void)c; }
int wnx_SDL_GL_MakeCurrent(SDL_Window *w, SDL_GLContext c) { (void)w; (void)c; return 0; }
int wnx_SDL_GL_SetSwapInterval(int n) { dkgl_set_swap_interval(n); return 0; }
void wnx_present(SDL_Window *w) { (void)w; dkgl_swap(); }
#else
SDL_Window *wnx_SDL_CreateWindow(const char *t, int x, int y, int w, int h, Uint32 flags) {
    return SDL_CreateWindow(t, x, y, w, h, flags);
}
void wnx_SDL_DestroyWindow(SDL_Window *w) { SDL_DestroyWindow(w); }
SDL_GLContext wnx_SDL_GL_CreateContext(SDL_Window *w) { return SDL_GL_CreateContext(w); }
void wnx_SDL_GL_DeleteContext(SDL_GLContext c) { SDL_GL_DeleteContext(c); }
int wnx_SDL_GL_MakeCurrent(SDL_Window *w, SDL_GLContext c) { return SDL_GL_MakeCurrent(w, c); }
int wnx_SDL_GL_SetSwapInterval(int n) { return SDL_GL_SetSwapInterval(n); }
void wnx_present(SDL_Window *w) { SDL_GL_SwapWindow(w); }
#endif

/* crash reports into wn_log.txt: pc/lr/far as offsets from the module start (symbolise with warband.elf),
 * plus code addresses found on the stack */
alignas(16) u8 __nx_exception_stack[0x4000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
extern char __end__[];
extern void _start(void);
void __libnx_exception_handler(ThreadExceptionDump *ctx) {
    uint64_t base = (uint64_t)(uintptr_t)&_start, end = (uint64_t)(uintptr_t)__end__;
    fprintf(stderr, "[wn] CRASH desc %#x pc base+%#llx lr base+%#llx far %#llx sp %#llx\n", ctx->error_desc,
            (unsigned long long)(ctx->pc.x - base), (unsigned long long)(ctx->lr.x - base),
            (unsigned long long)ctx->far.x, (unsigned long long)ctx->sp.x);
    for (int i = 0; i < 29; i++) fprintf(stderr, "  x%d=%#llx%s", i, (unsigned long long)ctx->cpu_gprs[i].x, i % 4 == 3 ? "\n" : "");
    fprintf(stderr, "\n  stack:");
    const uint64_t *sp = (const uint64_t *)(uintptr_t)ctx->sp.x;
    int n = 0;
    for (int i = 0; i < 4096 && n < 40; i++)
        if (sp[i] >= base && sp[i] < end) { fprintf(stderr, " base+%#llx", (unsigned long long)(sp[i] - base)); n++; }
    fprintf(stderr, "\n");
    fflush(stderr);
    svcExitProcess();
}
