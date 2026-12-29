/* The script interpreter's most frequent operations natively: Operation::run(long long *locals, int const&, int &)
 * (0x102b050). The game runs each operation through a function with a 67 KB stack frame, a table of 2700 cases and
 * two or three calls; a script that compares every agent with every other one (the courage scores, every 3 s in
 * Native and in most mods) runs millions of them in one frame.
 *
 * Only operations without side effects besides their destination are here, and only with valid parameters: anything
 * else (an agent that is gone, a slot past the end, a rare parameter type) goes to the original code, before anything
 * has been changed. Rules of the original, for every operation:
 *   opcode bit 31 = neg, bit 30 = this_or_next; "or done" (0x44df094) = a this_or_next before it succeeded: skipped.
 *   a condition's result is inverted by neg; an operation that is not a condition succeeds, with neg it fails.
 * WN_OPS_CHECK=1 (host): every fast result is compared with the original's, which is what then counts. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_rt.h"

#define CUR_OP    S(0x44df090ull)
#define OR_DONE   S(0x44df094ull)
#define WARNINGS  S(0x44df098ull)
#define MISSION   S(0x40f5b40ull)
#define GAME      S(0x40fde28ull)
#define GVARS     S(0x40f6408ull)      /* std::vector<long long> of the global variables */
#define REGS      S(0x40f6420ull)
#define POSREGS   S(0x40f6820ull)      /* rglMatrix_frame[128], 64 bytes each */
#define AGENT_SIZE 0x94c0ull

wn_ret_rax_rdx_xmm0_xmm1 __real_f_102b050(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp);

static inline int64_t eval(uint64_t p, uint64_t locals) {
    if ((int64_t)p < 0) return (int64_t)p;
    uint64_t v = p & 0xffffffffffffffull;
    switch (p >> 56) {
    case 0x11: return (int64_t)LD64(locals + v * 8);
    case 1: return (int64_t)LD64(REGS + (int64_t)(int32_t)v * 8);
    case 2: {
        int32_t i = (int32_t)v;
        if (i < 0) return 0;
        uint64_t b = LD64(GVARS), e = LD64(GVARS + 8);
        return (uint64_t)i < (uint64_t)((int64_t)(e - b) >> 3) ? (int64_t)LD64(b + v * 8) : 0;
    }
    }
    return (int64_t)v;
}
/* where Operation::set_param writes, 0: leave it to the original */
static inline uint64_t dest(uint64_t p, uint64_t locals) {
    if ((int64_t)p < 0) return 0;
    int64_t i = (int32_t)p;
    switch (p >> 56) {
    case 0x11: return locals + i * 8;
    case 1: return REGS + i * 8;
    case 2: {
        uint64_t b = LD64(GVARS), e = LD64(GVARS + 8);
        return i >= 0 && i < (int64_t)(e - b) >> 3 ? b + i * 8 : 0;
    }
    }
    return 0;
}
static inline uint64_t agent(int64_t no) {
    uint64_t m = LD64(MISSION);
    int32_t i = (int32_t)no;
    if (!m || i < 0 || i >= (int32_t)LD32(m + 0xc)) return 0;
    uint64_t a = LD64(LD64(m + 0x28) + ((uint32_t)i >> 4) * 8) + ((uint32_t)i & 15) * AGENT_SIZE;
    return LD32(a + 8) ? a : 0;
}

#ifndef __SWITCH__
static int check = -1;
static uint64_t n_fast, n_slow, n_bad, n_op[4096], n_slow_op[4096];
static void report(void) {
    fprintf(stderr, "[ops] %llu fast, %llu original, %llu differences\n", (unsigned long long)n_fast, (unsigned long long)n_slow, (unsigned long long)n_bad);
    for (int k = 0; k < 12; k++) {
        int b = 0; for (int i = 1; i < 4096; i++) if (n_slow_op[i] > n_slow_op[b]) b = i;
        if (!n_slow_op[b]) break;
        fprintf(stderr, "[ops]   original: operation %d %llu times\n", b, (unsigned long long)n_slow_op[b]); n_slow_op[b] = 0;
    }
}
#endif

/* ---- "Formations AI" (motomataru's, in Prophesy of Pendor, The Last Days and others), team_field_melee_tactics, run for
 * each team every couple of seconds: for each man of the other teams the nearest foot soldier and horseman of its own, each
 * man against each other one: up to 0.65 million operations, the frame twice as long (the console's hitches once a second,
 * 12-25). The inner loop natively: recognised by its 44 operations (the locals' numbers may differ), done as a whole at
 * its first turn, and the interpreter is told that the loop is over. Everything it leaves behind is as the script leaves it:
 * the locals, the positions 1, 46, 47. The script does not change the agents meanwhile, so what is asked about them is
 * asked once per run of the script. */
#define NMELEE 44
enum { a_, b_, c_, d_, e_, f_, g_, h_, i_, j_, k_, l_, m_, n_, o_, T_, NVAR };
#define V(x) (-1000 - (x))
static const struct { uint32_t code; int n; int64_t p[3]; } melee[NMELEE] = {
    {12, 1, {V(a_)}}, {1702, 1, {V(a_)}}, {1704, 1, {V(a_)}}, {1770, 2, {V(b_), V(a_)}}, {31, 2, {V(b_), V(T_)}}, {545, 3, {V(a_), 15, 0}},
    {1772, 2, {V(c_), V(a_)}}, {4}, {31, 2, {V(c_), 0}}, {1710, 2, {1, V(a_)}}, {710, 3, {V(d_), 0, 1}},
    {4}, {32, 2, {V(e_), V(d_)}}, {2133, 2, {V(e_), V(d_)}}, {700, 2, {46, 0}}, {2133, 2, {V(f_), V(d_)}}, {2133, 2, {V(g_), V(o_)}}, {3},
    {4}, {31 | 1u << 31, 2, {V(h_), 2}}, {32, 2, {V(i_), V(d_)}}, {2133, 2, {V(i_), V(d_)}}, {700, 2, {47, 0}}, {2133, 2, {V(j_), V(d_)}}, {2133, 2, {V(k_), V(o_)}}, {3},
    {4}, {30 | 1u << 31, 2, {V(d_), 150}}, {2133, 2, {V(l_), 1}}, {3}, {4}, {30 | 1u << 31, 2, {V(d_), 350}}, {2133, 2, {V(m_), 1}}, {3},
    {5}, {31, 2, {V(c_), 2}}, {1710, 2, {1, V(a_)}}, {710, 3, {V(d_), 0, 1}}, {4}, {32, 2, {V(n_), V(d_)}}, {2133, 2, {V(n_), V(d_)}}, {3}, {3}, {3}};
/* The Last Days has an older version of it: agent_is_active instead of the slot 15 (running away) */
static const struct { uint32_t code; int n; int64_t p[3]; } melee_old[3] = {{1712, 1, {V(a_)}}, {1770, 2, {V(b_), V(a_)}}, {31, 2, {V(b_), V(T_)}}};
static struct { uint64_t block, ops; int at, old, var[NVAR]; } mel;      /* the loop found in the block that ran last */
static uint64_t mel_first;      /* its first operation (the 1702), 0: none */
static int mel_over;      /* that loop's turns are done: its next end of block ends it */
static int mel_ready;      /* the agents have been looked at in this run */
typedef struct { int32_t no, team, cls; float x, y, z; uint64_t pos; } mman;
static mman *mm; static int nmm, capmm, mm_last, mm_lastteam;
static int melee_find(uint64_t block) {      /* the loop's place in the block, -1 */
    int cnt = (int32_t)LD32(block + 8);
    uint64_t ops = LD64(block);
    for (int s2 = 0; (s2 >> 1) + NMELEE <= cnt; s2++) {
        int var[NVAR], i, s = s2 >> 1, old = s2 & 1;
        if (LD32(ops + (uint64_t)s * 0x98) != 12) continue;
        for (i = 0; i < NVAR; i++) var[i] = -1;
        for (i = 0; i < NMELEE; i++) {
            uint64_t o = ops + (uint64_t)(s + i) * 0x98;
            uint32_t code = melee[i].code; int n = melee[i].n; const int64_t *pp = melee[i].p;
            if (old && i >= 3 && i <= 5) { code = melee_old[i - 3].code; n = melee_old[i - 3].n; pp = melee_old[i - 3].p; }
            if (LD32(o) != code || (int32_t)LD32(o + 8) != n) break;
            int k;
            for (k = 0; k < n; k++) {
                int64_t w = pp[k], v = (int64_t)LD64(o + 0x10 + (uint64_t)k * 8);
                if (w > -1000) { if (v != w) break; continue; }
                int z = (int)(-1000 - w);
                if (v >> 56 != 0x11 || (v & 0xffffffffffffff) > 255) break;
                if (var[z] < 0) { for (int q = 0; q < NVAR; q++) if (var[q] == (int)(v & 0xff)) goto no; var[z] = (int)(v & 0xff); }
                else if (var[z] != (int)(v & 0xff)) break;
            }
            if (k < n) break;
        }
        if (i == NMELEE) { memcpy(mel.var, var, sizeof var); mel.old = old; return s; }
    no:;
    }
    return -1;
}
static void melee_enter(uint64_t block) {      /* a block starts to run */
    static struct { uint64_t block, ops; int at, old, var[NVAR]; } known[1024];
    if ((int32_t)LD32(block + 8) < NMELEE + 20) return;
    unsigned h = (unsigned)((block >> 4) * 2654435761u) >> 22;
    if (known[h].block != block || known[h].ops != LD64(block)) {
        known[h].block = block; known[h].ops = LD64(block);
        known[h].at = melee_find(block);
        memcpy(known[h].var, mel.var, sizeof mel.var); known[h].old = mel.old;
    }
    if (known[h].at < 0) return;
    mel.block = block; mel.at = known[h].at; mel.old = known[h].old; memcpy(mel.var, known[h].var, sizeof mel.var);
    mel_first = LD64(block) + (uint64_t)(mel.at + 1) * 0x98;
    mel_ready = mel_over = 0;
}
static int melee_look(uint64_t rsp) {
    uint64_t m = LD64(MISSION);
    int32_t count = m ? (int32_t)LD32(m + 8) : 0;
    if (count < 1 || count > (int32_t)LD32(m + 0xc)) return 0;
    if (count > capmm) { free(mm); mm = malloc((size_t)(capmm = count + 64) * sizeof *mm); if (!mm) { capmm = 0; return 0; } }
    nmm = 0; mm_last = -1; mm_lastteam = -1;
    for (int32_t i = 0; i < count; i++) {
        uint64_t a = agent(i);
        if (!a) continue;
        mm_last = i;
        if (LD32(a + 0x34) != 1 || LD32(a + 0x2c) != 0) continue;
        int32_t t = (int32_t)LD32(a + 0x980);
        if ((uint32_t)t >= 8) t = 7;
        mm_lastteam = t;
        uint64_t b = LD64(a + 0x108), e = LD64(a + 0xa38);
        if (!mel.old && (15 < (uint64_t)((int64_t)(LD64(a + 0x110) - b) >> 3) ? (int64_t)LD64(b + 15 * 8) : 0) != 0) continue;
        if (!e) return 0;
        mman *q = &mm[nmm++];
        q->no = i; q->team = t; q->cls = (int32_t)f_1096c50(a, rsp - 8);
        q->pos = e + 0x68; q->x = LDF(e + 0x98); q->y = LDF(e + 0x9c); q->z = LDF(e + 0xa0);
        if (!(fabsf(q->x) < 1e9f && fabsf(q->y) < 1e9f && fabsf(q->z) < 1e9f)) return 0;
    }
    return mm_last >= 0;
}
typedef struct { int64_t L[NVAR]; float p1[16], p46[16], p47[16]; } mstate;
static int melee_run(uint64_t locals, uint64_t rsp, mstate *s) {      /* all turns; s: what they leave */
#define VAR(x) (locals + (uint64_t)mel.var[x] * 8)
    if (mel_ready < 0 || (!mel_ready && (mel_ready = melee_look(rsp) ? 1 : -1) < 0)) return 0;
    for (int i = 0; i < NVAR; i++) s->L[i] = mel.var[i] < 0 ? 0 : (int64_t)LD64(VAR(i));
    float x = LDF(POSREGS + 0x30), y = LDF(POSREGS + 0x34), z = LDF(POSREGS + 0x38);
    if (!(fabsf(x) < 1e9f && fabsf(y) < 1e9f && fabsf(z) < 1e9f)) return 0;
    memcpy(s->p1, (void *)(uintptr_t)(POSREGS + 64), 64);
    memcpy(s->p46, (void *)(uintptr_t)(POSREGS + 46 * 64), 64);
    memcpy(s->p47, (void *)(uintptr_t)(POSREGS + 47 * 64), 64);
    int64_t *L = s->L, near = L[e_], near2 = L[i_], horse = L[n_];
    int foot = L[h_] != 2, hit = 0, hit2 = 0;
    const mman *lastq = NULL, *lastd = NULL;
    for (const mman *q = mm, *end = mm + nmm; q < end; q++) {
        if (q->team != L[T_]) continue;
        lastq = q;
        if (q->cls != 0 && q->cls != 2) continue;
        lastd = q;
        float dy = y - q->y, dx = x - q->x, dz = z - q->z;
        int64_t d = L[d_] = (int64_t)(sqrtf(dz * dz + (dy * dy + dx * dx)) * 100.0f);
        if (q->cls == 0) {
            if (near > d) { near = d; hit = 1; L[f_] = d; }
            if (foot && near2 > d) { near2 = d; hit2 = 1; L[j_] = d; }
            if (d < 150) L[l_] = 1;
            if (d < 350) L[m_] = 1;
        } else if (horse > d) horse = d;
    }
    L[e_] = near; L[i_] = near2; L[n_] = horse;
    L[a_] = mm_last;
    if (mm_lastteam >= 0) L[b_] = mm_lastteam;
    if (lastq) L[c_] = lastq->cls;
    if (hit) { L[g_] = L[o_]; memcpy(s->p46, (void *)(uintptr_t)POSREGS, 64); }
    if (hit2) { L[k_] = L[o_]; memcpy(s->p47, (void *)(uintptr_t)POSREGS, 64); }
    if (lastd) memcpy(s->p1, (void *)(uintptr_t)lastd->pos, 64);
    return 1;
}
#ifndef __SWITCH__
static mstate mwant; static int mwaiting; static uint64_t mel_loops, mel_bad;
static void melee_compare(uint64_t locals) {      /* check: the original's turns are over */
    mwaiting = 0;
    for (int i = 0; i < NVAR; i++) if ((int64_t)LD64(VAR(i)) != mwant.L[i] && mel_bad++ < 40)
        fprintf(stderr, "[ops] MELEE DIFFERENCE variable %d: %lld, original %lld\n", i, (long long)mwant.L[i], (long long)LD64(VAR(i)));
    if ((memcmp(mwant.p1, (void *)(uintptr_t)(POSREGS + 64), 64) || memcmp(mwant.p46, (void *)(uintptr_t)(POSREGS + 46 * 64), 64) ||
         memcmp(mwant.p47, (void *)(uintptr_t)(POSREGS + 47 * 64), 64)) && mel_bad++ < 40) fprintf(stderr, "[ops] MELEE DIFFERENCE in the positions\n");
    if (++mel_loops % 5000 == 0) fprintf(stderr, "[ops] formations: %llu loops of %d men, %llu differences\n", (unsigned long long)mel_loops, nmm, (unsigned long long)mel_bad);
}
#endif
/* the loop's first operation: 1 = all done, the operation is to fail */
static int melee_at(uint64_t locals, uint64_t rsp) {
    static mstate s;
    if (mel_over) return 0;
#ifndef __SWITCH__
    if (check < 0) check = getenv("WN_OPS_CHECK") ? 1 : getenv("WN_OPS_COUNT") ? 2 : 0, check ? atexit(report) : 0;
    if (check == 1) { if (!mwaiting && melee_run(locals, rsp, &mwant)) mwaiting = 1; return 0; }
#endif
    if (!melee_run(locals, rsp, &s)) return 0;
    for (int i = 0; i < NVAR; i++) ST64(VAR(i), s.L[i]);
    memcpy((void *)(uintptr_t)(POSREGS + 64), s.p1, 64);
    memcpy((void *)(uintptr_t)(POSREGS + 46 * 64), s.p46, 64);
    memcpy((void *)(uintptr_t)(POSREGS + 47 * 64), s.p47, 64);
    mel_over = 1;
    return 1;
}

/* ---- the nearest enemy: the loop "for each living man of an enemy team, the smallest distance", 10 operations, which
 * scripts run for each man in turn (Pendor's choice of the weapon every couple of seconds: 11 ms of the server's time
 * in one frame). As above: all turns at the first one, everything left as the script leaves it. The men are looked at
 * once per run of a block that does nothing which could move, kill or add one; else for each loop. */
enum { NA, NB, NT, ND, NM, NNV };
#define NNEAR 10
static const struct { uint32_t code; int n; int64_t p[3]; } nearp[NNEAR] = {      /* positions: any (-2000 the man's, -2001 from where) */
    {12, 1, {V(NA)}}, {1702, 1, {V(NA)}}, {1704, 1, {V(NA)}}, {1770, 2, {V(NB), V(NA)}}, {1788, 2, {V(NB), V(NT)}}, {1710, 2, {-2000, V(NA)}},
    {710, 3, {V(ND), -2000, -2001}}, {30 | 1u << 31, 2, {V(ND), V(NM)}}, {2133, 2, {V(NM), V(ND)}}, {3}};
typedef struct { int at, var[NNV], pp, pq, quiet; } nearf;
static nearf nr;
static uint64_t nr_first; static int nr_over, nr_ready;
typedef struct { int32_t team; float x, y, z; uint64_t pos; } nman;
static nman *nm; static int nnm, capnm, nm_last, nm_lastteam;
static int near_find(uint64_t block, nearf *f) {
    int cnt = (int32_t)LD32(block + 8);
    uint64_t ops = LD64(block);
    f->at = -1;
    for (int s = 0; s + NNEAR <= cnt && f->at < 0; s++) {
        int i, k;
        if (LD32(ops + (uint64_t)s * 0x98) != 12) continue;
        for (i = 0; i < NNV; i++) f->var[i] = -1;
        f->pp = f->pq = -1;
        for (i = 0; i < NNEAR; i++) {
            uint64_t o = ops + (uint64_t)(s + i) * 0x98;
            if (LD32(o) != nearp[i].code || (int32_t)LD32(o + 8) != nearp[i].n) break;
            for (k = 0; k < nearp[i].n; k++) {
                int64_t w = nearp[i].p[k], v = (int64_t)LD64(o + 0x10 + (uint64_t)k * 8);
                if (w <= -2000) {
                    int *q = w == -2000 ? &f->pp : &f->pq;
                    if (v < 0 || v > 0x7f || (*q >= 0 && *q != v)) break;
                    *q = (int)v; continue;
                }
                int z = (int)(-1000 - w), l = (int)(v & 0xff);
                if (v >> 56 != 0x11 || (v & 0xffffffffffffff) > 255) break;
                if (f->var[z] < 0) { int same = 0; for (int q = 0; q < NNV; q++) same |= f->var[q] == l; if (same) break; f->var[z] = l; }
                else if (f->var[z] != l) break;
            }
            if (k < nearp[i].n) break;
        }
        if (i == NNEAR && f->pp != f->pq) f->at = s;
    }
    if (f->at < 0) return 0;
    static const uint16_t quiet[] = {1, 3, 4, 5, 6, 7, 12, 23, 30, 31, 32, 33, 525, 545, 710, 727, 1570, 1689, 1702, 1704, 1707, 1710, 1712, 1714, 1718, 1726, 1747, 1770,
                                     1772, 1773, 1787, 1788, 1804, 2105, 2106, 2107, 2108, 2120, 2121, 2122, 2123, 2124, 2131, 2133, 2136, 2171, 2176};
    f->quiet = 1;      /* (a script or trigger run from inside it, 1 or 1747: near_enter then asks for a new look) */
    for (int i = 0; i < cnt && f->quiet; i++) {
        uint32_t op = LD32(ops + (uint64_t)i * 0x98) & 0xfffffff; int in = 0;
        for (unsigned k = 0; k < sizeof quiet / sizeof *quiet; k++) in |= quiet[k] == op;
        f->quiet = in;
    }
    return 1;
}
static void near_enter(uint64_t block) {
    static struct { uint64_t block, ops; nearf f; } known[1024];
    nr_ready = 0;
    if ((int32_t)LD32(block + 8) < NNEAR + 2) return;
    unsigned h = (unsigned)((block >> 4) * 2654435761u) >> 22;
    if (known[h].block != block || known[h].ops != LD64(block)) {
        known[h].block = block; known[h].ops = LD64(block);
        near_find(block, &known[h].f);
    }
    if (known[h].f.at < 0) return;
    nr = known[h].f; nr_over = 0;
    nr_first = LD64(block) + (uint64_t)(nr.at + 1) * 0x98;
}
static int near_look(void) {
    uint64_t m = LD64(MISSION);
    int32_t count = m ? (int32_t)LD32(m + 8) : 0;
    if (count < 1 || count > (int32_t)LD32(m + 0xc)) return 0;
    if (count > capnm) { free(nm); nm = malloc((size_t)(capnm = count + 64) * sizeof *nm); if (!nm) { capnm = 0; return 0; } }
    nnm = 0; nm_last = nm_lastteam = -1;
    for (int32_t i = 0; i < count; i++) {
        uint64_t a = agent(i), e;
        if (!a) continue;
        nm_last = i;
        if (LD32(a + 0x34) != 1 || LD32(a + 0x2c) != 0) continue;
        if (!(e = LD64(a + 0xa38))) return 0;
        nman *q = &nm[nnm++];
        q->team = (int32_t)LD32(a + 0x980);
        if ((uint32_t)q->team >= 8) q->team = 7;
        nm_lastteam = q->team;
        q->pos = e + 0x68; q->x = LDF(e + 0x98); q->y = LDF(e + 0x9c); q->z = LDF(e + 0xa0);
        if (!(fabsf(q->x) < 1e9f && fabsf(q->y) < 1e9f && fabsf(q->z) < 1e9f)) return 0;
    }
    return nm_last >= 0;
}
typedef struct { int64_t L[NNV]; float p[16]; } nstate;
static int near_run(uint64_t locals, nstate *s) {
#define NVARP(x) (locals + (uint64_t)nr.var[x] * 8)
    if (!nr_ready && !near_look()) return 0;
    nr_ready = nr.quiet;
    for (int i = 0; i < NNV; i++) s->L[i] = (int64_t)LD64(NVARP(i));
    int64_t t = s->L[NT], best = s->L[NM], d = s->L[ND];
    if ((uint64_t)t > 7) return 0;
    uint64_t from = POSREGS + (uint64_t)nr.pq * 64 + 0x30, m = LD64(MISSION), last = 0;
    float x = LDF(from), y = LDF(from + 4), z = LDF(from + 8);
    if (!(fabsf(x) < 1e9f && fabsf(y) < 1e9f && fabsf(z) < 1e9f)) return 0;
    int foe[8];
    for (uint64_t i = 0; i < 8; i++) foe[i] = LD32(m + ((uint64_t)t + i * 16 + 0x3190) * 4 + 0xc) >> 31;
    memcpy(s->p, (void *)(uintptr_t)(POSREGS + (uint64_t)nr.pp * 64), 64);
    for (const nman *q = nm, *end = nm + nnm; q < end; q++) {
        if (!foe[q->team]) continue;
        last = q->pos;
        float dy = q->y - y, dx = q->x - x, dz = q->z - z;
        d = (int64_t)(sqrtf(dz * dz + (dy * dy + dx * dx)) * 100.0f);
        if (d < best) best = d;
    }
    s->L[NA] = nm_last; if (nm_lastteam >= 0) s->L[NB] = nm_lastteam;
    s->L[ND] = d; s->L[NM] = best;
    if (last) memcpy(s->p, (void *)(uintptr_t)last, 64);
    return 1;
}
#ifndef __SWITCH__
static nstate nwant; static int nwaiting; static uint64_t nr_loops, nr_bad;
static void near_compare(uint64_t locals) {
    nwaiting = 0;
    for (int i = 0; i < NNV; i++) if ((int64_t)LD64(NVARP(i)) != nwant.L[i] && nr_bad++ < 40)
        fprintf(stderr, "[ops] NEAREST DIFFERENCE variable %d: %lld, original %lld\n", i, (long long)nwant.L[i], (long long)LD64(NVARP(i)));
    if (memcmp(nwant.p, (void *)(uintptr_t)(POSREGS + (uint64_t)nr.pp * 64), 64) && nr_bad++ < 40) fprintf(stderr, "[ops] NEAREST DIFFERENCE in the position\n");
    if (++nr_loops % 200 == 0) fprintf(stderr, "[ops] nearest enemy: %llu loops of %d men, %llu differences\n", (unsigned long long)nr_loops, nnm, (unsigned long long)nr_bad);
}
#endif
static int near_at(uint64_t locals) {
    static nstate s;
    if (nr_over) return 0;
#ifndef __SWITCH__
    if (check < 0) check = getenv("WN_OPS_CHECK") ? 1 : getenv("WN_OPS_COUNT") ? 2 : 0, check ? atexit(report) : 0;
    if (check == 1) { if (!nwaiting && near_run(locals, &nwant)) nwaiting = 1; return 0; }
#endif
    if (!near_run(locals, &s)) return 0;
    for (int i = 0; i < NNV; i++) ST64(NVARP(i), s.L[i]);
    memcpy((void *)(uintptr_t)(POSREGS + (uint64_t)nr.pp * 64), s.p, 64);
    nr_over = 1;
    return 1;
}

wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_102b050(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp) {
    uint32_t code = LD32(rdi), op = code & 0xfffffff;
    int32_t n = (int32_t)LD32(rdi + 8);
    int64_t p0, p1, v = 0;
    uint64_t a, d = 0;      /* d: where v goes; a condition: no d, its result in ok */
    int ok = 1, cond = 0;
#ifndef __SWITCH__
    { extern unsigned long wn_bp_ops; wn_bp_ops++; }
#endif
    if (LD32(OR_DONE)) goto original;
    if (__builtin_expect(rdi == mel_first || rdi == nr_first, 0) && (rdi == mel_first ? melee_at(rsi, rsp) : near_at(rsi))) {
        ST32(WARNINGS, 0); ST32(CUR_OP, code); ST32(rcx, 0);
        wn_ret_rax_rdx_xmm0_xmm1 r = {0};
        return r;
    }
    if (n < 1 || n > 3) goto original;
    switch (op) {
    case 30: case 31: case 32:                           /* ge, eq, gt */
        if (n != 2) goto original;
        p0 = eval(LD64(rdi + 0x10), rsi); p1 = eval(LD64(rdi + 0x18), rsi);
        ok = op == 30 ? p0 >= p1 : op == 31 ? p0 == p1 : p0 > p1; cond = 1;
        break;
    case 1702: case 1704:                                /* agent_is_alive, agent_is_human */
        if (!(a = agent(eval(LD64(rdi + 0x10), rsi)))) goto original;
        ok = op == 1702 ? LD32(a + 0x34) == 1 : LD32(a + 0x2c) == 0; cond = 1;
        break;
    case 1706: {                                         /* agent_is_ally: a friend of the player's agent */
        uint64_t m, pl;
        if (!(a = agent(eval(LD64(rdi + 0x10), rsi)))) goto original;
        m = LD64(MISSION);
        if (!(pl = agent((int32_t)LD32(m + 0xd0)))) goto original;
        ok = (int)(f_107fa60(pl, a, rsp - 8).rax & 0xff); cond = 1;
        break;
    }
    case 545: {                                          /* agent_slot_eq */
        if (n != 3 || !(a = agent(eval(LD64(rdi + 0x10), rsi)))) goto original;
        uint64_t s = (uint64_t)eval(LD64(rdi + 0x18), rsi), b = LD64(a + 0x108);
        if (s > 0xfffff) goto original;
        ok = eval(LD64(rdi + 0x20), rsi) == (s < (uint64_t)((int64_t)(LD64(a + 0x110) - b) >> 3) ? (int64_t)LD64(b + s * 8) : 0); cond = 1;
        break;
    }
    case 525: {                                          /* agent_get_slot */
        if (n != 3 || !(a = agent(eval(LD64(rdi + 0x18), rsi)))) goto original;
        uint64_t s = (uint64_t)eval(LD64(rdi + 0x20), rsi), b = LD64(a + 0x108);
        if (s > 0xfffff || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        v = s < (uint64_t)((int64_t)(LD64(a + 0x110) - b) >> 3) ? (int64_t)LD64(b + s * 8) : 0;
        break;
    }
    case 505: {                                          /* agent_set_slot */
        if (n != 3 || !(a = agent(eval(LD64(rdi + 0x10), rsi)))) goto original;
        uint64_t s = (uint64_t)eval(LD64(rdi + 0x18), rsi), b = LD64(a + 0x108);
        if (s >= (uint64_t)((int64_t)(LD64(a + 0x110) - b) >> 3) || s > 0xfffff) goto original;
        d = b + s * 8; v = eval(LD64(rdi + 0x20), rsi);
        break;
    }
    case 2133: case 2105: case 2106: case 2107:          /* assign, val_add, val_sub, val_mul */
        if (n != 2 || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        v = eval(LD64(rdi + 0x18), rsi);
        if (op != 2133) {
            uint64_t o = (uint64_t)eval(LD64(rdi + 0x10), rsi), w = (uint64_t)v;
            v = (int64_t)(op == 2105 ? o + w : op == 2106 ? o - w : o * w);
        }
        break;
    case 1718: case 1770:                                /* agent_get_troop_id, agent_get_team */
        if (n != 2 || !(a = agent(eval(LD64(rdi + 0x18), rsi))) || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        v = (int32_t)LD32(a + (op == 1718 ? 0x2d0 : 0x980));
        if (op == 1770 && (uint32_t)v >= 8) v = 7;
        break;
    case 1507: {                                         /* troop_is_hero */
        uint64_t g = LD64(GAME);
        p0 = eval(LD64(rdi + 0x10), rsi);
        if (p0 < 0 || p0 >= (int32_t)LD32(g + 0x141b0)) goto original;
        ok = LD64(LD64(g + 0x141a8) + (uint64_t)p0 * 0x1070 + 0x268) >> 4 & 1; cond = 1;
        break;
    }
    case 1720: {                                         /* store_agent_hit_points (percent) */
        if (n != 2 || !(a = agent(eval(LD64(rdi + 0x18), rsi))) || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        float f = 100.0f * LDF(a + 0x92a8) / LDF(a + 0x92a4);
        if (!(fabsf(f) < 1e9f)) goto original;
        v = (int64_t)f;
        break;
    }
    case 33:                                             /* is_between: low <= x < high */
        if (n != 3) goto original;
        p0 = eval(LD64(rdi + 0x10), rsi);
        ok = eval(LD64(rdi + 0x18), rsi) <= p0 && p0 < eval(LD64(rdi + 0x20), rsi); cond = 1;
        break;
    case 1707:                                           /* agent_is_non_player */
        if (!(a = agent(eval(LD64(rdi + 0x10), rsi)))) goto original;
        ok = LD32(a + 0x2a8) == 1; cond = 1;
        break;
    case 1712:                                           /* agent_is_active */
        if (!LD64(MISSION)) goto original;
        ok = agent(eval(LD64(rdi + 0x10), rsi)) != 0; cond = 1;
        break;
    case 1788: {                                         /* teams_are_enemies */
        uint64_t i = (uint64_t)eval(LD64(rdi + 0x10), rsi), j = n > 1 ? (uint64_t)eval(LD64(rdi + 0x18), rsi) : 0;
        if (n != 2 || i > 7 || j > 7 || !LD64(MISSION)) goto original;
        ok = LD32(LD64(MISSION) + (j + i * 16 + 0x3190) * 4 + 0xc) >> 31; cond = 1;
        break;
    }
    case 1714: case 1716:                                /* agent_get_horse, agent_get_party_id */
        if (n != 2 || !(a = agent(eval(LD64(rdi + 0x18), rsi))) || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        v = (int32_t)LD32(a + (op == 1714 ? 0x120 : 0x978));
        break;
    case 1772: case 1773:                                /* agent_get_class, agent_get_division */
        if (n != 2 || !(a = agent(eval(LD64(rdi + 0x18), rsi))) || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        v = (int32_t)(op == 1772 ? f_1096c50(a, rsp - 8) : f_1096ca0(a, rsp - 8));
        break;
    case 2171: {                                         /* store_character_level */
        uint64_t g = LD64(GAME);
        p0 = n == 2 ? eval(LD64(rdi + 0x18), rsi) : -1;
        if (p0 < 0 || p0 >= (int32_t)LD32(g + 0x141b0) || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        v = (int32_t)LD32(LD64(g + 0x141a8) + (uint64_t)p0 * 0x1070 + 0x2e8);
        break;
    }
    case 2120: case 2121: case 2122: {                   /* store_add, store_sub, store_mul */
        if (n != 3 || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        uint64_t o = (uint64_t)eval(LD64(rdi + 0x18), rsi), w = (uint64_t)eval(LD64(rdi + 0x20), rsi);
        v = (int64_t)(op == 2120 ? o + w : op == 2121 ? o - w : o * w);
        break;
    }
    case 710: {                                          /* get_distance_between_positions */
        if (n != 3) goto original;
        uint64_t i = (uint64_t)eval(LD64(rdi + 0x18), rsi), j = (uint64_t)eval(LD64(rdi + 0x20), rsi);
        if (i > 0x7f || j > 0x7f || !(d = dest(LD64(rdi + 0x10), rsi))) goto original;
        i = POSREGS + i * 64 + 0x30; j = POSREGS + j * 64 + 0x30;
        float y = LDF(i + 4) - LDF(j + 4), x = LDF(i) - LDF(j), z = LDF(i + 8) - LDF(j + 8);
        float f = sqrtf(z * z + (y * y + x * x)) * 100.0f;
        if (!(f < 1e18f)) goto original;
        v = (int64_t)f;
        break;
    }
    case 1710: {                                         /* agent_get_position */
        uint64_t i = (uint64_t)eval(LD64(rdi + 0x10), rsi), e;
        if (n != 2 || i > 0x7f || !(a = agent(eval(LD64(rdi + 0x18), rsi))) || !(e = LD64(a + 0xa38))) goto original;
#ifndef __SWITCH__
        if (check > 0) goto original;      /* a plain copy, nothing to compare */
#endif
        memcpy((void *)(uintptr_t)(POSREGS + i * 64), (const void *)(uintptr_t)(e + 0x68), 64);
        break;
    }
    default: goto original;
    }
    if (code >> 31) ok = cond ? !ok : 0;
#ifndef __SWITCH__
    if (__builtin_expect(check, 0)) {
        if (check < 0) { check = getenv("WN_OPS_CHECK") ? 1 : getenv("WN_OPS_COUNT") ? 2 : 0; if (check) atexit(report); }
        if (check) {
            __atomic_fetch_add(&n_fast, 1, __ATOMIC_RELAXED);
            if (n_fast % 3000000 == 0) report();
        }
        if (check == 1) {
            wn_ret_rax_rdx_xmm0_xmm1 r = __real_f_102b050(rdi, rsi, rdx, rcx, r8, rsp);
            int want = ok || (code & 0x40000000), or_done = ok && (code & 0x40000000);
            if ((int)(r.rax & 0xff) != want || (int)LD32(OR_DONE) != or_done || (d && (int64_t)LD64(d) != v) || LD32(rcx))
                if (n_bad++ < 40)
                    fprintf(stderr, "[ops] DIFFERENCE operation %u: result %d, original %d; or %d %d; value %lld, original %lld\n", code & 0xfffffff,
                            want, (int)(r.rax & 0xff), or_done, (int)LD32(OR_DONE), (long long)v, d ? (long long)LD64(d) : 0ll);
            return r;
        }
    }
#endif
    ST32(WARNINGS, 0);
    ST32(CUR_OP, code);
    if (d) ST64(d, v);
    if (ok && (code & 0x40000000)) ST32(OR_DONE, 1);
    ST32(rcx, 0);
    wn_ret_rax_rdx_xmm0_xmm1 r = {0};
    r.rax = ok || (code & 0x40000000);
    return r;
original:
#ifndef __SWITCH__
    if (check > 0) { n_slow++; n_slow_op[op & 4095]++; }
#endif
    if (op == 270) {      /* options_get_battle_size: within the launcher's limit (wn_native_battle.c) */
        extern void wn_battle_in(void), wn_battle_out(void);
        wn_battle_in();
        wn_ret_rax_rdx_xmm0_xmm1 r = __real_f_102b050(rdi, rsi, rdx, rcx, r8, rsp);
        wn_battle_out();
        return r;
    }
    return __real_f_102b050(rdi, rsi, rdx, rcx, r8, rsp);
}

/* ---- the courage scores script as a whole (called every 3 s in a battle): each human agent against each other one.
 * 500 agents: 250000 pairs of 20-40 operations. The same arithmetic on arrays made once; only for exactly this script
 * (a sum of every operation and parameter compared) and only if every agent is sound (then no operation of it can fail or warn), else the
 * original. One quirk of the script is kept: L6 is not set for a badly wounded man and keeps the last pair's value,
 * at the very start whatever is on the stack. */
#define NCOURAGE 186
#define COURAGE_SUM 0x4b135e31477a1ae5ull      /* of its operations and their parameters (is_courage) */
#define LOCALS 0xa58      /* run_aux's locals: below its caller's stack pointer */

wn_ret_rax_rdx_xmm0_xmm1 __real_f_1054aa0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t r9, uint64_t rsp);

static int is_courage(uint64_t block) {
    if ((int32_t)LD32(block + 8) != NCOURAGE || !LD8(block + 0xc)) return 0;
    uint64_t o = LD64(block), h = 0xcbf29ce484222325ull;
#define MIX(v) (h = (h ^ (uint64_t)(v)) * 0x100000001b3ull, h ^= h >> 29)
    for (int i = 0; i < NCOURAGE; i++, o += 0x98) {
        int32_t n = (int32_t)LD32(o + 8);
        if (n < 0 || n > 3) return 0;
        MIX(LD32(o)); MIX(n);
        for (int k = 0; k < n; k++) MIX(LD64(o + 0x10 + k * 8));
    }
#undef MIX
    return h == COURAGE_SUM;
}

typedef struct { int32_t no, troop; uint8_t in, ally, hero; int64_t s15, hp, s16; float x, y, z; uint64_t a, pos; } cagent;
typedef struct { int64_t L[11]; uint64_t pos0, pos1; int n; cagent *g; } cresult;

static int courage_run(uint64_t locals, cresult *r) {
    static __thread cagent *g; static __thread int cap;
    uint64_t m = LD64(MISSION), game = LD64(GAME);
    if (!m) return 0;
    int32_t count = (int32_t)LD32(m + 8), pno = (int32_t)LD32(m + 0xd0);
    uint64_t pl = agent(pno);
    if (!pl || count > (int32_t)LD32(m + 0xc)) return 0;
    if (count > cap) { free(g); g = malloc((size_t)(cap = count + 64) * sizeof *g); if (!g) { cap = 0; return 0; } }
    int n = 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t a = agent(i);
        if (!a) continue;
        cagent *c = &g[n++];
        c->no = i; c->a = a;
        c->in = LD32(a + 0x2c) == 0 && LD32(a + 0x34) == 1;      /* human, alive */
        if (!c->in) continue;
        uint64_t b = LD64(a + 0x108);
        if ((int64_t)(LD64(a + 0x110) - b) >> 3 < 17 || !(c->pos = LD64(a + 0xa38))) return 0;
        c->s15 = (int64_t)LD64(b + 15 * 8); c->s16 = (int64_t)LD64(b + 16 * 8);
        float f = 100.0f * LDF(a + 0x92a8) / LDF(a + 0x92a4);
        if (!(fabsf(f) < 1e9f)) return 0;
        c->hp = (int64_t)f;
        c->troop = (int32_t)LD32(a + 0x2d0);
        if (c->troop < 0 || c->troop >= (int32_t)LD32(game + 0x141b0)) return 0;
        c->hero = LD64(LD64(game + 0x141a8) + (uint64_t)c->troop * 0x1070 + 0x268) >> 4 & 1;
        c->ally = (f_107fa60(pl, a, locals - 0x1000).rax & 0xff) != 0;
        c->pos += 0x68;
        c->x = LDF(c->pos + 0x30); c->y = LDF(c->pos + 0x34); c->z = LDF(c->pos + 0x38);
        if (!(fabsf(c->x) < 1e9f && fabsf(c->y) < 1e9f && fabsf(c->z) < 1e9f)) return 0;
    }
    int64_t *L = r->L;
    for (int i = 0; i < 11; i++) L[i] = (int64_t)LD64(locals + i * 8);
    r->pos0 = r->pos1 = 0; r->n = n; r->g = g;
    L[0] = pno;
    for (int i = 0; i < n; i++) {
        cagent *A = &g[i];
        L[1] = A->no;
        if (!A->in || A->no == pno) continue;
        r->pos0 = A->pos;
        L[2] = A->ally;
        for (int j = 0; j < n; j++) {
            const cagent *B = &g[j];
            L[3] = B->no;
            if (!B->in || i == j) continue;
            L[4] = B->ally;
            if (A->ally != B->ally) continue;
            L[5] = B->s15;
            if (B->no == pno) L[6] = 6;
            else {
                L[7] = B->troop;
                if (B->hero) {
                    if (B->s15 != 1) {
                        int64_t h = L[8] = B->hp;
                        if (h == 100) L[6] = 6; else if (h >= 75) L[6] = 5; else if (h >= 60) L[6] = 4; else if (h >= 45) L[6] = 3;
                        else if (h >= 30) L[6] = 2; else if (h >= 15) L[6] = 1;
                    } else L[6] = 4;
                } else if (B->s15 != 1) {
                    int64_t h = L[8] = B->hp;
                    if (h == 100) L[6] = 4; else if (h >= 75) L[6] = 3; else if (h >= 50) L[6] = 2; else if (h >= 25) L[6] = 1;
                    if (B->ally) L[6]--;
                } else L[6] = 2;
            }
            if (L[5] != 1) {
                L[5] = A->s15;
                if (L[5] == 0) L[6] = 0;
            } else {
                L[5] = B->s15;
                L[6] = (int64_t)((uint64_t)L[6] * (L[5] == 0 ? -2ull : -1ull));
            }
            if (L[6] == 0) continue;
            r->pos1 = B->pos;
            float y = A->y - B->y, x = A->x - B->x, z = A->z - B->z;
            int64_t d = L[9] = (int64_t)(sqrtf(z * z + (y * y + x * x)) * 100.0f);
            int k;
            if (L[6] >= 0) k = d < 2000 ? 50 : d < 4000 ? 40 : d < 7000 ? 30 : d < 11000 ? 20 : d < 16000 ? 10 : 0;
            else k = d < 200 ? 15 : d < 400 ? 13 : d < 600 ? 11 : d < 800 ? 9 : d < 1200 ? 7 : d < 2400 ? 5 : d < 4800 ? 3 : d < 9600 ? 1 : 0;
            if (!k) continue;
            L[6] = (int64_t)((uint64_t)L[6] * (uint64_t)k);
            A->s16 = L[10] = (int64_t)((uint64_t)A->s16 + (uint64_t)L[6]);
        }
    }
    return 1;
}

#ifndef __SWITCH__
/* WN_BLOCK_PROF=1 (host): the time by statement block (scripts, triggers), every 60 s: which one makes the hitches */
#include <time.h>
static double bp_now(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static struct bp { uint64_t b; double sum, max; unsigned long n, ops; } bps[4096];
unsigned long wn_bp_ops;
#define bp_ops wn_bp_ops
static int bp_on = -1;
static void bp_report(void) {
    static double last; static struct timespec w; clock_gettime(CLOCK_MONOTONIC, &w);
    double t = w.tv_sec + w.tv_nsec / 1e9;
    if (!last) last = t;
    if (t - last < 60) return;
    last = t;
    for (int k = 0; k < 14; k++) {
        struct bp *m = bps;
        for (int i = 1; i < 4096; i++) if (bps[i].sum > m->sum) m = &bps[i];
        if (m->sum < 1) break;
        char l[400]; int o = 0, n = (int32_t)LD32(m->b + 8);
        for (int i = 0; i < n && i < 9; i++) o += snprintf(l + o, sizeof l - (size_t)o, " %llu", (unsigned long long)(LD32(LD64(m->b) + (uint64_t)i * 0x98)));
        fprintf(stderr, "[block] %8.1f ms, max %6.1f, %5lu runs, %9lu operations; %d statements:%s\n", m->sum, m->max, m->n, m->ops, n, l);
        m->sum = 0;
    }
    memset(bps, 0, sizeof bps);
}
#endif
static wn_ret_rax_rdx_xmm0_xmm1 run_aux(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t r9, uint64_t rsp);
wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_1054aa0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t r9, uint64_t rsp) {
#ifndef __SWITCH__
    if (bp_on < 0) bp_on = getenv("WN_BLOCK_PROF") != NULL;
    if (bp_on) {
        double t0 = bp_now(); unsigned long o0 = bp_ops;
        wn_ret_rax_rdx_xmm0_xmm1 q = run_aux(rdi, rsi, rdx, rcx, r8, r9, rsp);
        double d = bp_now() - t0;
        uint32_t h = (uint32_t)((rdi >> 3) * 2654435761u) >> 20;
        for (int k = 0; k < 4096; k++, h = (h + 1) & 4095) if (!bps[h].b || bps[h].b == rdi) { struct bp *b = &bps[h]; b->b = rdi; b->sum += d; if (d > b->max) b->max = d; b->n++; b->ops += bp_ops - o0; break; }
        bp_report();
        return q;
    }
#endif
    return run_aux(rdi, rsi, rdx, rcx, r8, r9, rsp);
}
static wn_ret_rax_rdx_xmm0_xmm1 run_aux(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t r9, uint64_t rsp) {
    cresult r;
    melee_enter(rdi);
    near_enter(rdi);
    if ((int32_t)LD32(rdi + 8) != NCOURAGE || !is_courage(rdi) || !courage_run(rsp - LOCALS, &r))
        return __real_f_1054aa0(rdi, rsi, rdx, rcx, r8, r9, rsp);
#ifndef __SWITCH__
    static int chk = -1; static uint64_t runs, bad;
    if (chk < 0) chk = getenv("WN_OPS_CHECK") != NULL;
    if (chk) {
        float p0[16], p1[16];
        if (r.pos0) memcpy(p0, (void *)(uintptr_t)r.pos0, 64);
        if (r.pos1) memcpy(p1, (void *)(uintptr_t)r.pos1, 64);
        uint64_t bad0 = bad; int in = 0;
        wn_ret_rax_rdx_xmm0_xmm1 q = __real_f_1054aa0(rdi, rsi, rdx, rcx, r8, r9, rsp);
        for (int i = 0; i < r.n; i++) if (r.g[i].in) {
            in++;
            int64_t o = (int64_t)LD64(LD64(r.g[i].a + 0x108) + 16 * 8);
            if (o != r.g[i].s16 && bad++ < 40) fprintf(stderr, "[ops] COURAGE DIFFERENCE agent %d: %lld, original %lld\n", r.g[i].no, (long long)r.g[i].s16, (long long)o);
        }
        for (int i = 0; i < 11; i++) {
            int64_t o = (int64_t)LD64(rsp - LOCALS + i * 8);
            if (o != r.L[i] && bad++ < 40) fprintf(stderr, "[ops] COURAGE DIFFERENCE L%d: %lld, original %lld\n", i, (long long)r.L[i], (long long)o);
        }
        if ((r.pos0 && memcmp(p0, (void *)(uintptr_t)POSREGS, 64)) || (r.pos1 && memcmp(p1, (void *)(uintptr_t)(POSREGS + 64), 64)) || (q.rax & 0xff) != 1)
            if (bad++ < 40) fprintf(stderr, "[ops] COURAGE DIFFERENCE in the position registers or the result\n");
        fprintf(stderr, "[ops] courage run %llu: %d fighters of %d agents, %llu differences\n", (unsigned long long)++runs, in, r.n, (unsigned long long)(bad - bad0));
        return q;
    }
#endif
    for (int i = 0; i < r.n; i++) if (r.g[i].in) ST64(LD64(r.g[i].a + 0x108) + 16 * 8, r.g[i].s16);
    for (int i = 0; i < 11; i++) ST64(rsp - LOCALS + i * 8, r.L[i]);
    if (r.pos0) memcpy((void *)(uintptr_t)POSREGS, (void *)(uintptr_t)r.pos0, 64);
    if (r.pos1) memcpy((void *)(uintptr_t)(POSREGS + 64), (void *)(uintptr_t)r.pos1, 64);
    ST32(WARNINGS, 0); ST32(OR_DONE, 0);
    wn_ret_rax_rdx_xmm0_xmm1 q = {0};
    q.rax = 1;
    return q;
}

/* Statement_block::do_end_try(locals, Try_stack &, int &pc) (0x102a820), at every try_end: the end of a try block, or
 * the next turn of the loop on top of the stack. Natively: try_begin and else_try (the entry goes), try_for_range and
 * try_for_agents without a place; the other loops by the original. */
wn_ret_rdx_xmm0_xmm1 __real_f_102a820(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t rsp);
wn_ret_rdx_xmm0_xmm1 __wrap_f_102a820(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t rsp) {
    int32_t cnt = (int32_t)LD32(rdx + 0x400), pc = (int32_t)LD32(rcx) + 1, idx = 0, more = 0;
    uint64_t d = 0;
    if (cnt < 1 || cnt > 0x7f) goto original;
    uint64_t e = rdx + (uint64_t)(cnt - 1) * 8;
    int32_t at = (int32_t)LD32(e), n;
    uint64_t op = LD64(rdi) + (uint64_t)(int64_t)at * 0x98;
    switch (LD32(op)) {
    case 4: case 5: break;
    case 6:
        idx = (int32_t)LD32(e + 4) + 1;
        more = idx < (int32_t)eval(LD64(op + 0x20), rsi);
        break;
    case 12: {
        if ((int32_t)LD32(op + 8) > 1) goto original;
        uint64_t m = LD64(MISSION), t = LD64(m + 0x28);
        n = (int32_t)LD32(m + 8);
        idx = (int32_t)LD32(e + 4) + 1;
        if (__builtin_expect(op + 0x98 == mel_first, 0) && mel_over) idx = n;      /* melee_at has done all turns */
        if (__builtin_expect(op + 0x98 == nr_first, 0) && nr_over) idx = n;
        while (idx < n && !LD32(LD64(t + ((uint32_t)idx >> 4) * 8) + ((uint32_t)idx & 15) * AGENT_SIZE + 8)) idx++;
        more = idx < n;
        if (__builtin_expect(op + 0x98 == nr_first, 0) && !more) {
            nr_over = 0;
#ifndef __SWITCH__
            if (nwaiting) near_compare(rsi);
#endif
        }
        if (__builtin_expect(op + 0x98 == mel_first, 0) && !more) {
            mel_over = 0;
#ifndef __SWITCH__
            if (mwaiting) melee_compare(rsi);
#endif
        }
        for (int k = 1; k <= 2 && idx + k < n; k++)      /* the agents are 37 KB apart: each one a cache miss */
            __builtin_prefetch((void *)(uintptr_t)(LD64(t + ((uint32_t)(idx + k) >> 4) * 8) + ((uint32_t)(idx + k) & 15) * AGENT_SIZE));
        break;
    }
    default: goto original;
    }
    if (more && !(d = dest(LD64(op + 0x10), rsi))) goto original;
#ifndef __SWITCH__
    if (__builtin_expect(check == 1, 0)) {
        static uint64_t runs, bad;
        wn_ret_rdx_xmm0_xmm1 r = __real_f_102a820(rdi, rsi, rdx, rcx, rsp);
        int loop = LD32(op) == 6 || LD32(op) == 12;
        if ((int32_t)LD32(rdx + 0x400) != (more ? cnt : cnt - 1) || (int32_t)LD32(rcx) != (more ? at + 1 : pc) ||
            (loop && (int32_t)LD32(e + 4) != idx) || (more && (int64_t)LD64(d) != idx))
            if (bad++ < 40) fprintf(stderr, "[ops] END_TRY DIFFERENCE op %u: turn %d more %d; count %d pc %d, original count %d pc %d index %d\n", LD32(op),
                                    idx, more, more ? cnt : cnt - 1, more ? at + 1 : pc, (int)LD32(rdx + 0x400), (int)LD32(rcx), (int)LD32(e + 4));
        if (++runs % 2000000 == 0) fprintf(stderr, "[ops] %llu ends of blocks, %llu differences\n", (unsigned long long)runs, (unsigned long long)bad);
        return r;
    }
#endif
    if (LD32(op) > 5) ST32(e + 4, idx);
    if (more) { ST64(d, (int64_t)idx); ST32(rcx, at + 1); }
    else { ST32(rdx + 0x400, cnt - 1); ST32(rcx, pc); }
    { wn_ret_rdx_xmm0_xmm1 r = {0}; return r; }
original:
    return __real_f_102a820(rdi, rsi, rdx, rcx, rsp);
}

int64_t wn_script_reg(int n) { return (int64_t)LD64(REGS + (uint64_t)n * 8); }      /* the tour's "reg" */

int wn_game_loaded(void) { return LD64(S(0x40fde28ull)) != 0; }      /* a campaign is there (the tour's loadsave, ops) */
