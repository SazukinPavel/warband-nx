/* Diagnostic mode of the benchmark (wn_nx_bench.c, bench_dk.cfg diag=on|both): what a battle costs besides its
 * frame rate. The benchmark's clean battles run without any of it (the frame rate it reports for them is the honest
 * one); in a diagnostic battle wnx_diag is 1 and these count:
 *   - allocations: newlib's _malloc_r / _calloc_r / _realloc_r / _memalign_r / _free_r (-Wl,--wrap), calls and bytes;
 *   - locks: SDL_LockMutex and pthread_mutex_lock (-Wl,--wrap): calls, the ones that waited (longer than 20 us) and
 *     the time waited, per registered thread (wn_nx_prof.c);
 *   - from the deko3d layer: draws, texture levels uploaded, buffer uploads and their bytes (dkgl_counters);
 *   - the console: SoC and board temperature (ts), CPU / GPU / memory clocks (clkrst, read only), docked or
 *     handheld, battery.
 * The sampling profiler (wn_nx_prof.c) and the frame timeline (wn_nx_frametl.c) run in the same battles. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include <SDL2/SDL.h>
#include "wn_nx_prof.h"

volatile int wnx_diag;

#define DT 48      /* as MAXT in wn_nx_prof.c */
typedef struct {
    uint64_t mallocs, malloc_bytes, frees;
    uint64_t locks, lock_waits, lock_wait_ticks;
    uint64_t th_waits[DT], th_wait_ticks[DT];
} diag_ctr;
static diag_ctr ctr;
extern int wnx_prof_my_index(void);
extern const char *wnx_prof_name(int i);
extern int wnx_prof_nthreads(void);

static inline uint64_t ticks(void) {
#ifdef __SWITCH__
    uint64_t v; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v)); return v;
#else
    return SDL_GetPerformanceCounter();
#endif
}
static double tick_ms(uint64_t t) {
#ifdef __SWITCH__
    return t / 19200.0;
#else
    return t * 1000.0 / (double)SDL_GetPerformanceFrequency();
#endif
}
#define ADD(f, v) __atomic_fetch_add(&ctr.f, (uint64_t)(v), __ATOMIC_RELAXED)

#ifdef __SWITCH__
/* ---------------------------------------------------------------- allocations */
struct _reent;
void *__real__malloc_r(struct _reent *r, size_t n);
void *__real__calloc_r(struct _reent *r, size_t a, size_t b);
void *__real__realloc_r(struct _reent *r, void *p, size_t n);
void *__real__memalign_r(struct _reent *r, size_t al, size_t n);
void __real__free_r(struct _reent *r, void *p);
/* the heap in use and its peak (the tour: wnx_heap_count from the start; mallinfo walks the whole heap, ~100 ms) */
size_t _malloc_usable_size_r(struct _reent *r, void *p);
int wnx_heap_count;
int64_t wnx_heap_live, wnx_heap_peak;
static __thread int heap_depth;     /* newlib's realloc/memalign call its own malloc/free: count only the outer call */
#ifdef WN_FASTALLOC
/* small blocks from size classes (wn_nx_alloc.c): NULL / 0 = newlib's */
void *wnx_alloc_small(struct _reent *r, size_t n);
int wnx_alloc_free(void *p);
size_t wnx_alloc_size(const void *p);
#else
static inline void *wnx_alloc_small(struct _reent *r, size_t n) { (void)r; (void)n; return NULL; }
static inline int wnx_alloc_free(void *p) { (void)p; return 0; }
static inline size_t wnx_alloc_size(const void *p) { (void)p; return 0; }
#endif
#ifdef WN_FASTALLOC
/* the requests that still go to newlib (the tour prints them): by size (bucket k: up to 16 << k) and alignment */
uint64_t wnx_alloc_newlib_n[16], wnx_alloc_newlib_aligned;
static inline void newlib_note(size_t n, size_t al) {
    int k = 0; while (k < 15 && n > ((size_t)16 << k)) k++;
    __atomic_fetch_add(&wnx_alloc_newlib_n[k], 1, __ATOMIC_RELAXED);
    if (al > 16) __atomic_fetch_add(&wnx_alloc_newlib_aligned, 1, __ATOMIC_RELAXED);
}
#else
static inline void newlib_note(size_t n, size_t al) { (void)n; (void)al; }
#endif
static inline size_t usable(struct _reent *r, void *p) { size_t k = wnx_alloc_size(p); return k ? k : _malloc_usable_size_r(r, p); }
static inline void heap_add(struct _reent *r, void *p, int sign) {
    if (!p || heap_depth) return;
    int64_t v = __atomic_add_fetch(&wnx_heap_live, sign * (int64_t)usable(r, p), __ATOMIC_RELAXED);
    if (sign > 0 && v > wnx_heap_peak) wnx_heap_peak = v;
}
/* An allocation failed: the file cache (up to 384 MB) gives its memory back and the allocation is tried again, instead of
 * the game going on with NULL (big mods in big battles come within ~250 MB of the console's 3.2 GB, 12-23). */
size_t fc_drop(void) __attribute__((weak));
static int out_of_memory(size_t n) {
    static __thread int in;
    if (in || !fc_drop) return 0;
    in = 1;
    size_t gave = fc_drop();
    static int said;
    if (said++ < 20) fprintf(stderr, "[wn] out of memory for %zu KB: the file cache gave back %zu MB\n", n >> 10, gave >> 20);
    in = 0;
    return gave > 0;
}
void *__wrap__malloc_r(struct _reent *r, size_t n) {
    if (wnx_diag) { ADD(mallocs, 1); ADD(malloc_bytes, n); }
    if (!heap_depth) {
        void *q = wnx_alloc_small(r, n);
        if (q) { if (wnx_heap_count) heap_add(r, q, 1); return q; }
        newlib_note(n, 0);
    }
    heap_depth++;
    void *p = __real__malloc_r(r, n);
    if (!p && n && out_of_memory(n)) p = __real__malloc_r(r, n);
    heap_depth--;
    if (wnx_heap_count) heap_add(r, p, 1);
    return p;
}
void *__wrap__calloc_r(struct _reent *r, size_t a, size_t b) {
    if (wnx_diag) { ADD(mallocs, 1); ADD(malloc_bytes, a * b); }
    if (!heap_depth && (!b || a <= 512 / b)) {
        void *q = wnx_alloc_small(r, a * b);
        if (q) { memset(q, 0, a * b); if (wnx_heap_count) heap_add(r, q, 1); return q; }
    }
    heap_depth++;
    void *p = __real__calloc_r(r, a, b);
    if (!p && a && b && out_of_memory(a * b)) p = __real__calloc_r(r, a, b);
    heap_depth--;
    if (wnx_heap_count) heap_add(r, p, 1);
    return p;
}
void __wrap__free_r(struct _reent *r, void *p);
void *__wrap__realloc_r(struct _reent *r, void *p, size_t n) {
    if (wnx_diag) { ADD(mallocs, 1); ADD(malloc_bytes, n); }
    size_t have = p ? wnx_alloc_size(p) : 0;
    if (have) {        /* a small block of ours: keep it when it fits, else move it */
        if (n && n <= have) return p;
        void *q = __wrap__malloc_r(r, n ? n : 1);
        if (!q) return NULL;
        memcpy(q, p, have < n ? have : n);
        __wrap__free_r(r, p);
        return q;
    }
    if (wnx_heap_count) heap_add(r, p, -1);
    heap_depth++;
    void *q = __real__realloc_r(r, p, n);
    if (!q && n && out_of_memory(n)) q = __real__realloc_r(r, p, n);
    heap_depth--;
    if (wnx_heap_count) heap_add(r, q ? q : p, 1);
    return q;
}
void *__wrap__memalign_r(struct _reent *r, size_t al, size_t n) {
    if (wnx_diag) { ADD(mallocs, 1); ADD(malloc_bytes, n); }
    /* operator new asks for 32/64-byte alignment (rc21 tour: 4.4 million such requests in a run, all went to newlib):
     * a size class whose size is a multiple of the alignment gives it (1 MB-aligned chunks, blocks at multiples of
     * the size), so round the size up to the alignment */
    if (al <= 64 && (al & (al - 1)) == 0 && !heap_depth) {
        size_t m = al > 16 ? (n ? (n + al - 1) & ~(size_t)(al - 1) : al) : n;
        void *q = wnx_alloc_small(r, m);
        if (q) { if (wnx_heap_count) heap_add(r, q, 1); return q; }
    }
    if (!heap_depth) newlib_note(n, al);
    heap_depth++;
    void *p = __real__memalign_r(r, al, n);
    if (!p && n && out_of_memory(n)) p = __real__memalign_r(r, al, n);
    heap_depth--;
    if (wnx_heap_count) heap_add(r, p, 1);
    return p;
}
void __wrap__free_r(struct _reent *r, void *p) {
    if (wnx_diag && p) ADD(frees, 1);
    if (wnx_heap_count) heap_add(r, p, -1);
    if (p && wnx_alloc_free(p)) return;
    heap_depth++;
    __real__free_r(r, p);
    heap_depth--;
}
#endif

/* ---------------------------------------------------------------- locks */
static void lock_done(uint64_t t0) {
    uint64_t dt = ticks() - t0;
    ADD(locks, 1);
    if (tick_ms(dt) > 0.02) {
        ADD(lock_waits, 1); ADD(lock_wait_ticks, dt);
        int i = wnx_prof_my_index();
        if (i >= 0 && i < DT) { ADD(th_waits[i], 1); ADD(th_wait_ticks[i], dt); }
    }
}
#ifdef __SWITCH__
int __real_SDL_LockMutex(SDL_mutex *m);
int __wrap_SDL_LockMutex(SDL_mutex *m) {
    if (!wnx_diag) return __real_SDL_LockMutex(m);
    uint64_t t0 = ticks();
    int r = __real_SDL_LockMutex(m);
    lock_done(t0);
    return r;
}
#include <pthread.h>
int __real_pthread_mutex_lock(pthread_mutex_t *m);
int __wrap_pthread_mutex_lock(pthread_mutex_t *m) {
    if (!wnx_diag) return __real_pthread_mutex_lock(m);
    uint64_t t0 = ticks();
    int r = __real_pthread_mutex_lock(m);
    lock_done(t0);
    return r;
}
#endif

/* ---------------------------------------------------------------- the console */
static void console_state(char *out, size_t n) {
#ifdef __SWITCH__
    static int init = -1;
    static ClkrstSession cpu, gpu, emc;
    static TsSession soc, pcb;
    static int have_ts, have_clk;
    if (init < 0) {
        init = 1;
        have_clk = R_SUCCEEDED(clkrstInitialize()) && R_SUCCEEDED(clkrstOpenSession(&cpu, PcvModuleId_CpuBus, 3)) &&
                   R_SUCCEEDED(clkrstOpenSession(&gpu, PcvModuleId_GPU, 3)) && R_SUCCEEDED(clkrstOpenSession(&emc, PcvModuleId_EMC, 3));
        have_ts = R_SUCCEEDED(tsInitialize()) && R_SUCCEEDED(tsOpenSession(&soc, TsDeviceCode_LocationExternal)) &&
                  R_SUCCEEDED(tsOpenSession(&pcb, TsDeviceCode_LocationInternal));
        psmInitialize();
    }
    int k = 0;
    if (have_clk) {
        u32 c = 0, g = 0, e = 0;
        clkrstGetClockRate(&cpu, &c); clkrstGetClockRate(&gpu, &g); clkrstGetClockRate(&emc, &e);
        k += snprintf(out + k, n - (size_t)k, "CPU %u MHz, GPU %u MHz, memory %u MHz; ", c / 1000000, g / 1000000, e / 1000000);
    }
    if (have_ts) {
        float a = 0, b = 0;
        tsSessionGetTemperature(&soc, &a); tsSessionGetTemperature(&pcb, &b);
        k += snprintf(out + k, n - (size_t)k, "SoC %.1f C, board %.1f C; ", a, b);
    }
    u32 bat = 0;
    if (R_SUCCEEDED(psmGetBatteryChargePercentage(&bat))) k += snprintf(out + k, n - (size_t)k, "battery %u%%; ", bat);
    snprintf(out + k, n - (size_t)k, "%s", appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld");
#else
    snprintf(out, n, "host");
#endif
}

void wnx_console_state(char *out, size_t n) { console_state(out, n); }     /* wn_nx_tour.c */

/* ---------------------------------------------------------------- the benchmark's view */
static diag_ctr snap;
static uint64_t dk0[4];
static char env0[200];
void dkgl_counters(uint64_t out[4]) __attribute__((weak));
void wnx_tl_reset(void) __attribute__((weak));     /* wn_nx_frametl.c (Switch) */
void wnx_tl_report(char *out, size_t n) __attribute__((weak));
void wnx_diag_begin(void) {
    if (wnx_tl_reset) wnx_tl_reset();
    snap = ctr;
    if (dkgl_counters) dkgl_counters(dk0);
    console_state(env0, sizeof env0);
}
/* lines for the benchmark's result (and the log): counts per frame over the battle */
void wnx_diag_report(FILE *o, double frames) {
    if (frames < 1) frames = 1;
    uint64_t dk[4] = {0, 0, 0, 0};
    if (dkgl_counters) dkgl_counters(dk);
    char env1[200];
    console_state(env1, sizeof env1);
    char l[1200];
    int k = snprintf(l, sizeof l, "  diag, per frame: draws %.0f, texture levels uploaded %.2f, buffer uploads %.0f (%.0f KB); "
                     "allocations %.0f (%.0f KB), frees %.0f; locks %.0f, of them waited %.1f (%.3f ms)",
                     (dk[0] - dk0[0]) / frames, (dk[1] - dk0[1]) / frames, (dk[2] - dk0[2]) / frames, (dk[3] - dk0[3]) / 1024.0 / frames,
                     (ctr.mallocs - snap.mallocs) / frames, (ctr.malloc_bytes - snap.malloc_bytes) / 1024.0 / frames,
                     (ctr.frees - snap.frees) / frames, (ctr.locks - snap.locks) / frames, (ctr.lock_waits - snap.lock_waits) / frames,
                     tick_ms(ctr.lock_wait_ticks - snap.lock_wait_ticks) / frames);
    int nt = wnx_prof_nthreads();
    for (int i = 0; i < nt && i < DT; i++) {
        uint64_t w = ctr.th_waits[i] - snap.th_waits[i];
        if (w) k += snprintf(l + k, sizeof l - (size_t)k, "; %s waited %.1f x (%.3f ms)", wnx_prof_name(i), w / frames,
                             tick_ms(ctr.th_wait_ticks[i] - snap.th_wait_ticks[i]) / frames);
    }
    fprintf(stderr, "[wn] bench%s\n", l);
    if (o) fprintf(o, "%s\n", l);
    if (wnx_tl_report) { wnx_tl_report(l, sizeof l); fprintf(stderr, "[wn] bench%s\n", l); if (o) fprintf(o, "%s\n", l); }
    snprintf(l, sizeof l, "  console: at the start %s | at the end %s", env0, env1);
    fprintf(stderr, "[wn] bench%s\n", l);
    if (o) fprintf(o, "%s\n", l);
}
