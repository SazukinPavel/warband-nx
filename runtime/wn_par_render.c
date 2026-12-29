/* Stage C step A2: the object renders of rglScene::render (0xe01170) on several threads (build PAR_RENDER=1).
 * rglScene::render walks the scene's objects and calls each one's render (virtual); rglStrategic_entity::render
 * (0xdfb900) picks the level of detail, skins the meshes and adds them to the frame's list with
 * rglRenderer::add_mesh_to_render (0xe26e10). Probe 7 (runtime/wn_par_probe7.c) showed that these renders can run
 * in any order when the additions are made in the original order; the memory that then differs is the objects'
 * own mesh buffers (allocation order), apart from four shared things, locked here: rglScene::insert_manifold
 * (0xf1b0e0), get_free_render_target_material (0xe40eb0), vector<rglBody_part*>::_M_emplace_back_aux (0xdf8580),
 * and the frame's list itself.
 * While rglScene::render runs on the logic thread, every rglStrategic_entity::render is recorded (arguments and a
 * copy of the prerequisites on the caller's stack) and every addition the scene makes itself gets its place in
 * the order. Before the points after which the list is used or reset (reset_rc 0xe05120, compute_clip_planes
 * 0xddcee0, add_render_context_to_this_frame 0xe26af0) and when rglScene::render returns, the recorded renders run
 * on the logic thread and WN_PAR_THREADS-1 workers, each keeping its additions, and then all additions are made on
 * the logic thread in the original order: the frame's list is the same as with one thread.
 * wn_par_enabled (the benchmark's parallel=, also for the skeleton ticks) switches it per frame. */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_host.h"

void __real_f_e01170(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_rax_rdx_xmm0_xmm1 __real_f_dfb900(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_rax_rdx __real_f_e26e10(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
void __real_f_e05120(uint64_t rdi, uint64_t rsp);
wn_ret_rdx_xmm0_xmm1 __real_f_ddcee0(uint64_t rdi, uint64_t rsp);
void __real_f_e26af0(uint64_t rdi, uint64_t rsi, uint64_t rsp);
wn_ret_rdx __real_f_f1b0e0(uint64_t rdi, uint64_t rsi, uint64_t rsp);
wn_ret_rax_rdx_xmm0_xmm1 __real_f_e40eb0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp, v4f xmm0, v4f xmm1);
wn_ret_rax_rdx __real_f_df8580(uint64_t rdi, uint64_t rsi, uint64_t rsp);
wn_ret_rdx_xmm1 __real_f_e7d630(uint64_t rdi, uint64_t rsi, uint64_t rsp);
wn_ret_rdx_xmm0_xmm1 __real_f_e14470(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp, v4f xmm1);
wn_ret_rdx_xmm0_xmm1 __real_f_e67a40(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
uint64_t wn_new_stack(size_t size);
void wn_tls_init_thread(void);

extern int wn_par_enabled __attribute__((weak));
extern int wn_par_render_enabled __attribute__((weak));     /* the benchmark's a2= (wn_nx_bench.c) */     /* the benchmark's parallel=on/off (wn_nx_bench.c), with the skeletons */

#define MAXJ 8192
#define MAXA 32768
#define MAXT 4
/* next_same: the next render of the same entity this frame (-1 none); a follower runs only after the one before it,
 * on its thread (an entity rendered twice, e.g. for the view and the shadows, changes its own data each time) */
typedef struct { uint64_t ent, rc; uint8_t pre[16]; unsigned slot; int next_same; uint8_t follower; } job;
typedef struct { uint64_t ren, rc, mesh; unsigned slot, sub; int pool; } add;     /* pool >= 0: a deferred rglMesh::render */
/* rglMesh::render (0xe14470) recorded: it puts small meshes into the render context's batches (rc+0x278, one mesh
 * per material, appended by render_mesh_to_mesh): shared by all objects, the order decides the batch. The same for
 * rglParticle_system::render (0xe67a40): the particles go into the scene's mesh of their material. */
#define MAXM 16384
typedef struct { uint64_t mesh, rc, rdx; int kind; uint8_t frame[64] __attribute__((aligned(16))); v4f xmm1; } mrec;     /* kind 1: a particle system */
static mrec mrecs[MAXT + 1][MAXM];      /* [thread + 1]: 0 for the render thread outside the renders */
static int nmrecs[MAXT + 1];
static job jobs[MAXJ];
static add adds_main[MAXA];          /* additions the scene makes itself */
static add adds_t[MAXT][MAXA];       /* additions of the renders run by thread t */
static __thread int in_tableau;
/* while a tableau is made the workers stand still: each is busy only while it runs render code (not while it waits
 * for a posted call, between renders when held, or when done) */
static volatile int busy[MAXT], hold, running;
static pthread_cond_t resume = PTHREAD_COND_INITIALIZER;
static int njobs, nadds_main, nadds_t[MAXT], nthreads, overflow;
/* per thread: only the thread that runs the recorded rglScene::render records (another thread calling these at the
 * same time, the logic thread for one, runs them as they are); session: one recorded frame at a time */
static int timing;                /* WN_PAR_TIME */
static unsigned long direct_n, deferred_n;     /* rglMesh::render on the workers at once / replayed at the flush */
static int getenv_nobatch_all;    /* WN_PAR_DEFER_ALL_MESHES: every rglMesh::render replayed (as before) */
static double job_ms[MAXT], wall_ms, replay_ms;      /* since the last report: renders' own time per thread, the parallel phase, the flush's additions */
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static __thread int collecting;
static int session;
/* WN_PAR_DEFER_MAIN=1: also the calls the scene walk makes itself (on the render thread, between the recorded
 * renders) wait for the flush: the batches then fill in the game's order exactly */
static int defer_main;
static unsigned next_slot;
static volatile int next_job;
static int finished;
static unsigned generation;
static uint32_t base_seed;
static int dbg;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, shared_mu = PTHREAD_MUTEX_INITIALIZER;
/* the shared things call each other (insert_manifold adds body parts): the lock is taken once per thread */
static __thread int shared_depth;
static void shared_unlock(void) { if (!--shared_depth) pthread_mutex_unlock(&shared_mu); }
static pthread_cond_t go = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
static __thread int my_t = -1;           /* the thread's slot while it runs recorded renders */
static __thread unsigned cur_slot, cur_sub;
static void shared_lock(void) { if (dbg > 1) fprintf(stderr, "[par] thread %d: lock (depth %d)\n", my_t, shared_depth); if (!shared_depth++) pthread_mutex_lock(&shared_mu); if (dbg > 1) fprintf(stderr, "[par] thread %d: locked\n", my_t); }
static unsigned long frames, jobs_total;
/* the calls workers post to the logic thread (see serve, post) */
typedef struct req req;
static req *pending;              /* the one posted call (under rq_mu) */
static int pending_done;
static pthread_mutex_t rq_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t rq_cv = PTHREAD_COND_INITIALIZER;
static uint64_t main_rsp;         /* the logic thread's stack area for the calls it runs for workers */
static int serve(void);

/* a worker that is not busy: wait while a tableau is being made */
static void hold_point(void) {
    if (!__atomic_load_n(&hold, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&mu);
    while (__atomic_load_n(&hold, __ATOMIC_ACQUIRE)) pthread_cond_wait(&resume, &mu);
    pthread_mutex_unlock(&mu);
}
/* Water. rglScene::render hands each object render a pointer to a local of its own (rsp+0x30): the render of an
 * entity with a mesh whose shader has flag 1 at +0xad (water) sets its byte to 1 and its float at +4 to the water
 * plane's height (rglEntity, 0xe08300: 0xe083e1, 0xe084e3), and right after the objects (0xe01947) the scene reads it
 * to make the reflection pass and draw the water. A recorded render writes into its job's copy and runs after that
 * read: the world map had no water (12-12). Such entities render at once, in their place, as with one thread: those
 * with a water mesh in their current list, those whose recorded render set the flag in an earlier frame, and every
 * further render of an entity rendered at once this frame (a recorded one keeps its later renders recorded). */
#define MAXW 1024
static uint64_t water_ents[MAXW];       /* entities whose recorded render set the flag (from the workers) */
static int nwater;
static void water_learn(uint64_t ent) {
    int n = __atomic_load_n(&nwater, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) if (__atomic_load_n(&water_ents[i], __ATOMIC_RELAXED) == ent) return;
    int k = __atomic_fetch_add(&nwater, 1, __ATOMIC_ACQ_REL);
    if (k < MAXW) __atomic_store_n(&water_ents[k], ent, __ATOMIC_RELEASE);
    else __atomic_store_n(&nwater, MAXW, __ATOMIC_RELEASE);
}
static int water_mesh(uint64_t ent) {      /* the meshes of rglEntity::render's loop (ent+0x120 .. +0x128) */
    const uint64_t *m = (const uint64_t *)(uintptr_t)*(const uint64_t *)(uintptr_t)(ent + 0x120);
    const uint64_t *e = (const uint64_t *)(uintptr_t)*(const uint64_t *)(uintptr_t)(ent + 0x128);
    for (; m && m < e; m++) {
        if (!*m) continue;
        uint64_t mat = *(const uint64_t *)(uintptr_t)(*m + 0x150);
        if (!mat) continue;
        uint64_t sh = *(const uint64_t *)(uintptr_t)(mat + 0x168);
        if (sh && (*(const uint8_t *)(uintptr_t)(sh + 0xad) & 1)) return 1;
    }
    return 0;
}
#define MAXI 256
static uint64_t inline_ents[MAXI];      /* rendered at once this frame */
static int ninline;
static int render_at_once(uint64_t ent) {
    for (int i = 0; i < ninline; i++) if (inline_ents[i] == ent) return 1;
    int n = __atomic_load_n(&nwater, __ATOMIC_ACQUIRE), w = water_mesh(ent);
    for (int i = 0; !w && i < n && i < MAXW; i++) if (__atomic_load_n(&water_ents[i], __ATOMIC_ACQUIRE) == ent) w = 1;
    if (!w || ninline == MAXI) return 0;
    for (int i = 0; i < njobs; i++) if (jobs[i].ent == ent) return 0;      /* recorded earlier this frame: keep the order */
    inline_ents[ninline++] = ent;
    return 1;
}
static void run_jobs(int t, uint64_t rsp) {
    my_t = t;
    if (t > 0) __atomic_store_n(&busy[t], 1, __ATOMIC_RELEASE);
    for (;;) {
        if (t > 0 && __atomic_load_n(&hold, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&busy[t], 0, __ATOMIC_RELEASE);
            hold_point();
            __atomic_store_n(&busy[t], 1, __ATOMIC_RELEASE);
        }
        int i = __atomic_fetch_add(&next_job, 1, __ATOMIC_RELAXED);
        if (i >= njobs) break;
        if (t == 0) serve();      /* the logic thread runs the calls workers post, also between its own renders */
        if (i + 4 < njobs) { const char *e = (const char *)(uintptr_t)jobs[i + 4].ent; __builtin_prefetch(e); __builtin_prefetch(e + 64); __builtin_prefetch(e + 0x100); }
        if (i + 2 < njobs) {      /* the entity's list of meshes */
            const uint64_t *m = (const uint64_t *)(uintptr_t)LD64(jobs[i + 2].ent + 0x120), *me = (const uint64_t *)(uintptr_t)LD64(jobs[i + 2].ent + 0x128);
            if (m && m < me) __builtin_prefetch(m);
        }
        if (i + 1 < njobs) {
            const uint64_t *m = (const uint64_t *)(uintptr_t)LD64(jobs[i + 1].ent + 0x120), *me = (const uint64_t *)(uintptr_t)LD64(jobs[i + 1].ent + 0x128);
            for (int k = 0; m && m < me && k < 8; m++, k++) __builtin_prefetch((void *)(uintptr_t)*m);
        }
        if (jobs[i].follower) continue;
        for (int k = i; k >= 0; k = jobs[k].next_same) {
            job *j = &jobs[k];
            cur_slot = j->slot; cur_sub = 0;
            wn_rand_seed = base_seed ^ (uint32_t)(k * 2654435761u);
            double tj = timing ? now_ms() : 0;
            uint8_t was = j->pre[0];
            __real_f_dfb900(j->ent, j->rc, (uint64_t)(uintptr_t)j->pre, rsp);
            if (!was && j->pre[0]) water_learn(j->ent);
            if (timing) job_ms[t] += now_ms() - tj;
        }
    }
    if (t > 0) __atomic_store_n(&busy[t], 0, __ATOMIC_RELEASE);
    my_t = -1;
}
static void *worker(void *p) {
    int t = (int)(intptr_t)p;

    wn_tls_init_thread();
    extern void wnx_pin_core(int, const char *) __attribute__((weak));
    if (wnx_pin_core) wnx_pin_core(t % 2 ? 2 : 1, "render-list worker");
    extern int wnx_prof_thread(const char *) __attribute__((weak));      /* CPU time and the sampler (wn_nx_prof.c) */
    if (wnx_prof_thread) { char n[16]; snprintf(n, sizeof n, "a2 %d", t); wnx_prof_thread(n); }
    uint64_t stack = wn_new_stack(16 << 20);
    unsigned seen = 0;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (generation == seen) pthread_cond_wait(&go, &mu);
        seen = generation;
        pthread_mutex_unlock(&mu);
        run_jobs(t, stack - 8);
        pthread_mutex_lock(&mu);
        finished++;
        pthread_cond_signal(&done);
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}
static void start(void) {
    dbg = getenv("WN_PAR_DEBUG") ? atoi(getenv("WN_PAR_DEBUG")) : 0;     /* 1: flushes, tableaux; 2: also critical sections, posts */
    defer_main = getenv("WN_PAR_DEFER_MAIN") != NULL;
    getenv_nobatch_all = getenv("WN_PAR_DEFER_ALL_MESHES") != NULL;
    nthreads = getenv("WN_PAR_THREADS") ? atoi(getenv("WN_PAR_THREADS")) : 3;
    if (nthreads < 1) nthreads = 1;
    if (nthreads > MAXT) nthreads = MAXT;
    for (int i = 1; i < nthreads; i++) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 16 << 20);
        pthread_t th;
        pthread_create(&th, &a, worker, (void *)(intptr_t)i);
    }
    fprintf(stderr, "[par] object renders on %d threads\n", nthreads);
}

static int by_place(const void *x, const void *y) {
    const add *a = x, *b = y;
    if (a->slot != b->slot) return a->slot < b->slot ? -1 : 1;
    return a->sub < b->sub ? -1 : a->sub > b->sub;
}

/* the renders of one entity chained in their order (open addressing on the entity, from the last job back) */
#define EN 16384
static struct { uint64_t ent; int job; } emap[EN];
static void link_same_entities(void) {
    memset(emap, 0, sizeof emap);
    for (int i = njobs - 1; i >= 0; i--) {
        jobs[i].next_same = -1; jobs[i].follower = 0;
        uint64_t e = jobs[i].ent;
        for (unsigned h = (unsigned)((e >> 4) * 2654435761u) % EN, n = 0; n < EN; h = (h + 1) % EN, n++) {
            if (!emap[h].ent) { emap[h].ent = e; emap[h].job = i; break; }
            if (emap[h].ent == e) { jobs[i].next_same = emap[h].job; jobs[emap[h].job].follower = 1; emap[h].job = i; break; }
        }
    }
}

/* the recorded renders on all threads, then every addition in the original order */
static add merged[MAXA * (MAXT + 1)];
/* the additions into the original order: by slot (one job or one addition of the scene), then sub. A slot's
 * additions all come from one list, in sub order (one thread runs a job, numbering its additions), so a stable
 * counting sort by slot gives exactly qsort's (slot, sub) order in O(n): the console profile of 12-10 had qsort with
 * by_place at 2.5% of the logic thread. WN_PAR_SORTCHECK (host): compared with qsort every flush. */
static add sorted_[MAXA * (MAXT + 1)];
#define PS_CAP (MAXA * (MAXT + 1))
static unsigned ps_count[PS_CAP + 1];
static void place_sort(int n) {
    if (n < 2) return;
    unsigned lo = merged[0].slot, hi = merged[0].slot;
    for (int i = 1; i < n; i++) { if (merged[i].slot < lo) lo = merged[i].slot; if (merged[i].slot > hi) hi = merged[i].slot; }
    if (hi - lo >= PS_CAP) { qsort(merged, (size_t)n, sizeof *merged, by_place); return; }
    unsigned range = hi - lo + 1;
    memset(ps_count, 0, (range + 1) * sizeof *ps_count);
    for (int i = 0; i < n; i++) ps_count[merged[i].slot - lo + 1]++;
    for (unsigned k = 1; k <= range; k++) ps_count[k] += ps_count[k - 1];
    for (int i = 0; i < n; i++) sorted_[ps_count[merged[i].slot - lo]++] = merged[i];
#ifndef __SWITCH__
    static int check = -1;
    if (check < 0) check = getenv("WN_PAR_SORTCHECK") != NULL;
    if (check) {
        static unsigned long flushes, bad;
        qsort(merged, (size_t)n, sizeof *merged, by_place);
        flushes++;
        if (memcmp(merged, sorted_, (size_t)n * sizeof *merged)) bad++;
        if (flushes % 300 == 0 || (bad && bad < 5)) fprintf(stderr, "[par] sort check: %lu flushes, %lu differ\n", flushes, bad);
    }
#endif
    memcpy(merged, sorted_, (size_t)n * sizeof *merged);
}

static void flush(uint64_t rsp) {
    if (dbg > 0) fprintf(stderr, "[par] flush: %d renders, %d own additions\n", njobs, nadds_main);
    if (njobs) {
        link_same_entities();
        uint32_t seed = wn_rand_seed;
        base_seed = seed;
        next_job = 0;
        if (nthreads > 1) {
            pthread_mutex_lock(&mu);
            finished = 0;
            generation++;
            pthread_cond_broadcast(&go);
            pthread_mutex_unlock(&mu);
        }
        main_rsp = rsp - 0x8000;
        double tw = timing ? now_ms() : 0;
        running = nthreads > 1;
        run_jobs(0, rsp - 0x4000);
        /* wait for the workers, running the calls they post meanwhile */
        for (;;) {
            serve();
            pthread_mutex_lock(&mu);
            int all = finished >= nthreads - 1;
            pthread_mutex_unlock(&mu);
            if (all) break;
            pthread_mutex_lock(&rq_mu);
            if (!pending || pending_done) {
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_nsec += 200000;
                if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
                pthread_cond_timedwait(&rq_cv, &rq_mu, &ts);
            }
            pthread_mutex_unlock(&rq_mu);
        }
        running = 0;
        if (timing) wall_ms += now_ms() - tw;
        wn_rand_seed = seed;
        jobs_total += (unsigned long)njobs;
    }
    int n = 0;
    for (int i = 0; i < nadds_main; i++) merged[n++] = adds_main[i];
    for (int t = 0; t < nthreads; t++) for (int i = 0; i < nadds_t[t]; i++) merged[n++] = adds_t[t][i];
    double tr = timing ? now_ms() : 0;
    place_sort(n);
    for (int i = 0; i < n; i++) {
        if (merged[i].pool < 0) { __real_f_e26e10(merged[i].ren, merged[i].rc, merged[i].mesh, rsp - 0x4000); continue; }
        mrec *m = &mrecs[merged[i].pool][merged[i].mesh];
#ifdef WN_FIXED     /* WN_PAR_CHECK (x86 test builds): the mesh of a recorded rglMesh::render still an rglMesh */
        static int check = -1;
        if (check < 0) check = getenv("WN_PAR_CHECK") != NULL;
        if (check && !m->kind && *(const uint64_t *)(uintptr_t)m->mesh != 0x141a8a8)
            fprintf(stderr, "[par] recorded rglMesh::render of %#llx (pool %d): no longer an rglMesh (vtable %#llx)\n",
                    (unsigned long long)m->mesh, merged[i].pool, (unsigned long long)*(const uint64_t *)(uintptr_t)m->mesh);
#endif
        collecting = 0;      /* as in the game: its additions straight to the list */
        if (m->kind) __real_f_e67a40(m->mesh, m->rc, m->rdx, rsp - 0x4000);
        else __real_f_e14470(m->mesh, m->rc, (uint64_t)(uintptr_t)m->frame, rsp - 0x4000, m->xmm1);
        collecting = 1;
    }
    if (timing) replay_ms += now_ms() - tr;
    njobs = nadds_main = 0;
    for (int t = 0; t < MAXT; t++) nadds_t[t] = 0;
    for (int t = 0; t <= MAXT; t++) nmrecs[t] = 0;
    if (dbg > 0) fprintf(stderr, "[par] flush done: %d additions\n", n);
}

wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_dfb900(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    if (!collecting || my_t >= 0 || overflow || njobs == MAXJ || render_at_once(rdi)) return __real_f_dfb900(rdi, rsi, rdx, rsp);
    job *j = &jobs[njobs++];
    j->ent = rdi; j->rc = rsi; j->slot = next_slot++;
    memcpy(j->pre, (const void *)(uintptr_t)rdx, sizeof j->pre);
    wn_ret_rax_rdx_xmm0_xmm1 r;
    memset(&r, 0, sizeof r);
    return r;
}

wn_ret_rax_rdx __wrap_f_e26e10(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    add *a = NULL;
    if (my_t >= 0) {
        if (nadds_t[my_t] < MAXA) { a = &adds_t[my_t][nadds_t[my_t]++]; a->slot = cur_slot; a->sub = cur_sub++; }
    } else if (collecting) {
        if (nadds_main < MAXA) { a = &adds_main[nadds_main++]; a->slot = next_slot++; a->sub = 0; }
    }
    if (!a) {
        if (collecting || my_t >= 0) overflow = 1;      /* no room: the rest of this frame runs as it is */
        if (my_t >= 0) {      /* a worker cannot add to the list itself: drop is wrong, so wait for the lock */
            shared_lock();
            wn_ret_rax_rdx r = __real_f_e26e10(rdi, rsi, rdx, rsp);
            shared_unlock();
            return r;
        }
        return __real_f_e26e10(rdi, rsi, rdx, rsp);
    }
    a->ren = rdi; a->rc = rsi; a->mesh = rdx; a->pool = -1;
    wn_ret_rax_rdx r;
    memset(&r, 0, sizeof r);
    return r;
}

/* The shared things the renders touch run on the logic thread, as in the game (get_free_render_target_material
 * makes textures through the render thread's queue, which only serves the logic thread: a worker calling it
 * waited for ever). A worker posts the call and waits; the logic thread runs it between and after its renders. */
/* the tableau, made on the render thread as in the game: none of its renders recorded, its own rglScene::render
 * not on the workers */
static wn_ret_rdx_xmm1 tableau(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    int was = collecting, saved = my_t, held = running;
    if (held) {      /* the workers stop where they are not running render code */
        __atomic_store_n(&hold, 1, __ATOMIC_RELEASE);
        for (int t = 1; t < nthreads; t++) while (__atomic_load_n(&busy[t], __ATOMIC_ACQUIRE)) sched_yield();
    }
    if (dbg > 0) fprintf(stderr, "[par] tableau %#llx (collecting %d, thread %d)\n", (unsigned long long)rdi, was, saved);
    collecting = 0; my_t = -1; in_tableau++;
    wn_ret_rdx_xmm1 r = __real_f_e7d630(rdi, rsi, rsp);
    in_tableau--; collecting = was; my_t = saved;
    if (held) {
        pthread_mutex_lock(&mu);
        hold = 0;
        pthread_cond_broadcast(&resume);
        pthread_mutex_unlock(&mu);
    }
    return r;
}
struct req { int kind; uint64_t a[6]; v4f x0, x1; wn_ret_rax_rdx_xmm0_xmm1 r4; wn_ret_rdx r2; wn_ret_rax_rdx r3; wn_ret_rdx_xmm1 r5; };
static void run_req(req *q) {
    if (q->kind == 1) q->r2 = __real_f_f1b0e0(q->a[0], q->a[1], main_rsp);
    else if (q->kind == 2) q->r4 = __real_f_e40eb0(q->a[0], q->a[1], q->a[2], q->a[3], q->a[4], main_rsp, q->x0, q->x1);
    else if (q->kind == 3) q->r3 = __real_f_df8580(q->a[0], q->a[1], main_rsp);
    else if (q->kind == 4) q->r5 = tableau(q->a[0], q->a[1], main_rsp);
}
/* the logic thread: run a posted call if there is one (0: none) */
static int serve(void) {
    pthread_mutex_lock(&rq_mu);
    req *q = pending;
    if (q && !pending_done) {
        pthread_mutex_unlock(&rq_mu);
        int saved = my_t;
        my_t = -1;           /* as the game: the logic thread, not a worker */
        run_req(q);
        my_t = saved;
        pthread_mutex_lock(&rq_mu);
        pending_done = 1;
        pthread_cond_broadcast(&rq_cv);
        pthread_mutex_unlock(&rq_mu);
        return 1;
    }
    pthread_mutex_unlock(&rq_mu);
    return 0;
}
/* a worker: post the call and wait until the logic thread has run it */
static void post(req *q) {
    if (dbg > 0) fprintf(stderr, "[par] thread %d posts call %d\n", my_t, q->kind);
    __atomic_store_n(&busy[my_t], 0, __ATOMIC_RELEASE);
    pthread_mutex_lock(&rq_mu);
    while (pending) pthread_cond_wait(&rq_cv, &rq_mu);      /* one at a time */
    pending = q; pending_done = 0;
    pthread_cond_broadcast(&rq_cv);
    while (!pending_done) pthread_cond_wait(&rq_cv, &rq_mu);
    pending = NULL;
    pthread_cond_broadcast(&rq_cv);
    pthread_mutex_unlock(&rq_mu);
    hold_point();
    __atomic_store_n(&busy[my_t], 1, __ATOMIC_RELEASE);
}

/* the shared things the renders touch, one thread at a time while they run on several */
wn_ret_rdx __wrap_f_f1b0e0(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    if (my_t <= 0) return __real_f_f1b0e0(rdi, rsi, rsp);
    req q = {.kind = 1, .a = {rdi, rsi}};
    post(&q);
    return q.r2;
}
wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_e40eb0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp, v4f xmm0, v4f xmm1) {
    if (my_t <= 0) return __real_f_e40eb0(rdi, rsi, rdx, rcx, r8, rsp, xmm0, xmm1);
    req q = {.kind = 2, .a = {rdi, rsi, rdx, rcx, r8}, .x0 = xmm0, .x1 = xmm1};
    post(&q);
    return q.r4;
}
wn_ret_rax_rdx __wrap_f_df8580(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    if (my_t <= 0) return __real_f_df8580(rdi, rsi, rsp);
    req q = {.kind = 3, .a = {rdi, rsi}};
    post(&q);
    return q.r3;
}

/* debugging (WN_PAR_DEBUG): the game's critical sections entered and left, per thread */
wn_ret_rax_rdx_xmm0_xmm1 __real_f_eb9c70(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_rax_rdx_xmm0_xmm1 __real_f_eb9cb0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_eb9c70(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    if (dbg > 1 && collecting) fprintf(stderr, "[par] thread %d enters critical section %#llx from @%ld\n", my_t, (unsigned long long)rdi,
                                       (long)((uintptr_t)__builtin_return_address(0) - (uintptr_t)&__wrap_f_eb9c70));
    wn_ret_rax_rdx_xmm0_xmm1 r = __real_f_eb9c70(rdi, rsi, rdx, rsp);
    if (dbg > 1 && collecting) fprintf(stderr, "[par] thread %d in critical section %#llx\n", my_t, (unsigned long long)rdi);
    return r;
}
wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_eb9cb0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    if (dbg > 1 && collecting) fprintf(stderr, "[par] thread %d leaves critical section %#llx\n", my_t, (unsigned long long)rdi);
    return __real_f_eb9cb0(rdi, rsi, rdx, rsp);
}

/* a place in the order for a deferred call; NULL: no room */
static mrec *defer(void) {
    int pool = my_t + 1;
    add *a = NULL;
    if (nmrecs[pool] < MAXM) {
        if (my_t >= 0) { if (nadds_t[my_t] < MAXA) { a = &adds_t[my_t][nadds_t[my_t]++]; a->slot = cur_slot; a->sub = cur_sub++; } }
        else if (nadds_main < MAXA) { a = &adds_main[nadds_main++]; a->slot = next_slot++; a->sub = 0; }
    }
    if (!a) { overflow = 1; return NULL; }
    a->ren = 0; a->rc = 0; a->mesh = (uint64_t)nmrecs[pool]; a->pool = pool;
    return &mrecs[pool][nmrecs[pool]++];
}
wn_ret_rdx_xmm0_xmm1 __wrap_f_e67a40(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    if (my_t < 0 && (!collecting || !defer_main)) return __real_f_e67a40(rdi, rsi, rdx, rsp);
    mrec *m = defer();
    if (!m) {      /* no room: run it now, one thread at a time (the order may then differ from the game's) */
        shared_lock();
        wn_ret_rdx_xmm0_xmm1 r = __real_f_e67a40(rdi, rsi, rdx, rsp);
        shared_unlock();
        return r;
    }
    m->kind = 1; m->mesh = rdi; m->rc = rsi; m->rdx = rdx;
    wn_ret_rdx_xmm0_xmm1 r;
    memset(&r, 0, sizeof r);
    return r;
}
/* could this rglMesh::render put the mesh into a batch? The only way there (0xe1459a -> 0xe14d40) needs the render
 * context's batching flag (rc+0x1ea), a shader without flag 0x2000 and a material with flag 0x40000 or 0x80000. A
 * mesh without a material yet gets the default one inside: counted as could. 0: it can run on a worker at once. */
/* A mesh can be shared by several objects (instances of one mesh), and rglMesh::render rebuilds the mesh's own
 * vertex data first when its animation frame changed (0xe0d5f0: vectors at +0x1b8 and +0x1e8 reallocated). Two
 * workers doing that for the same mesh at once crashed (memmove into a null buffer, rglMesh::render <- rglEntity <-
 * rglStrategic_entity::render on a worker, entering a battle, 12-13): while the renders run on several threads the
 * rebuild runs on one thread at a time (one lock, recursive: no order between locks to get wrong; a lock per mesh
 * address hung the game, 12-17) */
wn_ret_rdx_xmm0_xmm1 __real_f_e0d5f0(uint64_t rdi, uint64_t rdx, uint64_t rsp, v4f xmm0);
static pthread_mutex_t rebuild_mu = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
wn_ret_rdx_xmm0_xmm1 __wrap_f_e0d5f0(uint64_t rdi, uint64_t rdx, uint64_t rsp, v4f xmm0) {
    if (!running) return __real_f_e0d5f0(rdi, rdx, rsp, xmm0);
    pthread_mutex_lock(&rebuild_mu);
    wn_ret_rdx_xmm0_xmm1 r = __real_f_e0d5f0(rdi, rdx, rsp, xmm0);
    pthread_mutex_unlock(&rebuild_mu);
    return r;
}
static int may_batch(uint64_t mesh, uint64_t rc) {
    if (getenv_nobatch_all) return 1;
    if (!*(const uint8_t *)(uintptr_t)(rc + 0x1ea)) return 0;
    uint64_t mat = *(const uint64_t *)(uintptr_t)(mesh + 0x150);
    if (!mat) return 1;
    uint64_t shader = *(const uint64_t *)(uintptr_t)(mat + 0x168);
    if (shader && (*(const uint32_t *)(uintptr_t)(shader + 0xac) & 0x2000)) return 0;
    return (*(const uint32_t *)(uintptr_t)(mat + 0xb0) & 0xc0000) != 0;
}
wn_ret_rdx_xmm0_xmm1 __wrap_f_e14470(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp, v4f xmm1) {
    if (my_t < 0 && (!collecting || !defer_main)) return __real_f_e14470(rdi, rsi, rdx, rsp, xmm1);
    if (my_t >= 0 && !may_batch(rdi, rsi)) {
        if (timing) __atomic_fetch_add(&direct_n, 1, __ATOMIC_RELAXED);
        return __real_f_e14470(rdi, rsi, rdx, rsp, xmm1);
    }
    if (timing) __atomic_fetch_add(&deferred_n, 1, __ATOMIC_RELAXED);
    mrec *m = defer();
    if (!m) {      /* no room: run it now, one thread at a time (the batch order may then differ from the game's) */
        shared_lock();
        wn_ret_rdx_xmm0_xmm1 r = __real_f_e14470(rdi, rsi, rdx, rsp, xmm1);
        shared_unlock();
        return r;
    }
    m->kind = 0; m->mesh = rdi; m->rc = rsi; m->xmm1 = xmm1;
    memcpy(m->frame, (const void *)(uintptr_t)rdx, sizeof m->frame);
    wn_ret_rdx_xmm0_xmm1 r;
    memset(&r, 0, sizeof r);
    return r;
}
/* rglMesh::set_material (0xddcc50) counts the uses of a material (material+0x1a0, plain add and subtract) and
 * rglResource_manager::get_material (0xe35d80) may make one: one thread at a time while the renders run on several */
wn_ret_rax_rdx __real_f_ddcc50(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_rax_rdx_xmm0_xmm1 __real_f_e35d80(uint64_t rdi, uint64_t rsi, uint64_t rsp);
static pthread_mutex_t res_mu = PTHREAD_MUTEX_INITIALIZER;
wn_ret_rax_rdx __wrap_f_ddcc50(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    if (!running) return __real_f_ddcc50(rdi, rsi, rdx, rsp);
    pthread_mutex_lock(&res_mu);
    wn_ret_rax_rdx r = __real_f_ddcc50(rdi, rsi, rdx, rsp);
    pthread_mutex_unlock(&res_mu);
    return r;
}
wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_e35d80(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    if (!running) return __real_f_e35d80(rdi, rsi, rsp);
    pthread_mutex_lock(&res_mu);
    wn_ret_rax_rdx_xmm0_xmm1 r = __real_f_e35d80(rdi, rsi, rsp);
    pthread_mutex_unlock(&res_mu);
    return r;
}

/* tableau_manager_callback (0xe7d630): a banner or shield texture made on first use during a render. On the
 * render thread (directx_thread_id, which runs rglScene::render) it is made at once; on any other thread it is
 * queued for the render thread and waited for (wait_directx_operations) - a worker waited for the render thread,
 * which was waiting for the workers. So a worker posts it, and the render thread makes it as in the game. */
wn_ret_rdx_xmm1 __wrap_f_e7d630(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    if (my_t < 0 && !collecting) return __real_f_e7d630(rdi, rsi, rsp);
    if (my_t <= 0) return tableau(rdi, rsi, rsp);     /* the render thread, during a recorded frame */
    req q = {.kind = 4, .a = {rdi, rsi}};
    post(&q);
    return q.r5;
}

/* the points after which the frame's list is used or reset: the recorded work first */
static void flush_at(const char *where, uint64_t rsp) {
    if (dbg > 0) fprintf(stderr, "[par] %s: flush (thread %d, in tableau %d)\n", where, my_t, in_tableau);
    flush(rsp);
}
void __wrap_f_e05120(uint64_t rdi, uint64_t rsp) { if (collecting && my_t < 0) flush_at("reset_rc", rsp); __real_f_e05120(rdi, rsp); }
wn_ret_rdx_xmm0_xmm1 __wrap_f_ddcee0(uint64_t rdi, uint64_t rsp) { if (collecting && my_t < 0) flush_at("clip_planes", rsp); return __real_f_ddcee0(rdi, rsp); }
void __wrap_f_e26af0(uint64_t rdi, uint64_t rsi, uint64_t rsp) { if (collecting && my_t < 0) flush_at("add_rc", rsp); __real_f_e26af0(rdi, rsi, rsp); }

static double scene_ms;          /* time in the frames' rglScene::render (WN_PAR_TIME: printed every 250) */
static unsigned long scene_n;
static void scene_time(double t0, int par) {
    if (!timing) return;
    scene_ms += now_ms() - t0;
    if (++scene_n % 250 == 0) {
        double cpu = 0;
        for (int t = 0; t < MAXT; t++) { cpu += job_ms[t]; job_ms[t] = 0; }
        fprintf(stderr, "[par] rglScene::render %.3f ms a call (%s); object renders %.3f ms of work in %.3f ms (x%.2f), additions %.3f ms; meshes %lu at once, %lu replayed\n",
                scene_ms / 250, par ? "threads" : "one thread", cpu / 250, wall_ms / 250, wall_ms > 0 ? cpu / wall_ms : 0, replay_ms / 250, direct_n, deferred_n);
        direct_n = deferred_n = 0;
        scene_ms = wall_ms = replay_ms = 0;
    }
}
void __wrap_f_e01170(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    static int off = -1;
    if (off < 0) {
        off = getenv("WN_PAR_RENDER_OFF") != NULL; timing = getenv("WN_PAR_TIME") != NULL;
#ifdef WN_NX_GAMEDIR
        {   /* par_render=0 in the deko3d layer's options (dkgl.cfg): the object renders on one thread */
            FILE *cf = fopen(WN_NX_GAMEDIR "dkgl.cfg", "r");
            char ln[128];
            while (cf && fgets(ln, sizeof ln, cf)) if (!strncmp(ln, "par_render=0", 12)) off = 1;
            if (cf) fclose(cf);
            if (off) fprintf(stderr, "[par] object renders on one thread (par_render=0)\n");
        }
#endif
        if (!off) start();
    }
    if (collecting || in_tableau || my_t >= 0 || __atomic_exchange_n(&session, 1, __ATOMIC_ACQUIRE)) { __real_f_e01170(rdi, rsi, rdx, rsp); return; }
    double t0 = now_ms();
    if (off || (&wn_par_enabled && !wn_par_enabled) || (&wn_par_render_enabled && !wn_par_render_enabled)) {
        __atomic_store_n(&session, 0, __ATOMIC_RELEASE);
        __real_f_e01170(rdi, rsi, rdx, rsp); scene_time(t0, 0); return;
    }
    collecting = 1; overflow = 0; ninline = 0;
    njobs = nadds_main = 0; next_slot = 0;
    for (int t = 0; t < MAXT; t++) nadds_t[t] = 0;
    __real_f_e01170(rdi, rsi, rdx, rsp);
    flush(rsp);
    collecting = 0;
    __atomic_store_n(&session, 0, __ATOMIC_RELEASE);
    scene_time(t0, 1);
    if (++frames % 1000 == 0) fprintf(stderr, "[par] %lu scene renders, %lu object renders on threads\n", frames, jobs_total);
}
