/* Frame statistics for the ports (Switch, and the Linux nxabi/a64 test builds): every 5 s one log line with
 * FPS, frame times and CPU time per frame of the logic thread, the render thread (the one that swaps) and
 * the share of it spent in GL (direct GL wrappers + native-thunk calls, i.e. GLEW pointers: the driver), the
 * time blocked in the swap, and all other registered threads. The benchmark mode (wn_nx_bench.c) also gets
 * whole-run totals from here. */
#include <SDL2/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <pthread.h>
#include <time.h>
#endif
#include "wn_nx_prof.h"

extern __thread uint64_t wn_native_ticks;   /* wn_main.c: GL / native calls on this thread, counter ticks */

static uint64_t now_ticks(void) {
    uint64_t v;
#ifdef __SWITCH__
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
#elif defined(__aarch64__)
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    v = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
    return v;
}
static double tick_ms(uint64_t t) {
#if defined(__aarch64__)
    static uint64_t f;
    if (!f) __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return t * 1000.0 / (double)f;
#else
    return t / 1e6;
#endif
}

uint64_t wnx_prof_ticks(void) { return now_ticks(); }
double wnx_prof_ms(uint64_t t) { return tick_ms(t); }

/* ---------------------------------------------------------------- threads */
#define MAXT 48
static struct {
    char name[16];
#ifdef __SWITCH__
    Handle h;
#else
    clockid_t cid;
#endif
    double last_ms;
} th[MAXT];
static int nth;
static SDL_SpinLock lock;
static __thread int my_index = -1;

static double thread_ms(int i) {
#ifdef __SWITCH__
    u64 v = 0;
    if (R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCount, th[i].h, UINT64_MAX)) &&
        R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCountDeprecated, th[i].h, UINT64_MAX)))
        return 0;
    return tick_ms(v);
#else
    struct timespec ts;
    if (clock_gettime(th[i].cid, &ts)) return 0;
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#endif
}

/* Cores. libnx creates every pthread on the process's default core (newlib.c: threadCreate(..., -2)), and
 * Horizon does not move a thread off a one-core affinity mask: without this, logic, rendering and every other
 * thread of the game share one core. Logic thread -> core 0, render thread -> core 1, the other threads of the
 * game -> core 2, parallel-logic workers as their code asks. */
void wnx_pin_core(int core, const char *who) {
#ifdef __SWITCH__
    Result rc = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core);
    fprintf(stderr, "[wn] %s thread on core %d%s\n", who, core, R_FAILED(rc) ? " FAILED" : "");
#else
    (void)core; (void)who;
#endif
}

int wnx_prof_thread(const char *name) {
    SDL_AtomicLock(&lock);
    int i = nth < MAXT ? nth++ : -1;
    if (i >= 0) {
        snprintf(th[i].name, sizeof th[i].name, "%s", name);
#ifdef __SWITCH__
        th[i].h = threadGetCurHandle();
#else
        pthread_getcpuclockid(pthread_self(), &th[i].cid);
#endif
        th[i].last_ms = thread_ms(i);
    }
    SDL_AtomicUnlock(&lock);
    my_index = i;
    return i;
}

/* ---------------------------------------------------------------- frames */
static int render_i = -1, logic_i = -1;
static uint64_t win_t0, last_swap, win_frames;
static double win_worst, win_swap, win_gl;
static uint64_t gl_last;
wnx_prof_totals wnx_prof_run;     /* the benchmark resets and reads this */

void wnx_prof_set_logic(int i) { logic_i = i; }
int wnx_prof_is_logic(void) { return my_index >= 0 && my_index == logic_i; }
int wnx_prof_my_index(void) { return my_index; }
int wnx_prof_nthreads(void) { return nth; }
const char *wnx_prof_name(int i) { return i >= 0 && i < nth ? th[i].name : "?"; }
double wnx_prof_thread_ms(int i) { return i >= 0 && i < nth ? thread_ms(i) : 0; }      /* CPU time of a registered thread so far */

static void window_line(uint64_t now) {
    double wall = tick_ms(now - win_t0), f = (double)win_frames;
    double cpu[MAXT], logic = 0, render = 0, other = 0;
    SDL_AtomicLock(&lock);
    for (int i = 0; i < nth; i++) {
        double m = thread_ms(i);
        cpu[i] = m - th[i].last_ms;
        th[i].last_ms = m;
        if (i == logic_i) logic = cpu[i];
        else if (i == render_i) render = cpu[i];
        else other += cpu[i];
    }
    SDL_AtomicUnlock(&lock);
    fprintf(stderr, "[wn] %.1f fps (avg %.1f ms, worst %.1f ms) | per frame: logic %.2f, render %.2f (gl %.2f), "
            "swap wait %.2f, other threads %.2f ms\n", f * 1000.0 / wall, wall / f, win_worst, logic / f, render / f,
            win_gl / f, win_swap / f, other / f);
    extern void dkgl_gpu_stats(double *, double *, unsigned *) __attribute__((weak));     /* deko3d build */
    if (dkgl_gpu_stats) {
        double ga, gm; unsigned gn;
        dkgl_gpu_stats(&ga, &gm, &gn);
        fprintf(stderr, "[wn]     GPU %.2f ms per frame (worst %.2f, %u frames timed)\n", ga, gm, gn);
    }
    extern void wnx_shcache_report(void) __attribute__((weak));
    if (wnx_shcache_report) wnx_shcache_report();
    extern void wnx_glfilter_stats(unsigned long *, unsigned long *) __attribute__((weak));
    if (wnx_glfilter_stats) {
        static unsigned long lp, ld;
        unsigned long p, d;
        wnx_glfilter_stats(&p, &d);
        if (p + d > lp + ld) fprintf(stderr, "[wn]     GL filter: %.0f%% of the filtered calls dropped (%.0f per frame)\n", 100.0 * (d - ld) / (double)(p + d - lp - ld), (d - ld) / f);
        lp = p; ld = d;
    }
    extern void wnx_io_report(void) __attribute__((weak));       /* wn_nx_iotime.c */
    if (wnx_io_report) wnx_io_report();
}

/* cumulative CPU time of the logic, render and all other registered threads (benchmark snapshots) */
void wnx_prof_cpu(double *logic, double *render, double *other) {
    *logic = *render = *other = 0;
    SDL_AtomicLock(&lock);
    for (int i = 0; i < nth; i++) {
        double m = thread_ms(i);
        if (i == logic_i) *logic += m;
        else if (i == render_i) *render += m;
        else *other += m;
    }
    SDL_AtomicUnlock(&lock);
}

/* the game's swap: cursor, statistics */
void wnx_input_draw_cursor(void);
void wnx_prof_swap(SDL_Window *w) {
    if (render_i < 0) {     /* the swapping thread is the render thread */
        wnx_pin_core(1, "render");
        render_i = my_index >= 0 ? my_index : wnx_prof_thread("render");
        snprintf(th[render_i].name, sizeof th[render_i].name, "render");
    }
    extern void wnx_glfilter_install(void) __attribute__((weak));     /* GL calls that change nothing (wn_nx_glfilter.c) */
    if (wnx_glfilter_install) wnx_glfilter_install();
    extern void wnx_post_frame(int, int) __attribute__((weak));      /* FXAA (wn_nx_post.c) */
    extern void wnx_win_size(int *, int *);
    if (wnx_post_frame) { int ww, wh; wnx_win_size(&ww, &wh); wnx_post_frame(ww, wh); }
    wnx_input_draw_cursor();
    uint64_t gl = wn_native_ticks;
    double gl_ms = tick_ms(gl - gl_last);
    gl_last = gl;
    uint64_t t0 = now_ticks();
    extern void wnx_present(SDL_Window *) __attribute__((weak));     /* Switch: Mesa or deko3d (wn_nx_main.c) */
    if (wnx_present) wnx_present(w); else SDL_GL_SwapWindow(w);
    extern void wnx_post_swapped(void) __attribute__((weak));
    if (wnx_post_swapped) wnx_post_swapped();
    uint64_t now = now_ticks();
    double swap_ms = tick_ms(now - t0);
    if (!win_t0) { win_t0 = last_swap = now; return; }
    double ft = tick_ms(now - last_swap);
    last_swap = now;
    if (ft > win_worst) win_worst = ft;
    win_frames++;
    { extern void wnx_playlog_frame(double) __attribute__((weak)); if (wnx_playlog_frame) wnx_playlog_frame(ft); }      /* wn_nx_playlog.c */
    win_swap += swap_ms;
    win_gl += gl_ms;
    wnx_prof_run.frames++;
    wnx_prof_run.frame_ms += ft;
    wnx_prof_run.gl_ms += gl_ms;
    wnx_prof_run.swap_ms += swap_ms;
    if (ft > wnx_prof_run.worst_ms) wnx_prof_run.worst_ms = ft;
    int b = (int)(ft * 2);      /* 0.5 ms buckets */
    wnx_prof_run.hist[b < WNX_HIST ? b : WNX_HIST - 1]++;
    if (tick_ms(now - win_t0) >= 5000) {
#ifndef WN_FINAL        /* the final build (FINAL=1): no statistics in the log every 5 s */
        window_line(now);
#endif
        win_t0 = now; win_frames = 0; win_worst = 0; win_swap = 0; win_gl = 0;
    }
}

/* ---------------------------------------------------------------- sampling profiler (Switch)
 * The benchmark (wn_nx_bench.c) runs it in its diagnostic battles (bench_dk.cfg diag=on|both): a thread on core 2 pauses each registered thread of the game (logic, render, the parallel-render
 * and skeleton workers, audio, ...) every ~1 ms in turn (svcSetThreadActivity), reads pc, lr and the frame-record
 * chain (svcGetThreadContext3; the records only inside the memory block of the stack, svcQueryMemory) and lets it
 * run again. At the end of the battle the samples go to sdmc:/switch/warband/samples_<n>.bin: a header (magic v3,
 * the address of wnx_sample_begin as the module's anchor, count, number of threads), the thread names (16 bytes
 * each), then records {pc, lr, thread index | 0x100 in the render frame's first phase | the tour's frame << 16, depth, 12 return
 * addresses}; tools/prof/nxsamples.py names them with warband.elf (kept per push in the batch directory). */
#ifdef __SWITCH__
Handle wnx_prof_handle(int i) { return i >= 0 && i < nth ? th[i].h : 0; }      /* wn_nx_playlog.c */
#define SMAX 400000
#define SDEPTH 12
typedef struct { uint64_t pc, lr; uint32_t th, n; uint64_t ret[SDEPTH]; } wnx_sample;
static wnx_sample *sbuf;
static volatile int s_on, s_run;
static volatile uint32_t s_n;
static Thread s_thread;
extern volatile int wnx_render_phase __attribute__((weak));     /* wn_nx_frametl.c */
extern uint64_t wn_sample_frame __attribute__((weak));      /* wn_nx_tour.c */
static void sample_thread(int i) {
    Handle h = th[i].h;
    if (!h || s_n >= SMAX) return;
    if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) return;
    ThreadContext c;
    if (R_FAILED(svcGetThreadContext3(&c, h))) { svcSetThreadActivity(h, ThreadActivity_Runnable); return; }
    wnx_sample *o = &sbuf[s_n];
    o->pc = c.pc.x; o->lr = c.lr; o->n = 0;
    o->th = (uint32_t)i | (i == render_i && &wnx_render_phase && wnx_render_phase ? 0x100u : 0u)
          | (&wn_sample_frame ? (uint32_t)(wn_sample_frame & 0xffff) << 16 : 0u);     /* the tour's frame number (low 16 bits), 0 outside it */
    MemoryInfo mi; u32 pi;
    uint64_t fp = c.fp, lo = c.sp, hi = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, c.sp)) && mi.perm & Perm_R) hi = mi.addr + mi.size;
    while (o->n < SDEPTH && fp >= lo && fp + 16 <= hi && !(fp & 15)) {
        const uint64_t *r = (const uint64_t *)(uintptr_t)fp;
        uint64_t next = r[0], ret = r[1];
        if (!ret) break;
        o->ret[o->n++] = ret;
        if (next <= fp) break;
        fp = next;
    }
    svcSetThreadActivity(h, ThreadActivity_Runnable);
    s_n++;
}
static void sampler(void *arg) {
    (void)arg;
    while (s_run) {
        if (!s_on) { svcSleepThread(5000000); continue; }
        int n = nth;
        for (int i = 0; i < n; i++) if (th[i].h != s_thread.handle) sample_thread(i);
        svcSleepThread(1000000);
    }
}
void wnx_sample_begin(int diag) {
    if (!diag) return;      /* only in the benchmark's diagnostic battles: the clean ones stay undisturbed */
    if (!sbuf) {
        sbuf = malloc(SMAX * sizeof *sbuf);
        s_run = 1;
        if (!sbuf || R_FAILED(threadCreate(&s_thread, sampler, NULL, NULL, 0x4000, 0x20, 2)) || R_FAILED(threadStart(&s_thread))) {
            fprintf(stderr, "[wn] sampler: cannot start\n");
            free(sbuf); sbuf = NULL;
            return;
        }
        fprintf(stderr, "[wn] sampler: on (every registered thread, ~1 ms)\n");
    }
    s_n = 0;
    s_on = 1;
}
void wnx_sample_end(int n) {
    if (!s_on) return;
    s_on = 0;
    svcSleepThread(3000000);
    char p[96];
    snprintf(p, sizeof p, "sdmc:/switch/warband/samples_%d.bin", n);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    uint64_t hdr[4] = {0x33504d41534e5857ull, (uint64_t)(uintptr_t)&wnx_sample_begin, s_n, (uint64_t)nth};
    fwrite(hdr, sizeof hdr, 1, f);
    for (int i = 0; i < nth; i++) fwrite(th[i].name, 16, 1, f);
    fwrite(sbuf, sizeof *sbuf, s_n, f);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    fprintf(stderr, "[wn] sampler: %u samples of %d threads to %s\n", (unsigned)s_n, nth, p);
}
#else
void wnx_sample_begin(int diag) { (void)diag; }
void wnx_sample_end(int n) { (void)n; }
#endif
