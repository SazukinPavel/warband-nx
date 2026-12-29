/* rglRenderer::fill_buffers' last loop on several cores (build/Makefile PAR_FB=1, tools/par/fbpar.py).
 * The render thread runs fill_buffers while the logic thread waits for it (the 12-11 console profile: ~10% of the
 * logic frame). Its last loop copies, record by record, fields of the record's mesh into the record; a pass writes
 * only its record, so the passes are split among this thread and two workers (cores 0 and 2: the logic thread
 * waits meanwhile). Each pass is the lifted code itself (fb_rec, generated), the records end bit for bit as with
 * the loop. WN_PAR_FB=0 (host) / wn_par_fb_enabled = 0: the original loop.
 * WN_PAR_FB_CHECK=1 (host): the passes run in parallel, the records are kept, the original loop runs again, and the
 * records are compared byte for byte afterwards (wn_par_fb_done). */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wn_decls.h"

#include "wn_fb_body.inc"

#define MAXR 65536
#define CHUNK 16
int wn_par_fb_enabled = 1;
static uint64_t slots[MAXR];
static int nslots, nthreads = 3, check = -1;
static volatile int next_i, done_workers, gen_no;
static uint64_t cur_rsp;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t go = PTHREAD_COND_INITIALIZER, fin = PTHREAD_COND_INITIALIZER;
static unsigned long frames, passes;

static void run_some(void) {
    for (;;) {
        int i = __atomic_fetch_add(&next_i, CHUNK, __ATOMIC_RELAXED);
        if (i >= nslots) break;
        int e = i + CHUNK < nslots ? i + CHUNK : nslots;
        for (; i < e; i++) {
            /* record -> mesh -> the mesh it was made from, one step ahead of the other */
            if (i + 8 < nslots) __builtin_prefetch((const void *)(uintptr_t)(LD64(slots[i + 8]) + 0x940));
            if (i + 5 < nslots) {
                uint64_t rec = LD64(slots[i + 5]), m = LD64(rec + 0x940);
                __builtin_prefetch((const void *)(uintptr_t)(m + 0xb0));
                __builtin_prefetch((const void *)(uintptr_t)(m + 0x150));
                __builtin_prefetch((const void *)(uintptr_t)(m + 0x230));
                __builtin_prefetch((const void *)(uintptr_t)(m + 0x2c4));
                __builtin_prefetch((const void *)(uintptr_t)(m + 0x3c4));
            }
            if (i + 2 < nslots) {
                uint64_t from = LD64(LD64(LD64(slots[i + 2]) + 0x940) + 0xb0);
                if (from) { __builtin_prefetch((const void *)(uintptr_t)(from + 0x230)); __builtin_prefetch((const void *)(uintptr_t)(from + 0x2c4)); }
            }
            fb_rec(slots[i], cur_rsp);
        }
    }
}
static void *worker(void *arg) {
    extern void wnx_pin_core(int, const char *) __attribute__((weak));
    if (wnx_pin_core) wnx_pin_core((int)(intptr_t)arg, "fill_buffers worker");
    extern void wn_tls_init_thread(void) __attribute__((weak));
    if (wn_tls_init_thread) wn_tls_init_thread();
    int seen = 0;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (gen_no == seen) pthread_cond_wait(&go, &mu);
        seen = gen_no;
        pthread_mutex_unlock(&mu);
        run_some();
        pthread_mutex_lock(&mu);
        done_workers++;
        pthread_cond_signal(&fin);
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}

static uint8_t *saved;
int wn_par_fb_loop(uint64_t r15, uint64_t count_at) {     /* count_at: the context count's address ([rsp+0x40], a promoted slot) */
    static int started;
    if (!started) {
        started = 1;
        const char *e = getenv("WN_PAR_FB");
        if (e && *e == '0') wn_par_fb_enabled = 0;
        check = getenv("WN_PAR_FB_CHECK") != NULL;
        for (int i = 1; i < nthreads; i++) {
            pthread_t t;
            pthread_create(&t, NULL, worker, (void *)(intptr_t)(i == 1 ? 0 : 2));
        }
        fprintf(stderr, "[par] fill_buffers' record loop on %d threads%s\n", nthreads, check ? " (checked against the original)" : "");
    }
    if (!wn_par_fb_enabled) return 0;
    uint32_t count = LD32(count_at);
    nslots = 0;
    for (uint32_t k = 0; k < count; k++) {
        uint64_t c = r15 + (uint64_t)k * 0x320;
        for (uint64_t s = LD64(c - 8), e = LD64(c); s != e && nslots < MAXR; s += 8) slots[nslots++] = s;
    }
    if (nslots >= MAXR) return 0;      /* (never seen) the original loop */
    cur_rsp = 0;
    next_i = 0;
    pthread_mutex_lock(&mu);
    done_workers = 0;
    gen_no++;
    pthread_cond_broadcast(&go);
    pthread_mutex_unlock(&mu);
    run_some();
    pthread_mutex_lock(&mu);
    while (done_workers < nthreads - 1) pthread_cond_wait(&fin, &mu);
    pthread_mutex_unlock(&mu);
    frames++; passes += (unsigned long)nslots;
    if (check) {      /* keep the records; the original loop runs over them again; wn_par_fb_done compares */
        saved = realloc(saved, (size_t)nslots * 0x940);
        for (int i = 0; i < nslots; i++) memcpy(saved + (size_t)i * 0x940, (void *)(uintptr_t)LD64(slots[i]), 0x940);
        return 0;
    }
    return 1;
}
void wn_par_fb_done(void) {
    if (!check || !saved) return;
    static unsigned long checked, bad;
    for (int i = 0; i < nslots; i++) {
        checked++;
        if (memcmp(saved + (size_t)i * 0x940, (void *)(uintptr_t)LD64(slots[i]), 0x940)) {
            if (bad++ < 10) {
                const uint8_t *a = saved + (size_t)i * 0x940, *b = (const uint8_t *)(uintptr_t)LD64(slots[i]);
                int o = 0; while (o < 0x940 && a[o] == b[o]) o++;
                fprintf(stderr, "[par] fill_buffers check: record %d differs at +%#x\n", i, o);
            }
        }
    }
    free(saved); saved = NULL;
    if (frames % 600 == 0) fprintf(stderr, "[par] fill_buffers check: %lu records compared, %lu differ\n", checked, bad);
}
