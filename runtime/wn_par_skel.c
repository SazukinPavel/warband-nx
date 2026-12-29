/* Stage C: the skeleton ticks of rglScene::tick (0xe02f40) on several threads (build/Makefile PAR_SKEL=1).
 * Probe 6 showed that rglSkeleton::tick (0xe1e420) can run after the rest of rglScene::tick and in any order.
 * While rglScene::tick runs on the logic thread, every rglSkeleton::tick it makes is recorded (arguments and a
 * copy of the frame) instead of run; when rglScene::tick returns, the logic thread and WN_PAR_THREADS-1 workers
 * (default 3 in all) take the recorded ticks in turn, and rglScene::tick's wrapper returns when all are done.
 * setup_frames_dynamic, the bulk of a skeleton tick, only reads animation data and writes its own skeleton; the
 * particle systems of bone-attached meshes (rglParticle_system::tick, 0xe631d0) run one at a time under a lock.
 * Streamed (wn_par_stream, 12-29): the workers take ticks while rglScene::tick still records them. A recorded tick
 * already ran after everything rglScene::tick does later, so nothing it reads changes after its call and nothing it
 * writes is read there; the particle systems, which both sides tick, take turns under the lock. On the console the
 * recording is as long as the ticks on three threads, with the other two cores idle meanwhile.
 * (Agent::tick2 on the workers was tried too, 12-29: it changes collision filters in Havok's world, which crashed.)
 * Each recorded tick gets the game random seed it would have had in a fixed order (thread-local wn_rand_seed). */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "wn_decls.h"
#include "wn_host.h"

wn_ret_rax_xmm0_xmm1 __real_f_e02f40(uint64_t rdi, uint64_t rsi, uint64_t rsp, v4f xmm0);
wn_ret_rax_xmm0_xmm1 __real_f_e1e420(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp, v4f xmm0);
wn_ret_xmm0_xmm1 __real_f_e631d0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
uint64_t wn_new_stack(size_t size);
void wn_tls_init_thread(void);

#define MAXJ 8192
#define MAXT 8
typedef struct { uint64_t skel, ent; v4f dt; uint8_t frame[64]; } job;
static job jobs[MAXJ];
static int njobs, nthreads, collecting;
int wn_par_stream = 1;
static int streaming;                 /* the workers run while the logic thread records */
static volatile int published, closed;     /* jobs[0 .. published) may be taken; closed: no more will come */
static volatile int next_job;
static int finished;     /* workers done with this generation (under mu) */
static unsigned generation;
static uint32_t base_seed;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t go = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
static __thread int in_parallel, on_logic;
static unsigned long particle_calls, frames;

/* WN_PAR_SKEL_GLOBALS=1: the ticks run one by one on the logic thread, and the pages of the game's static data
 * image each of them writes are counted (soft-dirty bits): a page written by many is shared state (a race) */
static int globals = -1;
static unsigned *page_hits;
static unsigned long g_ticks;
#ifndef __SWITCH__
#include <fcntl.h>
#include <unistd.h>
static void clear_sd(void) { int fd = open("/proc/self/clear_refs", O_WRONLY); if (fd >= 0) { if (write(fd, "4", 1) < 0) {} close(fd); } }
static void scan_sd(void) {
    uint64_t lo = (uint64_t)(uintptr_t)S(WN_IMG_LO) >> 12, hi = ((uint64_t)(uintptr_t)S(WN_IMG_HI) + 4095) >> 12;
    int fd = open("/proc/self/pagemap", O_RDONLY);
    static uint64_t buf[4096];
    for (uint64_t p = lo; p < hi && fd >= 0; p += 4096) {
        uint64_t n = hi - p < 4096 ? hi - p : 4096;
        if (pread(fd, buf, n * 8, (off_t)(p * 8)) != (ssize_t)(n * 8)) break;
        for (uint64_t i = 0; i < n; i++) if (buf[i] >> 55 & 1) page_hits[p + i - lo]++;
    }
    if (fd >= 0) close(fd);
    if (++g_ticks % 1000) return;
    fprintf(stderr, "[par] globals: %lu skeleton ticks; image pages written by more than 1%% of them:\n", g_ticks);
    for (uint64_t i = 0; i < hi - lo; i++)
        if (page_hits[i] * 100 > g_ticks) fprintf(stderr, "  %#llx: %u\n", (unsigned long long)(WN_IMG_LO + (i << 12)), page_hits[i]);
}
#else       /* Switch: no /proc */
static void clear_sd(void) {}
static void scan_sd(void) {}
#endif
static void run_jobs(uint64_t rsp) {
    in_parallel = 1;
    for (;;) {
        int i = __atomic_fetch_add(&next_job, 1, __ATOMIC_RELAXED), have;
        while (i >= (have = __atomic_load_n(&published, __ATOMIC_ACQUIRE))) {
            if (__atomic_load_n(&closed, __ATOMIC_ACQUIRE)) { have = __atomic_load_n(&published, __ATOMIC_ACQUIRE); break; }
            struct timespec t = {0, 40000};      /* asleep, not spinning: the render thread shares core 1 */
            nanosleep(&t, NULL);
        }
        if (i >= have) break;
        job *j = &jobs[i];
        /* the skeletons lie apart in memory: the next jobs' lines are fetched while this one is computed */
        if (i + 4 < have) { const char *s = (const char *)(uintptr_t)jobs[i + 4].skel; __builtin_prefetch(s); __builtin_prefetch(s + 64); }
        if (i + 2 < have) {
            uint64_t s = jobs[i + 2].skel;
            __builtin_prefetch((void *)(uintptr_t)LD64(s + 0x70)); __builtin_prefetch((char *)(uintptr_t)LD64(s + 0x70) + 64);      /* the channels */
            __builtin_prefetch((char *)(uintptr_t)LD64(s + 0x70) + 0xe0); __builtin_prefetch((void *)(uintptr_t)LD64(s + 8)); __builtin_prefetch((void *)(uintptr_t)LD64(s + 0x18));
            __builtin_prefetch((void *)(uintptr_t)jobs[i + 2].ent);
        }
        wn_rand_seed = base_seed ^ (uint32_t)(i * 2654435761u);
        if (globals > 0) clear_sd();
        __real_f_e1e420(j->skel, j->ent, (uint64_t)(uintptr_t)j->frame, rsp, j->dt);
        if (globals > 0) scan_sd();
    }
    in_parallel = 0;
}
static void *worker(void *p) {
    wn_tls_init_thread();
    extern void wnx_pin_core(int, const char *) __attribute__((weak));
    if (wnx_pin_core) wnx_pin_core(1 + (int)(intptr_t)p % 2, "skeleton worker");    /* cores 1 and 2 (Switch) */
    extern int wnx_prof_thread(const char *) __attribute__((weak));      /* CPU time and the sampler (wn_nx_prof.c) */
    if (wnx_prof_thread) { char n[16]; snprintf(n, sizeof n, "skel %d", (int)(intptr_t)p); wnx_prof_thread(n); }
    uint64_t stack = wn_new_stack(16 << 20);
    unsigned seen = 0;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (generation == seen) pthread_cond_wait(&go, &mu);
        seen = generation;
        pthread_mutex_unlock(&mu);
        run_jobs(stack - 8);
        pthread_mutex_lock(&mu);
        finished++;
        pthread_cond_signal(&done);
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}
static void start(void) {
    nthreads = getenv("WN_PAR_THREADS") ? atoi(getenv("WN_PAR_THREADS")) : 3;
    if (nthreads < 1) nthreads = 1;
    if (nthreads > MAXT) nthreads = MAXT;
    for (int i = 1; i < nthreads; i++) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 16 << 20);
        pthread_t t;
        pthread_create(&t, &a, worker, (void *)(intptr_t)(i - 1));
    }
    fprintf(stderr, "[par] skeleton ticks on %d threads\n", nthreads);
}

wn_ret_rax_xmm0_xmm1 __wrap_f_e1e420(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp, v4f xmm0) {
    if (!collecting || njobs == MAXJ) return __real_f_e1e420(rdi, rsi, rdx, rsp, xmm0);
    job *j = &jobs[njobs++];
    j->skel = rdi; j->ent = rsi; j->dt = xmm0;
    memcpy(j->frame, (const void *)(uintptr_t)rdx, 64);
    if (streaming) __atomic_store_n(&published, njobs, __ATOMIC_RELEASE);
    wn_ret_rax_xmm0_xmm1 r;
    memset(&r, 0, sizeof r);
    return r;
}

/* a few thousand particle systems a frame, most with nothing to do, hardly ever two threads at once: one atomic
 * exchange instead of a mutex; the one that waits sleeps, for the holder may have lost its core to the render thread */
static int particle_held;
static inline void particle_lock(void) {
    int n = 0;
    while (__atomic_exchange_n(&particle_held, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&particle_held, __ATOMIC_RELAXED))
            if (++n > 200) { struct timespec t = {0, 10000}; nanosleep(&t, NULL); }
    }
}
/* A particle system without particles that emits none (nearly all of them: every soldier carries a few) only gets its
 * place in the world, its own frame (+0x148) times the owner's, and a radius of 0. The lifted code stores each number
 * by itself and reads them back in pairs, which the A57 cannot forward: it waits for the stores. The same sums in the
 * same order here, four at a time. It touches nothing but the system itself: no lock. WN_PS_CHECK=1 (host): compared. */
typedef float f4 __attribute__((vector_size(16), aligned(4), may_alias));
typedef int32_t i4 __attribute__((vector_size(16)));
int wn_ps_native = 1;
static inline int ps_idle(uint64_t p, uint64_t m, wn_ret_xmm0_xmm1 *r) {
    /* the system's five lines asked for together: one after the other they were 4 % of the logic thread (12-29) */
    __builtin_prefetch((void *)(uintptr_t)(p + 0x1b0)); __builtin_prefetch((void *)(uintptr_t)(p + 0x108), 1);
    __builtin_prefetch((void *)(uintptr_t)(p + 0x147), 1); __builtin_prefetch((void *)(uintptr_t)(p + 0x187)); __builtin_prefetch((void *)(uintptr_t)(p + 0x1c0), 1);
    if (LD64(p + 0x18) != LD64(p + 0x20) || (int32_t)LD32(p + 0x1b0) > 0) return 0;
    const f4 *M = (const f4 *)(uintptr_t)m, *L = (const f4 *)(uintptr_t)(p + 0x148);
    f4 *o = (f4 *)(uintptr_t)(p + 0x108), a = M[0], b = M[1], c = M[2], d = M[3], v[4];
    for (int k = 0; k < 4; k++) {
        float x = L[k][0], y = L[k][1], z = L[k][2];
        v[k] = (a * x + b * y) + c * z;
    }
    v[3] = v[3] + d;
    const i4 xyz = {-1, -1, -1, 0};
    for (int k = 0; k < 4; k++) o[k] = (f4)((i4)v[k] & xyz);
    ST32(p + 0x1c0, 0);
    memset(r, 0, sizeof *r);
    r->xmm1[0] = v[3][2];
    return 1;
}
#ifndef __SWITCH__
static int ps_check(uint64_t p, uint64_t m, uint64_t rsi, uint64_t rsp, wn_ret_xmm0_xmm1 *r) {
    static int on = -1;
    static unsigned long n, bad;
    if (on < 0) on = getenv("WN_PS_CHECK") != NULL;
    if (!on) return 0;
    uint8_t was[0x1c8], mine[0x1c8];
    memcpy(was, (void *)(uintptr_t)p, sizeof was);
    if (!ps_idle(p, m, r)) return 0;
    memcpy(mine, (void *)(uintptr_t)p, sizeof mine);
    memcpy((void *)(uintptr_t)p, was, sizeof was);
    wn_ret_xmm0_xmm1 q = __real_f_e631d0(p, rsi, m, rsp);
    if (memcmp(mine, (void *)(uintptr_t)p, sizeof mine) || memcmp(&q.xmm0, &r->xmm0, 4) || memcmp(&q.xmm1, &r->xmm1, 4)) {
        if (bad++ < 5) for (int i = 0; i < 0x1c8; i += 4) if (memcmp(mine + i, (char *)(uintptr_t)p + i, 4)) fprintf(stderr, "[ps] +%#x differs\n", i);
    }
    if (++n % 2000000 == 0) fprintf(stderr, "[ps] %lu idle particle systems compared, %lu differ\n", n, bad);
    return 1;
}
#endif
static unsigned long ps_idle_n;
wn_ret_xmm0_xmm1 __wrap_f_e631d0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    if (wn_ps_native) {
        wn_ret_xmm0_xmm1 r;
#ifndef __SWITCH__
        if (ps_check(rdi, rdx, rsi, rsp, &r)) return r;
#endif
        if (ps_idle(rdi, rdx, &r)) { if (on_logic) ps_idle_n++; return r; }
    }
    if (!in_parallel && !(streaming && collecting && on_logic)) return __real_f_e631d0(rdi, rsi, rdx, rsp);
    particle_lock();
    particle_calls++;
    wn_ret_xmm0_xmm1 r = __real_f_e631d0(rdi, rsi, rdx, rsp);
    __atomic_store_n(&particle_held, 0, __ATOMIC_RELEASE);
    return r;
}

wn_ret_rax_xmm0_xmm1 __wrap_f_e02f40(uint64_t rdi, uint64_t rsi, uint64_t rsp, v4f xmm0) {
    { extern void wnx_playlog_scene(void) __attribute__((weak)); if (wnx_playlog_scene) wnx_playlog_scene(); }      /* the journal */
    static int off = -1;
    if (off < 0) {
        off = getenv("WN_PAR_SKEL_OFF") != NULL;
        globals = getenv("WN_PAR_SKEL_GLOBALS") != NULL;
        if (globals) { setenv("WN_PAR_THREADS", "1", 1); page_hits = calloc(((WN_IMG_HI - WN_IMG_LO) >> 12) + 2, sizeof *page_hits); }
        if (!off) start();
    }
    extern int wn_par_enabled __attribute__((weak));     /* the benchmark switches it per battle (wn_nx_bench.c) */
    if (off || collecting || (&wn_par_enabled && !wn_par_enabled)) return __real_f_e02f40(rdi, rsi, rsp, xmm0);
    njobs = 0;
    uint32_t start_seed = wn_rand_seed, main_seed;
    next_job = 0;
    closed = 0;
    published = 0;
    on_logic = 1;
    streaming = wn_par_stream && nthreads > 1 && !globals;
    if (streaming) {
        base_seed = start_seed ^ 0x5bd1e995u;
        pthread_mutex_lock(&mu);
        finished = 0;
        generation++;
        pthread_cond_broadcast(&go);
        pthread_mutex_unlock(&mu);
    }
    collecting = 1;
    wn_ret_rax_xmm0_xmm1 r = __real_f_e02f40(rdi, rsi, rsp, xmm0);
    collecting = 0;
    main_seed = wn_rand_seed;
    if (!streaming) {
        if (!njobs) return r;
        base_seed = main_seed;
        __atomic_store_n(&published, njobs, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&closed, 1, __ATOMIC_RELEASE);
    if (!streaming && nthreads > 1) {
        pthread_mutex_lock(&mu);
        finished = 0;
        generation++;
        pthread_cond_broadcast(&go);
        pthread_mutex_unlock(&mu);
    }
    run_jobs(rsp - 0x2000);
    /* every worker has left run_jobs before the next rglScene::tick records new jobs */
    pthread_mutex_lock(&mu);
    while (finished < nthreads - 1) pthread_cond_wait(&done, &mu);
    pthread_mutex_unlock(&mu);
    wn_rand_seed = main_seed;
    if (++frames % 1000 == 0) fprintf(stderr, "[par] %lu frames, %d skeleton ticks in the last, %lu particle ticks under the lock, %lu idle ones on the logic thread\n", frames, njobs, particle_calls, ps_idle_n);
    return r;
}
