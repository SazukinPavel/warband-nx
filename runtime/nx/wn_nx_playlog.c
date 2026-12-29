/* The journal of a player's session (release builds, only if the folder sdmc:/switch/warband/play is there; host: WN_PLAYLOG=<dir>): where the frames drop while somebody plays for hours.
 * play/play_<date>.txt: a line every second: frames, the worst one, how many took over
 *   50 ms; CPU time per frame by thread; the battle (mission template, men alive, within 30 m of the player, dead, where the
 *   player is); free memory; every minute clocks, temperature, battery.
 * play/play_<date>.bin: the call stacks of the logic and render threads, 100 times a second while slower than 30 fps, else 20 times
 *   (to compare good moments with bad ones; tools/prof/playprof.py). At most 1.5 GB per session, never the card's last 2 GB.
 * The log of the run before is kept as play/log_<date>.txt. Everything is written by a thread of its own and is on the card
 * at the latest 10 s after it happened, so a crash loses little. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <SDL2/SDL.h>
#include "wn_decls.h"
#include "wn_rt.h"

extern double wnx_prof_thread_ms(int);
extern int wnx_prof_nthreads(void), wnx_prof_thread(const char *);
extern const char *wnx_prof_name(int);
static volatile uint32_t p_frames, p_50, p_worst;      /* written by the render thread */
static volatile int32_t b_tmpl = -1, b_alive, b_near, b_dead, b_x, b_y, b_horse, b_hp, b_riders, b_age = 100;      /* by the logic thread; age in seconds */
static volatile int slow;
static FILE *txt, *bin;
static long binsize;
static int started;
static volatile int roomy = 1;      /* the card has more than 2 GB free */
static char dir[300];
#define BINMAX (1500l << 20)

void wnx_playlog_scene(void) {      /* logic thread, every rglScene::tick */
    static uint32_t last;
    if (started != 1) return;
    uint32_t t = SDL_GetTicks();
    if (t - last < 1000) return;
    last = t;
    uint64_t m = LD64(S(0x40f5b40ull));
    int32_t n = m ? (int32_t)LD32(m + 8) : 0;
    if (n < 1 || n > 4000 || n > (int32_t)LD32(m + 0xc)) return;
    uint64_t bl = LD64(m + 0x28);
#define AG(i) (LD64(bl + ((uint32_t)(i) >> 4) * 8) + ((uint32_t)(i) & 15) * 0x94c0ull)
    int32_t p = (int32_t)LD32(m + 0xd0), al = 0, ne = 0, de = 0, ri = 0;
    float x = 0, y = 0;
    int have = p >= 0 && p < n && LD32(AG(p) + 8);
    if (have) { x = LDF(AG(p) + 0x44); y = LDF(AG(p) + 0x48); }
    for (int32_t i = 0; i < n; i++) {
        uint64_t a = AG(i);
        if (!LD32(a + 8) || LD32(a + 0x2c)) continue;      /* gone, a horse */
        if (LD32(a + 0x34) != 1) { de++; continue; }
        al++;
        if ((int32_t)LD32(a + 0x120) >= 0) ri++;
        float dx = LDF(a + 0x44) - x, dy = LDF(a + 0x48) - y;
        if (have && dx * dx + dy * dy < 900.0f) ne++;
    }
    b_tmpl = (int32_t)LD32(m + 0xc858); b_alive = al; b_near = ne; b_dead = de; b_x = (int32_t)x; b_y = (int32_t)y; b_riders = ri;
    if (have) { float h = LDF(AG(p) + 0x92a8) / LDF(AG(p) + 0x92a4); b_hp = h > 0 && h < 100 ? (int32_t)(h * 100) : 0; b_horse = (int32_t)LD32(AG(p) + 0x120) >= 0; }
    b_age = 0;
}

/* for the tour's "place": the player's agent, its horse (-1), and the soldier with the most others of both sides within 10 m
 * (in_it: the player already stands in at least half as thick a crowd). 0: no battle with a living player */
static float side_x, side_y, side_deg;
/* 70 m from the thickest of the fight, inside the field, where the fewest stand; the way to look at the fight */
int wn_battle_side(float *px, float *py, float *deg) { *px = side_x; *py = side_y; *deg = side_deg; return side_x != 0 || side_y != 0; }
int wn_battle_spot(int *player, int *mount, int *who, int *in_it) {
    uint64_t m = LD64(S(0x40f5b40ull));
    int32_t n = m ? (int32_t)LD32(m + 8) : 0;
    if (n < 2 || n > 4000 || n > (int32_t)LD32(m + 0xc)) return 0;
    uint64_t bl = LD64(m + 0x28);
    int32_t p = (int32_t)LD32(m + 0xd0);
    if (p < 0 || p >= n || !LD32(AG(p) + 8) || LD32(AG(p) + 0x34) != 1) return 0;
    static float x[4000], y[4000]; static int id[4000], side[4000]; int k = 0;
    int32_t pt = (int32_t)LD32(AG(p) + 0x980);
    for (int32_t i = 0; i < n; i++) {
        uint64_t a = AG(i);
        if (!LD32(a + 8) || LD32(a + 0x2c) || LD32(a + 0x34) != 1 || i == p) continue;
        x[k] = LDF(a + 0x44); y[k] = LDF(a + 0x48); id[k] = i; side[k] = (int32_t)LD32(a + 0x980) == pt; k++;
    }
    int best = -1, bs = -1, mine = 0;
    float px = LDF(AG(p) + 0x44), py = LDF(AG(p) + 0x48);
    for (int i = 0; i <= k; i++) {
        float cx = i < k ? x[i] : px, cy = i < k ? y[i] : py; int s[2] = {0, 0};
        for (int j = 0; j < k; j++) { float dx = x[j] - cx, dy = y[j] - cy; if (dx * dx + dy * dy < 100.0f) s[side[j]]++; }
        int v = s[0] + s[1] + 3 * (s[0] < s[1] ? s[0] : s[1]);      /* where both sides meet rather than a marching column */
        if (i == k) mine = v; else if (v > bs) { bs = v; best = i; }
    }
    *player = p; *mount = (int32_t)LD32(AG(p) + 0x120);
    *in_it = mine * 2 >= bs && mine > 0;
    *who = best < 0 ? -1 : id[best];
    if (best >= 0) {
        float x0 = LDF(m + 0xd790) + 15, y0 = LDF(m + 0xd794) + 15, x1 = LDF(m + 0xd798) - 15, y1 = LDF(m + 0xd79c) - 15;      /* the field's edges */
        int few = 1 << 30; side_x = side_y = 0;
        for (int d = 0; d < 24; d++) {
            float r = d < 12 ? 70 : 45, a = (float)(d % 12) * 0.5236f, tx = x[best] + r * cosf(a), ty = y[best] + r * sinf(a); int c = d < 12 ? 0 : 1000;
            if (tx < x0 || ty < y0 || tx > x1 || ty > y1) continue;
            for (int j = 0; j < k; j++) { float dx = x[j] - tx, dy = y[j] - ty; if (dx * dx + dy * dy < 900) c++; }
            if (c < few) { few = c; side_x = tx; side_y = ty; side_deg = a * 57.2958f + 90; }      /* forward is +y: turned to look back along the ray */
        }
    }
    return 1;
}

#ifdef __SWITCH__
#include <switch.h>
extern void wnx_sample_begin(int);
extern Handle wnx_prof_handle(int);
static void stack_of(int i, uint32_t ms) {
    Handle h = wnx_prof_handle(i);
    if (!h || R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) return;
    ThreadContext c; uint32_t o[16]; int n = 0; uint64_t base = (uint64_t)(uintptr_t)&wnx_sample_begin, r[13];
    if (R_SUCCEEDED(svcGetThreadContext3(&c, h))) {
        r[n++] = c.pc.x;
        MemoryInfo mi; u32 pi;
        uint64_t fp = c.fp, lo = c.sp, hi = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, c.sp)) && mi.perm & Perm_R) hi = mi.addr + mi.size;
        while (n < 13 && fp >= lo && fp + 16 <= hi && !(fp & 15)) {
            const uint64_t *f = (const uint64_t *)(uintptr_t)fp;
            if (!f[1]) break;
            r[n++] = f[1];
            if (f[0] <= fp) break;
            fp = f[0];
        }
    }
    svcSetThreadActivity(h, ThreadActivity_Runnable);      /* nothing that takes a lock before this */
    if (!n || !bin || binsize > BINMAX) return;
    o[0] = ms; o[1] = (uint32_t)i << 8 | (uint32_t)n;
    for (int k = 0; k < n; k++) o[2 + k] = (uint32_t)(int32_t)((int64_t)(r[k] - base) >> 2);
    fwrite(o, 4, (size_t)(2 + n), bin); binsize += 4 * (2 + n);
}
#endif
static void nap(int ms) { struct timespec t = {ms / 1000, (ms % 1000) * 1000000L}; nanosleep(&t, NULL); }
static void *writer(void *u) {
    (void)u;
    extern void wnx_pin_core(int, const char *) __attribute__((weak));
    if (wnx_pin_core) wnx_pin_core(2, "journal");
    char p[400], stamp[40], old[400];
    time_t now = time(NULL); struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &tm);
    snprintf(p, sizeof p, "%s/play_%s.txt", dir, stamp); txt = fopen(p, "w");
    snprintf(p, sizeof p, "%s/play_%s.bin", dir, stamp); bin = fopen(p, "wb");
    (void)old;
    if (!txt) { fprintf(stderr, "[wn] journal: cannot write %s\n", p); return NULL; }
    extern const char *ctl_module_arg(void) __attribute__((weak));
    const char *mod = ctl_module_arg ? ctl_module_arg() : NULL;
    fprintf(txt, "# %s, module %s\n# time s | fps, worst ms, frames over 50 ms | ms per frame: logic, render, others | battle: template, men alive, within 30 m, dead, player x y, riders alive, player's health %, player on a horse | per frame: draws, KB of vertices, texture levels | GPU ms, worst | MB never used yet\n", stamp, mod ? mod : "Native");
    if (bin) {
        extern void wnx_sample_begin(int);
        uint64_t h[2] = {0x31594c50574e5857ull, (uint64_t)(uintptr_t)&wnx_sample_begin}; fwrite(h, 8, 2, bin); }
    fprintf(stderr, "[wn] journal: %s\n", p);
    double cpu[64] = {0};
    uint32_t t0 = SDL_GetTicks(), sec = t0, line = t0, synced = t0, minute = t0 - 60000, f0 = p_frames, o0 = p_50, lf = f0;
    for (;;) {
        nap(10);
        uint32_t t = SDL_GetTicks();
#ifdef __SWITCH__
        static unsigned turn;
        if (roomy && (slow || ++turn % 5 == 0)) for (int i = 0; i < wnx_prof_nthreads(); i++) { const char *n = wnx_prof_name(i); if (!strcmp(n, "logic") || !strcmp(n, "render")) stack_of(i, t - t0); }
#endif
        if (t - sec < 1000) continue;
        uint32_t f = p_frames;
        double fps = (f - f0) * 1000.0 / (t - sec);
        b_age++;
        slow = fps < 30.0 && f - f0 >= 4 && p_worst < 1500000;      /* not a loading */
        sec = t; f0 = f;
        uint32_t nf = f - lf;
        double lo = 0, re = 0, ot = 0;
        for (int i = 0; i < wnx_prof_nthreads() && i < 64; i++) {
            double c = wnx_prof_thread_ms(i), d = c - cpu[i]; const char *n = wnx_prof_name(i);
            cpu[i] = c;
            if (!strcmp(n, "logic")) lo = d; else if (!strcmp(n, "render")) re = d; else ot += d;
        }
        extern size_t wnx_mem_free(void) __attribute__((weak));
        double k = nf ? nf : 1;
        fprintf(txt, "%.1f | %.1f fps, %.0f, %u | %.1f %.1f %.1f", (t - t0) / 1000.0, nf * 1000.0 / (t - line), p_worst / 1000.0, p_50 - o0, lo / k, re / k, ot / k);
        if (b_age < 3) fprintf(txt, " | %d, %d, %d, %d, %d %d, %d, %d, %d", b_tmpl, b_alive, b_near, b_dead, b_x, b_y, b_riders, b_hp, b_horse); else fprintf(txt, " | -");
        {
            extern void dkgl_counters(uint64_t o[4]) __attribute__((weak)); extern void dkgl_gpu_stats(double *, double *, unsigned *) __attribute__((weak));
            static uint64_t c0[4]; uint64_t c1[4] = {0}; double ga = 0, gm = 0; unsigned gn;
            if (dkgl_counters) dkgl_counters(c1);
            if (dkgl_gpu_stats) dkgl_gpu_stats(&ga, &gm, &gn);
            fprintf(txt, " | %.0f, %.0f, %.1f | %.1f, %.1f", (double)(c1[0] - c0[0]) / k, (double)(c1[2] - c0[2]) / k / 1024, (double)(c1[3] - c0[3]) / k, ga, gm);
            memcpy(c0, c1, sizeof c0);
        }
        fprintf(txt, " | %u%s\n", wnx_mem_free ? (unsigned)(wnx_mem_free() >> 20) : 0, slow ? " SLOW" : "");
        if (t - minute >= 60000) {
            extern void wnx_console_state(char *, size_t) __attribute__((weak));
            char s[200] = "";
            if (wnx_console_state) wnx_console_state(s, sizeof s);
            fprintf(txt, "# %s\n", s); minute = t;
#ifdef __SWITCH__
            s64 left = 0; FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
            if (fs && R_SUCCEEDED(fsFsGetFreeSpace(fs, "/", &left)) && left < (2ll << 30)) roomy = 0;
#endif
        }
        lf = f; o0 = p_50; p_worst = 0; line = t;
        extern int wnx_log_commit __attribute__((weak));
        if (t - synced >= (&wnx_log_commit && wnx_log_commit ? 1000 : 10000)) {
            fflush(txt); fsync(fileno(txt));
            if (bin) { fflush(bin); fsync(fileno(bin)); }
            synced = t;
        }
    }
    return NULL;
}
void wnx_playlog_frame(double ms) {      /* render thread, every presented frame */
    if (!started) {
        started = -1;
#if defined(__SWITCH__) && defined(WN_FINAL)
        snprintf(dir, sizeof dir, "sdmc:/switch/warband/play");
        struct stat st_;
        if (stat(dir, &st_)) return;      /* only for those who made the folder */
#else
        const char *e = getenv("WN_PLAYLOG");
        if (!e) return;
        snprintf(dir, sizeof dir, "%s", e);
#endif
        mkdir(dir, 0777);
        pthread_attr_t a; pthread_t t;
        pthread_attr_init(&a); pthread_attr_setstacksize(&a, 256 << 10);
        if (!pthread_create(&t, &a, writer, NULL)) started = 1;
    }
    if (started != 1) return;
    uint32_t us = ms < 4e6 ? (uint32_t)(ms * 1000) : 4000000000u;
    if (us > p_worst) p_worst = us;
    if (ms > 50) p_50++;
    p_frames++;
}
