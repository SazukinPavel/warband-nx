/* The tour: a scripted walk through the whole game for one long diagnostic run (start, menus, a save, the world
 * map, windows, a town, custom battles), measured in segments. With tour<tag>.txt in the game directory (Switch)
 * or WN_TOUR=<file> (host test builds) the game follows the script, writes tour_result<tag>.txt next to it and
 * exits; the script is then renamed to .done so that the next launch is a normal game. It never saves.
 * Driven once per frame from the input layer, like the benchmark (wn_nx_bench.c), on the game's main thread.
 *
 * Script: one command per line, '#' starts a comment; coordinates are for the 1280x720 window.
 *   menu [timeout_s]          wait for the main menu (the loading screen over: 10 s of smooth frames, or
 *                             rgl_log's "Finished All")
 *   wait <ms>                 let the game run
 *   tap <x> <y>               left click; rtap <x> <y>: right click
 *   moveto <x> <y>            cursor there; move <dx> <dy>: relative (mouse look)
 *   wheel <n>                 mouse wheel
 *   key <name> [ms]           a key (SDL scancode name: Escape, Return, Space, C, Tab, F1, ...) held ms (100)
 *   down <name> / up <name>   hold / release a key (walking: down W ... wait ... up W)
 *   text <string>             typed text (names)
 *   seg <label>               a measured segment starts (the previous one ends); endseg ends it
 *   load <label> [timeout_s]  wait for a loading: it starts with a slow frame (>= 100 ms) or the next one, and
 *                             ends after 30 smooth frames (< 40 ms) in a row; its time is reported
 *   taprel <x> <y> [s]        click there every 5 s until a scene has captured the mouse
 *   rel <0|1> [timeout_s]     wait until the game has released / captured the mouse (a scene ended / started)
 *   shot <label>              a marker in the log (the host harness takes a screenshot there)
 *   say <text>                into the result
 *   par <0|1>, a2 <0|1>       parallel skeletons / object renders on or off (wn_par_*.c)
 *   loadsave                  load the first save from the main menu, checked and tried again
 *   place <0|1|2>             in a battle: 1 keeps the player in the thickest of the fight, 2 beside it, 0 lets go
 *   opt <name> <0|1>          an improvement (stream, deep, ps) off or on
 *   nav <0|1>                 the menus with the buttons (wn_nx_uinav.c), for this run only
 *   joy <button> [ms]         a controller button (a b x y l r zl zr plus minus left up right down) held ms (150)
 *   stick <l|r> <x> <y> [ms]  a stick pushed (-100..100, y down) for ms (500), then let go
 *   navstate <label>          the screen, the selection and the map's camera, into the result
 *                             (relaunch: the exit ends the homebrew loader too, so under title takeover the player starts it again by hand)
 *   end                       finish: result, exit */
#include <SDL2/SDL.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include "wn_nx_prof.h"

void wnx_input_tap(int x, int y);
void wnx_input_rtap(int x, int y);
void wnx_input_move(int dx, int dy);
void wnx_input_moveto(int x, int y);
void wnx_input_wheel(int y);
void wnx_input_key(int sc, int down);
void wnx_input_text(const char *t);
int wnx_input_relative(void);
void wnx_input_stick(int a, int v, int on);
void wnx_win_size(int *w, int *h);
void wnx_console_state(char *out, size_t n);     /* wn_nx_diag.c */
void dkgl_gpu_total(double *ms, unsigned *frames) __attribute__((weak));     /* deko3d build */
void dkgl_pass_report(char *out, size_t n, int reset) __attribute__((weak));
unsigned dkgl_tex_total(void) __attribute__((weak));
void dkgl_capture(const char *path) __attribute__((weak));
int dkgl_capture_busy(void) __attribute__((weak));
void dkgl_debug_variant(int v) __attribute__((weak));     /* debug variants of shaders (dkshaders/var) */
int dkgl_debug_nvar(void) __attribute__((weak));
void dkgl_water_dump(const char *dir) __attribute__((weak));
int dkgl_water_dump_finish(void) __attribute__((weak));
int dkgl_water_dump_state(void) __attribute__((weak));
extern int dkgl_resolve_direct __attribute__((weak));
extern int wn_par_enabled, wn_par_render_enabled;     /* wn_nx_bench.c */

#ifndef WN_BENCH_TAG
#define WN_BENCH_TAG ""
#endif

struct wnx_pack_stats { uint64_t card_reads, card_bytes, reads, from_window; };
extern struct wnx_pack_stats wnx_pack_stats __attribute__((weak));     /* wn_nx_pack.c (Switch) */
static int active = -1;
uint64_t wn_sample_frame;     /* the samplers' frame numbers (host: runtime/wn_main.c WN_SAMPLE_FRAMES; Switch: wn_nx_prof.c) */
static char *lines[512];
static int nlines, pc;
static char out_path[512], cfg_path[512];
static FILE *out;
static uint64_t t_start;      /* ticks: the first frame */

static double now_ms(void) { return wnx_prof_ms(wnx_prof_ticks()); }

static void put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void put(const char *fmt, ...) {
    char b[2048];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    fprintf(stderr, "[wn] tour: %s\n", b);
    if (out) { fprintf(out, "%s\n", b); fflush(out); }     /* no fsync per line: it was a 40 ms frame (rc19/rc20 battle 2); finish() syncs */
}

static int load_script(void) {
    const char *p;
#ifdef __SWITCH__
    p = WN_NX_GAMEDIR "tour" WN_BENCH_TAG ".txt";
    snprintf(out_path, sizeof out_path, "%s", WN_NX_GAMEDIR "tour_result" WN_BENCH_TAG ".txt");
#else
    p = getenv("WN_TOUR");
    if (!p) return 0;
    snprintf(out_path, sizeof out_path, "%s", p);
    char *sl = strrchr(out_path, '/');
    snprintf(sl ? sl + 1 : out_path, sizeof out_path - (size_t)(sl ? sl + 1 - out_path : 0), "tour_result.txt");
#endif
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    snprintf(cfg_path, sizeof cfg_path, "%s", p);
    char l[4000];
    while (fgets(l, sizeof l, f) && nlines < 512) {
        char *h = strchr(l, '#');
        if (h) *h = 0;
        char *e = l + strlen(l);
        while (e > l && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
        char *s = l;
        while (*s == ' ' || *s == '\t') s++;
        if (*s) lines[nlines++] = strdup(s);
    }
    fclose(f);
    {   /* used up now, not at the end: a tour left half-way used to play its script again at every launch */
        char done[600];
        snprintf(done, sizeof done, "%s.done", cfg_path);
        remove(done);
        rename(cfg_path, done);
        snprintf(cfg_path, sizeof cfg_path, "%s", done);
    }
    {   /* a result of an earlier launch (a chained tour) is kept: tour_result<tag>.1.txt, .2.txt, ... */
        FILE *o = fopen(out_path, "r");
        if (o) {
            fclose(o);
            char kept[600];
            for (int k = 1; k < 100; k++) {
                snprintf(kept, sizeof kept, "%.*s.%d.txt", (int)(strlen(out_path) - 4), out_path, k);
                FILE *e = fopen(kept, "r");
                if (!e) { rename(out_path, kept); break; }
                fclose(e);
            }
        }
    }
    out = fopen(out_path, "w");
    return nlines > 0;
}

/* ---------------------------------------------------------------- segments */
#define MAXF 65536
static struct {
    char label[64];
    int on;
    double t0, logic0, render0, other0, gpu0;
    unsigned gpuf0;
    uint64_t frames;
    float ft[MAXF];
    double worst;
    uint64_t mem_peak;
    struct { uint64_t no; float ms; } slow[6];
    uint64_t pk[4];                 /* the data pack's counters at the start */     /* the slowest frames: their numbers (host sampler: WN_SAMPLE_FRAMES) */
} seg;
static uint64_t mem_peak_all;

#include <malloc.h>
/* the memory the game really uses: the allocator's bytes in use, its peak so far on the Switch (the process' "used
 * memory" is the whole heap newlib reserved at the start: 3185 MB; mallinfo walks the heap: ~100 ms each time) */
static uint64_t mem_used(void) {
#ifdef __SWITCH__
    extern int64_t wnx_heap_live, wnx_heap_peak;     /* wn_nx_diag.c: counted in the allocator's wrappers */
    return (uint64_t)(wnx_heap_peak > 0 ? wnx_heap_peak : 0);
#else
    long pages = 0, rss = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f) { if (fscanf(f, "%ld %ld", &pages, &rss) != 2) rss = 0; fclose(f); }
    return (uint64_t)rss * 4096;
#endif
}

static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }

static void seg_end(void) {
    if (!seg.on) return;
    seg.on = 0;
    uint64_t m = mem_used();
    if (m > seg.mem_peak) seg.mem_peak = m;
    if (m > mem_peak_all) mem_peak_all = m;
    double wall = now_ms() - seg.t0, logic, render, other;
    wnx_prof_cpu(&logic, &render, &other);
    uint64_t n = seg.frames < MAXF ? seg.frames : MAXF;
    double f = n ? (double)n : 1, p50 = 0, p99 = 0, low = 0;
    if (n) {
        qsort(seg.ft, n, sizeof seg.ft[0], cmpf);
        p50 = seg.ft[n / 2]; p99 = seg.ft[(n * 99) / 100];
        uint64_t k = n / 100 ? n / 100 : 1;
        double s = 0;
        for (uint64_t i = n - k; i < n; i++) s += seg.ft[i];
        low = 1000.0 / (s / (double)k);
    }
    char gpu[64] = "";
    if (dkgl_gpu_total) {
        double g; unsigned gf;
        dkgl_gpu_total(&g, &gf);
        if (gf > seg.gpuf0) snprintf(gpu, sizeof gpu, ", GPU %.2f", (g - seg.gpu0) / (gf - seg.gpuf0));
    }
    char env[256];
    wnx_console_state(env, sizeof env);
    put("seg %s: %.1f s, %llu frames, %.1f fps, 1%% low %.1f fps | frame ms p50 %.1f p99 %.1f worst %.1f | per frame ms: "
        "logic %.2f, render %.2f, other threads %.2f%s | memory peak %llu MB | %s",
        seg.label, wall / 1000, (unsigned long long)seg.frames, seg.frames * 1000.0 / (wall > 0 ? wall : 1), low, p50, p99,
        seg.worst, (logic - seg.logic0) / f, (render - seg.render0) / f, (other - seg.other0) / f, gpu,
        (unsigned long long)(seg.mem_peak >> 20), env);
    {
        if (&wnx_pack_stats) {
            put("  data pack: %llu card reads (%.1f MB), %llu reads by the game's opens, %llu from the 2 MB windows",
                (unsigned long long)(wnx_pack_stats.card_reads - seg.pk[0]), (wnx_pack_stats.card_bytes - seg.pk[1]) / 1048576.0,
                (unsigned long long)(wnx_pack_stats.reads - seg.pk[2]), (unsigned long long)(wnx_pack_stats.from_window - seg.pk[3]));
        }
    }
    {
        char sl[256]; int k = 0;
        for (int i = 0; i < 6; i++)
            if (seg.slow[i].ms > 2 * p50 && k < 230) k += snprintf(sl + k, sizeof sl - k, " #%llu %.1f", (unsigned long long)seg.slow[i].no, seg.slow[i].ms);
        if (k) put("  slow frames (number, ms; the work before it is sampled as number-1):%s", sl);
    }
    if (dkgl_pass_report) {
        char pr[1500];
        dkgl_pass_report(pr, sizeof pr, 1);
        if (pr[0]) put("  GPU by pass, ms per frame: %s", pr);
    }
}

static void seg_begin(const char *label) {
    seg_end();
    memset(&seg, 0, sizeof seg);
    snprintf(seg.label, sizeof seg.label, "%s", label);
    seg.on = 1;
    seg.t0 = now_ms();
    {
        if (&wnx_pack_stats) { seg.pk[0] = wnx_pack_stats.card_reads; seg.pk[1] = wnx_pack_stats.card_bytes; seg.pk[2] = wnx_pack_stats.reads; seg.pk[3] = wnx_pack_stats.from_window; }
    }
    wnx_prof_cpu(&seg.logic0, &seg.render0, &seg.other0);
    if (dkgl_gpu_total) dkgl_gpu_total(&seg.gpu0, &seg.gpuf0);
    if (dkgl_pass_report) { char pr[8]; dkgl_pass_report(pr, sizeof pr, 1); }
}

/* ---------------------------------------------------------------- the script */
static double t_due, t_cmd, last_frame;
static int smooth, load_started;
static unsigned long frame_no;
static int sc(const char *name) {
    SDL_Scancode s = SDL_GetScancodeFromName(name);
    if (s == SDL_SCANCODE_UNKNOWN) put("unknown key %s", name);
    return (int)s;
}
/* "Finished All" written by this run: rgl_log.txt may still hold the last run's (the game rewrites it later) */
static long rgl_start = -1;
static long rgl_size(void) {
    FILE *f = fopen("rgl_log.txt", "r");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}
static int rgl_finished(void) {
    FILE *f = fopen("rgl_log.txt", "r");
    if (!f) return 0;
    char buf[4096];
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    if (n < rgl_start) rgl_start = 0;      /* rewritten */
    if (n <= rgl_start) { fclose(f); return 0; }
    long from = n > (long)sizeof buf - 1 ? n - (long)sizeof buf + 1 : 0;
    if (from < rgl_start) from = rgl_start;
    fseek(f, from, SEEK_SET);
    size_t k = fread(buf, 1, sizeof buf - 1, f);
    buf[k] = 0;
    fclose(f);
    return strstr(buf, "Finished All") != NULL;
}

static int relaunch;     /* "relaunch": at the end the homebrew loader starts this program again (the chained script) */
static void finish(void) {
    seg_end();
    { extern void wnx_pack_order_flush(void) __attribute__((weak)); if (wnx_pack_order_flush) wnx_pack_order_flush(); }
    char env[256];
    wnx_console_state(env, sizeof env);
    put("end: %.1f s since the first frame, memory peak %llu MB | %s", (now_ms() - wnx_prof_ms(t_start)) / 1000,
        (unsigned long long)(mem_peak_all >> 20), env);
#ifdef __SWITCH__
    {   /* a check of the counter: the allocator's own count, once (it walks the heap) */
        extern int64_t wnx_heap_live;
        struct mallinfo mi = mallinfo();
        put("heap now: counted %lld MB, mallinfo in use %u MB (arena %u MB)", (long long)(wnx_heap_live >> 20),
            (unsigned)mi.uordblks >> 20, (unsigned)mi.arena >> 20);
#ifdef WN_FASTALLOC
        { extern uint64_t wnx_alloc_chunks, wnx_alloc_refills; extern int wnx_alloc_on;
          put("small allocations: %s, %llu MB in size-class chunks, %llu refills", wnx_alloc_on ? "size classes" : "newlib",
              (unsigned long long)wnx_alloc_chunks, (unsigned long long)wnx_alloc_refills);
          extern uint64_t wnx_alloc_newlib_n[16], wnx_alloc_newlib_aligned;
          char hb[512]; int o = 0;
          for (int k = 0; k < 16; k++) if (wnx_alloc_newlib_n[k]) o += snprintf(hb + o, sizeof hb - o, " <=%zu:%llu", (size_t)16 << k, (unsigned long long)wnx_alloc_newlib_n[k]);
          put("still to newlib (requests by size):%s; aligned above 16: %llu", hb, (unsigned long long)wnx_alloc_newlib_aligned); }
#endif
    }
#endif
    if (out) { fclose(out); out = NULL; }
    fflush(NULL);
#ifdef __SWITCH__
    if (relaunch) {
        static const char self[] = "sdmc:/switch/warband_dk" WN_BENCH_TAG ".nro";
        Result r = envSetNextLoad(self, self);
        put("relaunch %s: %s", self, R_SUCCEEDED(r) ? "set" : "not possible here (start it again by hand)");
    }
    extern void wnx_exit_process(int) __attribute__((noreturn));
    wnx_exit_process(0);
#endif
    exit(0);
}

/* the data pack's reads since the last such line (after the start, each load, each entry into a scene) */
static void pack_line(void) {
    static uint64_t last[4];
    if (!&wnx_pack_stats) return;
    put("  data pack since the last such line: %llu card reads (%.1f MB), %llu reads by the opens, %llu from the windows",
        (unsigned long long)(wnx_pack_stats.card_reads - last[0]), (wnx_pack_stats.card_bytes - last[1]) / 1048576.0,
        (unsigned long long)(wnx_pack_stats.reads - last[2]), (unsigned long long)(wnx_pack_stats.from_window - last[3]));
    last[0] = wnx_pack_stats.card_reads; last[1] = wnx_pack_stats.card_bytes; last[2] = wnx_pack_stats.reads; last[3] = wnx_pack_stats.from_window;
}

/* where the player stands in a battle, kept up every 2 s (the soldiers move on, and a player left behind measured an empty
 * field): 1 = in the thickest of the fight, 2 = 70 m beside it, looking at it. Unhurt meanwhile. */
static int place, quiet, step(const char *l, double t);
static void place_tick(double t) {
    static double last;
    extern int wn_battle_spot(int *player, int *mount, int *who, int *in_it) __attribute__((weak));     /* wn_nx_playlog.c */
    int p, h, who, in_it; char c[300];
    if (!place || t - last < 2000 || !&wn_battle_spot) return;
    last = t;
    if (!wn_battle_spot(&p, &h, &who, &in_it)) return;
    double keep = t_cmd;
    int mv = h >= 0 ? h : p;
    snprintf(c, sizeof c, "ops 1721 3 %d 100 0 1721 3 %d 100 0", p, mv);
    quiet = 1;
    t_cmd = 0; step(c, t);
    if (who >= 0 && (place == 2 || !in_it)) {
        extern int wn_battle_side(float *px, float *py, float *deg) __attribute__((weak));
        float sx, sy, sd;
        if (place == 2) {
            if (!wn_battle_side(&sx, &sy, &sd)) { t_cmd = keep; quiet = 0; return; }
            snprintf(c, sizeof c, "ops 2124 1 100 701 1 1 729 2 1 %d 730 2 1 %d 791 1 1 725 2 1 %d 1711 2 %d 1", (int)(sx * 100), (int)(sy * 100), (int)sd, mv);
        }
        else snprintf(c, sizeof c, "ops 1710 2 1 %d 720 2 1 150 1711 2 %d 1", who, mv);
        t_cmd = 0; step(c, t);
    }
    quiet = 0; t_cmd = keep;
}

/* one step of the script; returns 1 when the command is finished */
static int step(const char *l, double t) {
    char c[32] = "", a[256] = "";
    int x = 0, y = 0;
    sscanf(l, "%31s", c);
    const char *rest = l + strlen(c);
    while (*rest == ' ') rest++;
    int first = t_cmd == 0;
    if (first) t_cmd = t;
    double el = t - t_cmd;
    if (!strcmp(c, "wait")) return el >= atof(rest);
    if (!strcmp(c, "menu")) {
        double to = *rest ? atof(rest) * 1000 : 600000;
        /* rgl_log's "Finished All" (on the Switch it can stay in a stdio buffer), or 10 s of smooth frames in
         * which no texture was made (the loading screen runs smoothly too, but loads textures) */
        static int good; static double last_check; static uint64_t last_frames; static unsigned last_tex;
        unsigned tex = dkgl_tex_total ? dkgl_tex_total() : 0;
        if (first) { good = 0; last_check = t; last_frames = wnx_prof_run.frames; last_tex = tex; }
        if (t - last_check >= 1000) {
            uint64_t fr = wnx_prof_run.frames;
            good = (fr - last_frames >= 50 && t > 20000 && dkgl_tex_total && tex == last_tex) ? good + 1 : 0;
            last_frames = fr; last_check = t; last_tex = tex;
            if (rgl_finished() || good >= 10) {
                /* the menu was ready at the start of the smooth seconds that showed it, not when they had passed */
                double at = (t - wnx_prof_ms(t_start)) / 1000, ready = rgl_finished() && good < 10 ? at : at - good;
                put("main menu: %.1f s after the first frame (ready at %.1f s%s)", at, ready, rgl_finished() ? ", rgl_log Finished All" : ": the first of 10 smooth seconds without new textures");
                pack_line();
                return 1;
            }
        }
        if (el > to) { put("menu: timeout"); return 1; }
        return 0;
    }
    if (!strcmp(c, "tap") || !strcmp(c, "rtap") || !strcmp(c, "moveto") || !strcmp(c, "move")) {
        sscanf(rest, "%d %d", &x, &y);
        int w, h; wnx_win_size(&w, &h);
        if (!strcmp(c, "move")) wnx_input_move(x, y);
        else {
            x = x * w / 1280; y = y * h / 720;
            if (c[0] == 't') wnx_input_tap(x, y); else if (c[0] == 'r') wnx_input_rtap(x, y); else wnx_input_moveto(x, y);
        }
        return 1;
    }
    if (!strcmp(c, "wheel")) { wnx_input_wheel(atoi(rest)); return 1; }
    if (!strcmp(c, "key")) {
        double hold = 100;
        sscanf(rest, "%255s %lf", a, &hold);
        static int k;
        if (first) { k = sc(a); wnx_input_key(k, 1); }
        if (el >= hold) { wnx_input_key(k, 0); return 1; }
        return 0;
    }
    if (!strcmp(c, "nav")) { extern int wnx_nav_on; wnx_nav_on = atoi(rest) != 0; put("menus with the buttons: %s", wnx_nav_on ? "on" : "off"); return 1; }
    if (!strcmp(c, "joy")) {      /* as the controller sends it (wn_nx_input.c translate) */
        static const char *const nm[] = {"a", "b", "x", "y", "ls", "rs", "l", "r", "zl", "zr", "plus", "minus", "left", "up", "right", "down"};
        double hold = 150;
        sscanf(rest, "%255s %lf", a, &hold);
        int b = -1;
        for (int i = 0; i < 16; i++) if (!strcmp(nm[i], a)) b = i;
        if (b < 0) { put("joy: unknown button %s", a); return 1; }
        if (first || el >= hold) {
            SDL_Event e;
            memset(&e, 0, sizeof e);
            e.type = first ? SDL_JOYBUTTONDOWN : SDL_JOYBUTTONUP;
            e.jbutton.button = (uint8_t)b;
            SDL_PushEvent(&e);
        }
        return !first && el >= hold;
    }
    if (!strcmp(c, "stick")) {
        double hold = 500;
        sscanf(rest, "%255s %d %d %lf", a, &x, &y, &hold);
        if (first || el >= hold)
            for (int i = 0; i < 2; i++) wnx_input_stick((a[0] == 'r' ? 2 : 0) + i, (i ? y : x) * 327, first);
        return !first && el >= hold;
    }
    if (!strcmp(c, "navstate")) {
        extern void wnx_uinav_state(char *out, size_t n) __attribute__((weak));
        char s[300] = "not in this build";
        if (wnx_uinav_state) wnx_uinav_state(s, sizeof s);
        put("navstate %s: %s", rest, s);
        return 1;
    }
    if (!strcmp(c, "down") || !strcmp(c, "up")) { sscanf(rest, "%255s", a); wnx_input_key(sc(a), c[0] == 'd'); return 1; }
    if (!strcmp(c, "text")) {      /* one character per frame (the game takes one per frame) */
        static size_t at;
        if (first) at = 0;
        if (!rest[at]) return 1;
        char ch[8] = {0};
        size_t k = 1;
        while (rest[at + k] && ((uint8_t)rest[at + k] & 0xC0) == 0x80) k++;
        memcpy(ch, rest + at, k < 7 ? k : 7);
        wnx_input_text(ch);
        at += k;
        return 0;
    }
    if (!strcmp(c, "variant")) {     /* variant N: shaders with debug variants draw with variant N (0: the real ones) */
        int n = dkgl_debug_nvar ? dkgl_debug_nvar() : 0;
        if (dkgl_debug_variant) dkgl_debug_variant(atoi(rest));
        put("variant %d (%d loaded)", atoi(rest), n);
        return 1;
    }
    if (!strcmp(c, "waterdump")) {     /* waterdump <name>: what the water's draws use, into <game>/waterdump/<name>/ */
        if (!dkgl_water_dump) { put("waterdump: not in this build"); return 1; }
        if (first) {
            char d[300];
#ifdef __SWITCH__
            mkdir(WN_NX_GAMEDIR "waterdump", 0777);
            snprintf(d, sizeof d, WN_NX_GAMEDIR "waterdump/%s", rest);
#else
            mkdir("waterdump", 0777);
            snprintf(d, sizeof d, "waterdump/%s", rest);
#endif
            mkdir(d, 0777);
            dkgl_water_dump(d);
            return 0;
        }
        /* until a frame with the water's draws is recorded (up to 8 s: the water may be out of view for a moment) */
        if (el < 300 || (dkgl_water_dump_state && dkgl_water_dump_state() < 3 && el < 8000)) return 0;
        put("waterdump %s: %d textures", rest, dkgl_water_dump_finish());
        return 1;
    }
    if (!strcmp(c, "seg")) { seg_begin(rest); return 1; }
    if (!strcmp(c, "endseg")) { seg_end(); return 1; }
    if (!strcmp(c, "say")) { put("%s", rest); return 1; }
    if (!strcmp(c, "shot") || !strcmp(c, "cap")) {     /* host: the harness takes it; cap on the console: a PAM file */
        if (first) { fprintf(stderr, "[wn] tour shot %s\n", rest); fflush(stderr); }
#ifdef __SWITCH__
        static int ncap;
        if (c[0] == 'c' && dkgl_capture) {
            if (!first) return !dkgl_capture_busy() || el > 20000;      /* the script goes on when the file is written (the last one was lost at the exit) */
            char p[300];
            mkdir(WN_NX_GAMEDIR "tourshots", 0777);
            snprintf(p, sizeof p, WN_NX_GAMEDIR "tourshots/%02d_%s.pam", ++ncap, rest);
            for (char *q = p + strlen(WN_NX_GAMEDIR "tourshots/"); *q; q++) if (*q == ' ' || *q == '/') *q = '_';
            dkgl_capture(p);
            return 0;
        }
#endif
        return 1;
    }
#ifndef __SWITCH__
    if (!strcmp(c, "hostsample")) {     /* host builds: WN_SAMPLE only while on (runtime/wn_main.c) */
        extern volatile int wn_sample_gate;
        wn_sample_gate = atoi(rest);
        return 1;
    }
#endif
    if (!strcmp(c, "sample")) {     /* the console's sampling profiler (wn_nx_prof.c): sample 1 / sample 0 <n> -> samples_<n>.bin */
        extern void wnx_sample_begin(int diag);
        extern void wnx_sample_end(int n);
        int on = 0, n = 0;
        sscanf(rest, "%d %d", &on, &n);
#ifdef __SWITCH__
        extern void wnx_pack_readlog(int on), wnx_pack_readlog_dump(const char *path);
        if (on) { wnx_sample_begin(1); wnx_pack_readlog(1); }
        else {
            wnx_sample_end(n);
            char p[96]; snprintf(p, sizeof p, WN_NX_GAMEDIR "readlog_%d.txt", n);
            wnx_pack_readlog_dump(p);      /* the pack's reads meanwhile (wn_nx_pack.c) */
        }
#else
        if (on) wnx_sample_begin(1); else wnx_sample_end(n);
#endif
        put("sampler %s", on ? "on" : "off");
        return 1;
    }
    if (!strcmp(c, "gpuprog")) {     /* GPU time by shader program in the following segments (costs some GPU time itself) */
        extern int dkgl_pass_programs __attribute__((weak));
        if (&dkgl_pass_programs) dkgl_pass_programs = atoi(rest);
        return 1;
    }
    if (!strcmp(c, "resolve")) {
        if (&dkgl_resolve_direct) { dkgl_resolve_direct = atoi(rest); put("resolve %s", dkgl_resolve_direct ? "direct into the swapchain" : "through ms_resolved and a copy"); }
        return 1;
    }
    if (!strcmp(c, "par")) { wn_par_enabled = atoi(rest); return 1; }
    if (!strcmp(c, "parfb")) {      /* fill_buffers' record loop on several cores (wn_par_fb.c, PAR_FB=1) */
        extern int wn_par_fb_enabled __attribute__((weak));
        if (&wn_par_fb_enabled) { wn_par_fb_enabled = atoi(rest); put("fill_buffers on several cores: %s", wn_par_fb_enabled ? "on" : "off"); }
        return 1;
    }
    if (!strcmp(c, "place")) { place = atoi(rest); put("player %s", place == 1 ? "kept in the thick of the fight" : place == 2 ? "kept 70 m beside the fight" : "left alone"); return 1; }
    if (!strcmp(c, "opt")) {      /* opt <name> <0|1>: one improvement off or on, for the comparison in one run */
        extern int wn_par_stream __attribute__((weak)), wn_ent_deep __attribute__((weak)), wn_ps_native __attribute__((weak)), dkgl_ms_comp __attribute__((weak));
        int v = 0; sscanf(rest, "%255s %d", a, &v);
        int *o = !strcmp(a, "stream") ? &wn_par_stream : !strcmp(a, "deep") ? &wn_ent_deep : !strcmp(a, "ps") ? &wn_ps_native : !strcmp(a, "mscomp") ? &dkgl_ms_comp : NULL;
        if (o) { *o = v; put("opt %s %d", a, v); } else put("opt %s: not in this build", a);
        return 1;
    }
    if (!strcmp(c, "a2")) { wn_par_render_enabled = atoi(rest); return 1; }
    if (!strcmp(c, "rel")) {
        int want = 0; double to = 180;
        sscanf(rest, "%d %lf", &want, &to);
        if (wnx_input_relative() == want) { put("rel %d after %.1f s", want, el / 1000); pack_line(); return 1; }
        if (el > to * 1000) { put("rel %d: timeout after %.0f s", want, to); return 1; }
        return 0;
    }
    if (!strcmp(c, "taprel")) {      /* taprel <x> <y> [timeout_s]: a click every 5 s until a scene has the mouse (a message
                                      * of the game that comes only sometimes before a battle) */
        int x = 0, y = 0; double to = 60; static double t_tap;
        sscanf(rest, "%d %d %lf", &x, &y, &to);
        if (first) t_tap = 0;
        if (wnx_input_relative()) return 1;
        if (el > to * 1000) { put("taprel: no scene after %.0f s", to); return 1; }
        if (el - t_tap >= 5000) { t_tap = el; wnx_input_tap(x, y); }
        return 0;
    }
    if (!strcmp(c, "load")) {
        double to = 120;
        sscanf(rest, "%255s %lf", a, &to);
        static double t_slow, t_long;     /* t_long: the last very long frame */
        if (first) { smooth = 0; load_started = 0; t_slow = 0; t_long = 0; }
        double ft = t - last_frame;
        if (ft >= 1200) t_long = el;
        if (!load_started && ft >= 100) { load_started = 1; t_slow = el; }
        if (!load_started && el > 3000) { load_started = 1; put("load %s: no slow frame in 3 s", a); }
        smooth = ft < 40 ? smooth + 1 : 0;
        if (load_started && smooth >= 30) {
            double end = el - 30 * 16.7;
            put("load %s: %.2f s (first slow frame after %.2f s)", a, end > 0 ? end / 1000 : 0, t_slow / 1000);
            pack_line();
#ifdef __SWITCH__
            {   /* where the memory went (12-19: the peak grew 110 MB at the save load) */
                extern int64_t wnx_heap_live, wnx_heap_peak;
                extern size_t wn_mopp_mem(void) __attribute__((weak)), wn_bmm_mem(void) __attribute__((weak));
                put("  memory: in use %lld MB, peak %lld MB; MOPP cache %.1f MB, map faces index %.1f MB",
                    (long long)(wnx_heap_live >> 20), (long long)(wnx_heap_peak >> 20),
                    wn_mopp_mem ? wn_mopp_mem() / 1048576.0 : 0.0, wn_bmm_mem ? wn_bmm_mem() / 1048576.0 : 0.0);
            }
#endif
            return 1;
        }
        if (load_started && el - t_long > 12000) {     /* a big battle is never smooth: over when no frame took long for 12 s */
            put("load %s: %.2f s (then no frame over 1.2 s for 12 s, but not smooth)", a, t_long / 1000);
            return 1;
        }
        if (el > to * 1000) { put("load %s: timeout after %.0f s", a, to); return 1; }
        return 0;
    }
    if (!strcmp(c, "setcfg")) {      /* setcfg <key> <value>: the game's rgl_config.txt (of the tour's home) for the next launch */
        char key[128], val[128], path[300], *lines[256];
        int n = 0;
        if (sscanf(rest, "%127s %127s", key, val) != 2) return 1;
        snprintf(path, sizeof path, "%s/.mbwarband/rgl_config.txt", getenv("HOME") ? getenv("HOME") : ".");
        FILE *f = fopen(path, "r");
        char lb[512];
        int found = 0;
        while (f && n < 256 && fgets(lb, sizeof lb, f)) {
            char k2[128];
            if (sscanf(lb, "%127s", k2) == 1 && !strcmp(k2, key)) { snprintf(lb, sizeof lb, "%s = %s\n", key, val); found = 1; }
            lines[n++] = strdup(lb);
        }
        if (f) fclose(f);
        if (!found && n < 256) { snprintf(lb, sizeof lb, "%s = %s\n", key, val); lines[n++] = strdup(lb); }
        f = fopen(path, "w");
        for (int i = 0; i < n; i++) { if (f) fputs(lines[i], f); free(lines[i]); }
        if (f) fclose(f);
        put("setcfg %s = %s (%s)", key, val, f ? "written" : "not written");
        return 1;
    }
    if (!strcmp(c, "chain")) {       /* chain <file in the game folder>: the script of the next launch */
        char from[300];
        sscanf(rest, "%255s", a);
#ifdef __SWITCH__
        snprintf(from, sizeof from, "%s%s", WN_NX_GAMEDIR, a);
        int ok = !rename(from, WN_NX_GAMEDIR "tour" WN_BENCH_TAG ".txt");
#else
        snprintf(from, sizeof from, "%s", a);
        int ok = 0;
#endif
        put("chain %s: %s", a, ok ? "the next launch plays it" : "not found");
        return 1;
    }
    if (!strcmp(c, "relaunch")) { relaunch = 1; put("relaunch at the end"); return 1; }
    if (!strcmp(c, "hd")) {      /* hd 0|1: HD textures for the next launch (controls.txt hd=, the folder renamed now) */
        extern void ctl_set_hd(int on);
        extern void ctl_save(void);
        extern void ctl_apply_hd(void);
        extern int ctl_hd_available(void);
        ctl_set_hd(atoi(rest));
        ctl_save();
        ctl_apply_hd();
        put("hd %d for the next launch%s", atoi(rest), ctl_hd_available() ? "" : " (no TexturesHD on the card)");
        return 1;
    }
    if (!strcmp(c, "loadsave")) {      /* the main menu's Load Game, the first save, Load; again when nothing was loaded (a click
                                        * during a picture's 4 s frame is lost: 12-28); after 3 times on to the script's "chain" or "end" */
        extern int wn_game_loaded(void) __attribute__((weak));
        static int st, tries, my, rx; static double at;      /* loadsave [y of Load Game] [x of the save]: 328 230 */
        if (first) { st = 0; tries = 0; at = el; my = 328; rx = 230; sscanf(rest, "%d %d", &my, &rx); }
        int w, h; wnx_win_size(&w, &h);
        #define TAP(x, y) wnx_input_tap((x) * w / 1280, (y) * h / 720)
        #define NEXT(ms) (el - at >= (ms) ? (at = el, st++, 1) : 0)
        if (st > 0 && &wn_game_loaded && wn_game_loaded()) { put("loadsave: loading after %d tr%s", tries, tries == 1 ? "y" : "ies"); return 1; }
        if (st == 0 && NEXT(1500)) { tries++; TAP(186, my); }
        else if (st == 1 && NEXT(4000)) TAP(rx, 130);
        else if (st == 2 && NEXT(1500)) TAP(993, 668);
        else if (st == 3 && NEXT(15000)) {      /* Cancel, if the list of saves is open */
            put("loadsave: nothing loaded, try %d", tries);
            TAP(741, 668);
            if (tries < 3) st = 0;
            else {
                while (pc + 1 < nlines && strncmp(lines[pc + 1], "chain", 5) && strcmp(lines[pc + 1], "end")) pc++;
                put("loadsave: given up, on to: %s", pc + 1 < nlines ? lines[pc + 1] : "the end");
                return 1;
            }
        }
        #undef TAP
        #undef NEXT
        return 0;
    }
    if (!strcmp(c, "ops")) {     /* ops <opcode> <n> <param>... [<opcode> <n> ...]: the game's own operations, run as a
                                    * Statement_block (0x1055840) from here (e.g. 1911 1 <mt> 1910 1 <scene> 2048 0: enter a scene) */
        extern int wn_game_loaded(void) __attribute__((weak));
        if (!quiet && &wn_game_loaded && !wn_game_loaded()) { put("ops: no campaign loaded, left out"); return 1; }      /* they read the campaign: a crash */
        typedef struct { long long code; int n, pad; long long p[16]; int tail, pad2; } op_t;      /* 0x98 bytes, as Statement_block::read makes them */
        _Static_assert(sizeof(op_t) == 0x98, "Operation is 0x98 bytes");
        static op_t ops[32];
        static struct { op_t *ops; int n; unsigned char parsed, pad[3]; } blk;
        int nops = 0; const char *q = rest; char *e;
        memset(ops, 0, sizeof ops);
        while (nops < 32) {
            long long code = strtoll(q, &e, 0); if (e == q) break; q = e;
            int n = (int)strtol(q, &e, 0); if (e == q || n < 0 || n > 16) break; q = e;
            ops[nops].code = code; ops[nops].n = n; ops[nops].tail = -1;
            for (int i = 0; i < n; i++) { ops[nops].p[i] = strtoll(q, &e, 0); q = e; }
            nops++;
        }
        blk.ops = ops; blk.n = nops; blk.parsed = 0;
        static uint8_t *stack;
        if (!stack) stack = malloc(8 << 20);
        uint64_t rsp = ((uint64_t)(uintptr_t)(stack + (8 << 20)) & ~15ull) - 8;
        extern void f_102a670(uint64_t rdi, uint64_t rsp);
        typedef struct { uint64_t rax, rdx; float x0 __attribute__((vector_size(16))), x1 __attribute__((vector_size(16))); } r4_t;
        extern r4_t f_1055840(uint64_t rdi, uint64_t rsi, uint64_t rsp);
        f_102a670((uint64_t)(uintptr_t)&blk, rsp);          /* Statement_block::parse */
        f_1055840((uint64_t)(uintptr_t)&blk, 0, rsp);       /* Statement_block::run */
        if (!quiet) put("ops: %d operations run", nops);
        return 1;
    }
    if (!strcmp(c, "reg")) {      /* reg <n>: a register of the game's scripts, into the result */
        extern int64_t wn_script_reg(int) __attribute__((weak));     /* runtime/wn_native_ops.c */
        int n = atoi(rest);
        put("reg%d = %lld", n, wn_script_reg && n >= 0 && n < 128 ? (long long)wn_script_reg(n) : -1ll);
        return 1;
    }
    if (!strcmp(c, "mem")) {      /* mem <label>: the memory in use (does it grow over a long play?) */
#ifdef __SWITCH__
        extern int64_t wnx_heap_live, wnx_heap_peak;
        put("mem %s: in use %lld MB, peak %lld MB", rest, (long long)(wnx_heap_live >> 20), (long long)(wnx_heap_peak >> 20));
#else
        struct mallinfo2 mi = mallinfo2();
        put("mem %s: in use %zu KB", rest, (mi.uordblks + mi.hblkhd) >> 10);
#endif
        return 1;
    }
    if (!strcmp(c, "end")) { finish(); return 1; }
    put("unknown command: %s", l);
    return 1;
}

/* once per frame; 1 while the tour runs (the benchmark stays off) */
int wnx_tour_frame(void) {
    if (active == -1) {
        active = load_script();
        t_start = wnx_prof_ticks();
        rgl_start = rgl_size();
        last_frame = now_ms();
        if (active) {
            extern int dkgl_pass_timing __attribute__((weak));
            if (&dkgl_pass_timing) dkgl_pass_timing = 1;
            char env[256];
            wnx_console_state(env, sizeof env);
            put("tour: %d commands from %s | %s", nlines, cfg_path, env);
        }
    }
    if (!active) return 0;
    double t = now_ms(), ft = t - last_frame;
    frame_no++;
    { extern uint64_t wn_sample_frame; wn_sample_frame = frame_no; }      /* the samplers tag their samples with it */
    if (seg.on) {
        if (seg.frames < MAXF) seg.ft[seg.frames] = (float)ft;
        seg.frames++;
        if (ft > seg.worst) seg.worst = ft;
        int lo = 0;
        for (int i = 1; i < 6; i++) if (seg.slow[i].ms < seg.slow[lo].ms) lo = i;
        if (ft > seg.slow[lo].ms) { seg.slow[lo].no = frame_no; seg.slow[lo].ms = (float)ft; }
    }
    if ((frame_no & 31) == 0) {
        uint64_t m = mem_used();
        if (m > seg.mem_peak) seg.mem_peak = m;
        if (m > mem_peak_all) mem_peak_all = m;
    }
    place_tick(t);
    while (pc < nlines) {
        if (!strcmp(lines[pc], "live")) {      /* host: commands from the file $WN_LIVE as they are written into it, until "endlive" */
            static FILE *lf; static char ll[4000]; static int have;
            const char *fn = getenv("WN_LIVE");
            if (!have) {
                if (!lf && fn) lf = fopen(fn, "r");
                if (!lf) break;
                clearerr(lf);
                long at = ftell(lf);
                if (!fgets(ll, sizeof ll, lf)) break;
                if (!strchr(ll, '\n')) { fseek(lf, at, SEEK_SET); break; }      /* not written whole yet */
                ll[strcspn(ll, "\r\n")] = 0;
                if (!ll[0] || ll[0] == '#') continue;
                have = 1; t_cmd = 0;
            }
            if (!strcmp(ll, "endlive")) { have = 0; t_cmd = 0; pc++; continue; }
            if (!step(ll, t)) break;
            put("live done: %s", ll);
            have = 0; t_cmd = 0;
            continue;
        }
        if (!step(lines[pc], t)) break;
        pc++;
        t_cmd = 0;
    }
    last_frame = t;
    if (pc >= nlines) finish();
    return 1;
}
