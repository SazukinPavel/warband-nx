/* rglRenderer::fill_buffers (0xe2e2d0) sorts the frame's render records with
 * std::stable_sort(records, rgl_compare_meshes_to_render): libstdc++'s __stable_sort_adaptive (0xe35690), lifted,
 * calling the lifted comparator for every comparison. On the console this runs in the part of the render thread's
 * frame that the logic thread waits for (profile and timeline of 12-10). The comparator is
 *     a->mesh(+0x940)->sorting_key(+0x380) < b->...      (unsigned 64-bit, 0xe311e0)
 * and a stable sort has exactly one result for a given order, so a native stable merge sort on the precomputed keys
 * gives the same array. Calls with any other comparator go to the lifted function. The temporary buffer the game
 * passes is scratch and freed right after. WN_SORTCHECK=1 (host builds): every sort is also done by the lifted
 * code on a copy and compared. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wn_decls.h"

wn_ret_rax_xmm0_xmm1 __real_f_e35690(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp,
                                     v4f xmm0, v4f xmm1, v4f xmm2, v4f xmm3);

/* fill_buffers walks the frame's records four times (upload check, sorting keys, sort, last loop), each time record ->
 * its mesh -> the mesh it was made from, three loads from main memory that wait for each other: a third of the time the
 * logic thread waits for this function on the console (12-25). Fetched ahead here, one step of the chain at a time;
 * tools/par/fbpar.py puts the calls into the lifted loops. v .. e: the records, i: the one being worked on. */
void wn_fb_ahead(uint64_t v, uint64_t e, uint64_t i) {
    const uint64_t *r = (const uint64_t *)(uintptr_t)v;
    uint64_t n = (e - v) / 8;
    if (i + 12 < n) __builtin_prefetch((const void *)(uintptr_t)(r[i + 12] + 0x940));
    if (i + 8 < n) {
        uint64_t m = *(const uint64_t *)(uintptr_t)(r[i + 8] + 0x940);
        __builtin_prefetch((const void *)(uintptr_t)m);      /* its virtual table: a call per record (12-29) */
        __builtin_prefetch((const void *)(uintptr_t)(m + 0xb0));
        __builtin_prefetch((const void *)(uintptr_t)(m + 0x230));
        __builtin_prefetch((const void *)(uintptr_t)(m + 0x2c4));
    }
    if (i + 4 < n) {
        uint64_t m = *(const uint64_t *)(uintptr_t)(r[i + 4] + 0x940), from = *(const uint64_t *)(uintptr_t)(m + 0xb0);
        if (from) {
            __builtin_prefetch((const void *)(uintptr_t)(from + 0x230));
            __builtin_prefetch((const void *)(uintptr_t)(from + 0x2c4));
        }
    }
}

/* rglScene::tick's lists (tools/par/scenetick.py): a particle system that has nothing to do still costs three loads from
 * main memory, an entity several (4% and 3% of the logic thread in a battle, 12-25). v: the place in the list, e: its end */
#define PFA(x) __builtin_prefetch((const void *)(uintptr_t)(x))
void wn_ps_ahead(uint64_t v, uint64_t e) {
    if (v + 6 * 8 < e) { uint64_t p = *(const uint64_t *)(uintptr_t)(v + 6 * 8); PFA(p); PFA(p + 0x108); PFA(p + 0x148); PFA(p + 0x178); PFA(p + 0x1b0); }
}
/* The particle systems of the entities to come (+0x318 .. +0x320), nearly all idle: found and fetched in three steps, so that
 * wn_par_skel.c's ps_idle does not wait for each. All meshes too was tried: it cost 3.9 % of the logic thread and saved
 * less (console, 12-29). wn_ent_deep = 0: without (the tour's "opt deep 0"). */
#define LDP(x) (*(const uint64_t *)(uintptr_t)(x))
int wn_ent_deep = 1;
#define ENT(k) (v + (k) * 8 < e && (p = LDP(v + (k) * 8)) && LDP(LDP(p) + 0x40) == tick)
static void ent_deep(uint64_t v, uint64_t e) {
    const uint64_t tick = WN_FPTR(0xdfd4f0ull, i_dfd4f0);      /* rglStrategic_entity::tick: the other classes are smaller */
    uint64_t p, b, z;
    if (v + 6 * 8 < e) PFA(LDP(v + 6 * 8) + 0x318);
    if (ENT(4) && (b = LDP(p + 0x318)) < LDP(p + 0x320)) PFA(b);
    if (ENT(2)) {
        b = LDP(p + 0x318); z = LDP(p + 0x320);
        for (int k = 0; b < z && k < 4; b += 8, k++) { uint64_t q = LDP(b); PFA(q + 0x18); PFA(q + 0x1b0); PFA(q + 0x108); }
    }
}
void wn_ent_ahead(uint64_t v, uint64_t e) {
    /* the list is walked twice, the second time for the ticks themselves */
    static uint64_t lv, le;
    static int second;
    if (e != le) second = 0; else if (v <= lv) second = 1;
    lv = v; le = e;
    if (second && wn_ent_deep) ent_deep(v, e);
    if (v + 6 * 8 < e) { uint64_t p = *(const uint64_t *)(uintptr_t)(v + 6 * 8); PFA(p); PFA(p + 0x40); PFA(p + 0xa8); PFA(p + 0x17c); PFA(p + 0x1c0); }
}

typedef struct { uint64_t key, rec; } kv;
static kv *ka, *kb;
static size_t kcap;

static int native_sort(uint64_t *first, size_t n) {
    if (n > kcap) {
        size_t c = n * 2;
        kv *a = realloc(ka, c * sizeof *a), *b = a ? realloc(kb, c * sizeof *b) : NULL;
        if (!a || !b) { if (a) ka = a; if (b) kb = b; kcap = 0; return 0; }
        ka = a; kb = b; kcap = c;
    }
    for (size_t i = 0; i < n; i++) {
        /* each key is two loads deep: the next records' are fetched ahead */
        if (i + 24 < n) __builtin_prefetch((const void *)(uintptr_t)(first[i + 24] + 0x940));
        if (i + 12 < n) __builtin_prefetch((const void *)(uintptr_t)(*(const uint64_t *)(uintptr_t)(first[i + 12] + 0x940) + 0x380));
        uint64_t mesh = *(const uint64_t *)(uintptr_t)(first[i] + 0x940);
        ka[i].key = *(const uint64_t *)(uintptr_t)(mesh + 0x380);
        ka[i].rec = first[i];
    }
    /* bottom-up merge sort: runs of 1, 2, 4...; equal keys keep their order (the left run first) */
    kv *src = ka, *dst = kb;
    for (size_t w = 1; w < n; w *= 2) {
        for (size_t lo = 0; lo < n; lo += 2 * w) {
            size_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n, i = lo, j = mid, o = lo;
            while (i < mid && j < hi) dst[o++] = src[j].key < src[i].key ? src[j++] : src[i++];
            while (i < mid) dst[o++] = src[i++];
            while (j < hi) dst[o++] = src[j++];
        }
        kv *t = src; src = dst; dst = t;
    }
    for (size_t i = 0; i < n; i++) first[i] = src[i].rec;
    return 1;
}

wn_ret_rax_xmm0_xmm1 __wrap_f_e35690(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp,
                                     v4f xmm0, v4f xmm1, v4f xmm2, v4f xmm3) {
    if (r8 != WN_FPTR(0xe311e0ull, i_e311e0) || rsi < rdi || ((rsi - rdi) & 7))
        return __real_f_e35690(rdi, rsi, rdx, rcx, r8, rsp, xmm0, xmm1, xmm2, xmm3);
    size_t n = (size_t)(rsi - rdi) / 8;
    uint64_t *first = (uint64_t *)(uintptr_t)rdi;
#ifndef __SWITCH__
    static int check = -1;
    if (check < 0) check = getenv("WN_SORTCHECK") != NULL;
    if (check) {
        static unsigned long sorts, bad, total; static size_t nmax;
        uint64_t *copy = malloc(n * 8 + 8), *buf = malloc(n * 8 + 8);
        memcpy(copy, first, n * 8);
        __real_f_e35690((uint64_t)(uintptr_t)copy, (uint64_t)(uintptr_t)(copy + n), (uint64_t)(uintptr_t)buf, rcx, r8, rsp, xmm0, xmm1, xmm2, xmm3);
        if (!native_sort(first, n)) memcpy(first, copy, n * 8);
        sorts++; total += n; if (n > nmax) nmax = n;
        if (memcmp(copy, first, n * 8)) bad++;
        if (sorts % 500 == 0 || (bad && bad < 5)) fprintf(stderr, "[sort] render records: %lu sorts, %lu differ (%lu records, at most %zu in one)\n", sorts, bad, total, nmax);
        free(copy); free(buf);
        return (wn_ret_rax_xmm0_xmm1){0, xmm0, xmm1};
    }
#endif
    if (!native_sort(first, n)) return __real_f_e35690(rdi, rsi, rdx, rcx, r8, rsp, xmm0, xmm1, xmm2, xmm3);
    return (wn_ret_rax_xmm0_xmm1){0, xmm0, xmm1};
}
