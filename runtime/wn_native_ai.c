/* Two checks of the AI that walk all agents of the battle, with the cheap question first. An agent is 37 KB; "is it a friend"
 * reads 4-5 cache lines of it, "how far, in which direction" two. The questions have no side effects, so their order does not
 * change the answer. On the console in a battle of 420 (profile of 12-25): 17% of the logic thread.
 *   Agent::test_agent (0x107fc40), used for every agent by the alarm checks (flags 0x25: 10 m, 0x26: 300 m): too far or dead -> no.
 *   Agent::ai_target_clear (0x1089060), "is a friend in the line of fire", at every aimed shot: its loop asks
 *   Agent::is_friend (0x107fa60) first; from inside that loop the answer is "no" for agents far from the line, which
 *   the loop would skip anyway (same arithmetic as the original's, with a margin).
 *   The alarm check itself (0x1080380: is an alarmed friend within 10 m, else is an enemy in sight) and
 *   Agent::enemies_sighted (0x107ff60): their loops over all agents here, the next agents fetched ahead.
 * WN_AI_CHECK=1 (host): both ways are run and compared. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "wn_decls.h"
#include "wn_rt.h"

#define MISSION   S(0x40f5b40ull)
#define AGENT(m, i) (LD64(LD64((m) + 0x28) + ((uint32_t)(i) >> 4) * 8) + ((uint32_t)(i) & 15) * 0x94c0ull)

wn_ret_rax_rdx __real_f_107fa60(uint64_t rdi, uint64_t rsi, uint64_t rsp);
uint64_t __real_f_107fc40(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t rsp, v4f xmm0);
wn_ret_rax_rdx_xmm0_xmm1 __real_f_1089060(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_rdx_xmm0 __real_f_10888a0(uint64_t rdi, uint64_t rsp);

static int check;
#ifndef __SWITCH__
static uint64_t n_far, n_line, n_kept, n_runs, n_bad;
static void report(void) { fprintf(stderr, "[ai] too far %llu, line of fire: %llu runs, %llu skipped, %llu asked; %llu differences\n", (unsigned long long)n_far,
                                   (unsigned long long)n_runs, (unsigned long long)n_line, (unsigned long long)n_kept, (unsigned long long)n_bad); }
__attribute__((constructor)) static void init(void) { check = getenv("WN_AI_CHECK") != NULL; if (check) atexit(report); }
#endif

static inline void ahead(uint64_t m, int32_t i, int32_t n) {      /* the lines with state and position of the agent 3 further on */
    if (i + 3 < n) { uint64_t a = AGENT(m, i + 3); __builtin_prefetch((void *)(uintptr_t)a); __builtin_prefetch((void *)(uintptr_t)(a + 0x40)); }
}

uint64_t __wrap_f_107fc40(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t rsp, v4f xmm0) {
    uint32_t fl = (uint32_t)rdx;
    if (fl == 0x25 || fl == 0x26) {      /* these two callers do not look at the distance (rcx) */
        uint64_t a = AGENT(LD64(MISSION), rsi);
        float y = LDF(a + 0x48) - LDF(rdi + 0x48), x = LDF(a + 0x44) - LDF(rdi + 0x44), z = LDF(a + 0x4c) - LDF(rdi + 0x4c), lim = xmm0[0];
        if (LD32(a + 0x34) != 1 || (lim >= 0.0f && sqrtf(y * y + x * x + z * z) > lim)) {
#ifndef __SWITCH__
            if (check) {
                n_far++;
                uint64_t r = __real_f_107fc40(rdi, rsi, rdx, rcx, rsp, xmm0);
                if ((r & 0xff) && n_bad++ < 20) fprintf(stderr, "[ai] DIFFERENCE test_agent %d flags %x\n", (int)rsi, fl);
                return r;
            }
#endif
            return 0;
        }
    }
    return __real_f_107fc40(rdi, rsi, rdx, rcx, rsp, xmm0);
}

/* the line of fire of the ai_target_clear that is running (logic thread only) */
static struct { uint64_t self; int32_t target; int on, ready, off; float speed, p, x, y, z; } line;

static float lead(float h, float len) {      /* how much the aim is raised for the arrow's fall */
    float q = len * 5.1f / line.p, t = h / (line.speed * line.speed);
    t = h > 0.0f ? t + q : t * 0.2f + q;
    if (0.0f > t) t = 0.0f;
    return !(1.0f < t) ? t : 1.0f;
}
/* direction and height difference from the shooter to an agent, as the original computes them */
static float dir(uint64_t s, uint64_t a, float *x, float *y, float *z) {
    float vz = LDF(a + 0x4c) - LDF(s + 0x4c), h = vz, vy = LDF(a + 0x48) - LDF(s + 0x48), vx = LDF(a + 0x44) - LDF(s + 0x44);
    if (LD8(s + 0x138)) h += 0.6f;
    if (LD8(a + 0x138)) h -= 0.6f;
    float len = sqrtf(vy * vy + vx * vx + vz * vz);
    if (len > 1e-10f) { float k = 1.0f / len; *x = vx * k; *y = vy * k; *z = vz * k; } else { *x = 0; *y = 1; *z = 0; }
    if (line.speed > 0.1f) *z += lead(h, len);
    return len;
}
wn_ret_rdx_xmm0 __wrap_f_10888a0(uint64_t rdi, uint64_t rsp) {      /* Agent::get_shoot_speed: may run a script, so once */
    wn_ret_rdx_xmm0 r = __real_f_10888a0(rdi, rsp);
    if (line.on && !line.ready && rdi == line.self && !line.off) {
        line.speed = r.xmm0[0];
        line.p = line.speed > 0.1f ? powf(line.speed, 1.95f) : 1.0f;
        float x, y, z;
        dir(rdi, AGENT(LD64(MISSION), line.target), &x, &y, &z);
        z *= 0.1f;
        float len = sqrtf(x * x + y * y + z * z);
        if (len > 1e-10f) { float k = 1.0f / len; line.x = x * k; line.y = y * k; line.z = z * k; } else { line.x = 0; line.y = 1; line.z = 0; }
        line.ready = 1;
    }
    return r;
}
wn_ret_rax_rdx __wrap_f_107fa60(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    if (__builtin_expect(line.ready, 0) && rdi == line.self) {
        float x, y, z;
        { uint64_t m = LD64(MISSION); ahead(m, (int32_t)LD32(rsi + 0xc), (int32_t)LD32(m + 8)); }
        int skip = LD32(rsi + 0x34) != 1;
        if (!skip) {
            dir(rdi, rsi, &x, &y, &z);
            skip = !(x * line.x + y * line.y + z * 0.1f * line.z > 0.199f);      /* the original: > 0.2, else the next agent */
        }
#ifndef __SWITCH__
        if (check) { if (skip) n_line++; else n_kept++; }
#endif
        if (skip) return (wn_ret_rax_rdx){0, 0};
    }
    return __real_f_107fa60(rdi, rsi, rsp);
}
wn_ret_rax_rdx_xmm0_xmm1 __wrap_f_1089060(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    line.self = rdi; line.target = (int32_t)rsi; line.ready = 0; line.on = 1; line.off = 0;
    wn_ret_rax_rdx_xmm0_xmm1 r = __real_f_1089060(rdi, rsi, rdx, rsp);
    line.on = line.ready = 0;
#ifndef __SWITCH__
    if (check) {
        int32_t who = (int32_t)LD32(rdx);
        wn_ret_rax_rdx_xmm0_xmm1 o = __real_f_1089060(rdi, rsi, rdx, rsp);
        n_runs++;
        if (((uint32_t)o.rax != (uint32_t)r.rax || (int32_t)LD32(rdx) != who) && n_bad++ < 20)
            fprintf(stderr, "[ai] DIFFERENCE line of fire: %d agent %d, original %d agent %d\n", (int)r.rax, who, (int)o.rax, (int)LD32(rdx));
        if (n_runs % 20000 == 0) report();
        return o;
    }
#endif
    return r;
}

/* alive, not a horse, not the agent itself nor its horse, within lim: what test_agent asks besides friendship */
static inline int near_man(uint64_t s, uint64_t a, float lim) {
    if (LD32(a + 0x34) != 1 || LD32(a + 0x2c) == 1 || LD32(a + 0xc) == LD32(s + 0xc) || LD32(a + 0xc) == LD32(s + 0x120)) return 0;
    float y = LDF(a + 0x48) - LDF(s + 0x48), x = LDF(a + 0x44) - LDF(s + 0x44), z = LDF(a + 0x4c) - LDF(s + 0x4c);
    return !(sqrtf(y * y + x * x + z * z) > lim);
}
/* a horse without a living rider belongs to no team: is_friend and is_enemy (0x107fa60, 0x107f4a0) both say no for everybody,
 * unless the horse has a list of relations of its own. So it can neither be alarmed by a friend nor see an enemy, and it asks
 * at every tick, all agents twice: the loose horses of a battle took 11% of the logic thread's time on the console (12-25). */
static int nobodys(uint64_t m, uint64_t s) {
    if (LD32(s + 0x2c) != 1) return 0;
    int32_t r = (int32_t)LD32(s + 0x124);
    if (r >= 0 && r < (int32_t)LD32(m + 0xc)) { uint64_t a = AGENT(m, r); if (LD32(a + 8) && LD32(a + 0x34) == 1) return 0; }
    return !LD8(s + 0x188) || LD64(s + 0x190) == LD64(s + 0x198);
}
uint64_t __real_f_107ff60(uint64_t rdi, uint64_t rsp);
uint64_t __wrap_f_107ff60(uint64_t rdi, uint64_t rsp) {      /* enemies_sighted */
    uint64_t m = LD64(MISSION), r = 0;
    for (int32_t i = nobodys(m, rdi) ? 0x7fffffff : 0; i < (int32_t)LD32(m + 8); i++) {
        ahead(m, i, (int32_t)LD32(m + 8));
        uint64_t a = AGENT(m, i);
        if (!LD32(a + 8) || !near_man(rdi, a, 300.0f)) continue;
        if (!(__real_f_107fc40(rdi, (uint32_t)i, 0x26, rsp - 0x40, rsp - 0x80, (v4f){300.0f}) & 0xff)) continue;
        if (f_107e670(rdi, (uint32_t)i, 0, rsp - 0x80).rax & 0xff) { r = 1; break; }
    }
#ifndef __SWITCH__
    if (check) {
        static uint64_t k, seen; k++; seen += r;
        uint64_t o = __real_f_107ff60(rdi, rsp) & 0xff;
        if (o != r && n_bad++ < 20) fprintf(stderr, "[ai] DIFFERENCE enemies_sighted: %d, original %d\n", (int)r, (int)o);
        if (k % 20000 == 0) fprintf(stderr, "[ai] enemies_sighted %llu, %llu yes\n", (unsigned long long)k, (unsigned long long)seen);
        return o;
    }
#endif
    return r;
}
void __real_f_1080380(uint64_t rdi, uint64_t rsp);
void __wrap_f_1080380(uint64_t rdi, uint64_t rsp) {      /* the alarm: +0xac8 bit 0, +0xac0 = 0 */
    uint64_t m = LD64(MISSION);
    int yes = 0;
#ifndef __SWITCH__
    uint64_t tb = 0; uint32_t tv = 0;      /* check: every third time a man within 12 m is alarmed for this call, whoever he is */
    static unsigned turn;
    if (check && ++turn % 3 == 0)
        for (int32_t i = 0; i < (int32_t)LD32(m + 8) && !tb; i++) { uint64_t a = AGENT(m, i); if (LD32(a + 8) && near_man(rdi, a, 12.0f)) { tb = a; tv = LD32(a + 0xac8); ST32(a + 0xac8, tv | 1); } }
#endif
    for (int32_t i = nobodys(m, rdi) ? 0x7fffffff : 0; i < (int32_t)LD32(m + 8) && !yes; i++) {
        ahead(m, i, (int32_t)LD32(m + 8));
        uint64_t a = AGENT(m, i);
        if (!LD32(a + 8) || !near_man(rdi, a, 10.0f) || !(LD32(a + 0xac8) & 1)) continue;
        yes = (__real_f_107fc40(rdi, (uint32_t)i, 0x25, rsp - 0x40, rsp - 0x80, (v4f){10.0f}) & 0xff) != 0;
    }
#ifndef __SWITCH__
    if (check) {
        static uint64_t k, alarmed;
        uint32_t f0 = LD32(rdi + 0xac8), c0 = LD32(rdi + 0xac0);
        if (!yes) yes = (__wrap_f_107ff60(rdi, rsp - 0x100) & 0xff) != 0;
        __real_f_1080380(rdi, rsp);
        if (tb) ST32(tb + 0xac8, tv);
        uint32_t wf = yes ? f0 | 1 : f0, wc = yes ? 0 : c0;
        if ((LD32(rdi + 0xac8) != wf || LD32(rdi + 0xac0) != wc) && n_bad++ < 20) fprintf(stderr, "[ai] DIFFERENCE alarm: %d, original %d\n", yes, (int)(LD32(rdi + 0xac8) & 1));
        alarmed += (uint64_t)yes;
        static int inner; static int32_t who;      /* asked for ordinary men too: in a field battle only loose horses ask */
        if (!inner) {
            inner = 1;
            for (int t = 0; t < 40; t++) {
                who = (who + 1) % ((int32_t)LD32(m + 8) + 1);
                uint64_t a = who < (int32_t)LD32(m + 8) ? AGENT(m, who) : 0;
                if (!a || !LD32(a + 8) || LD32(a + 0x34) != 1 || LD32(a + 0x2c)) continue;
                uint32_t x = LD32(a + 0xac8), y = LD32(a + 0xac0);
                ST32(a + 0xac8, x & ~1u);
                __wrap_f_1080380(a, rsp - 0x400);
                ST32(a + 0xac8, x); ST32(a + 0xac0, y);
                break;
            }
            inner = 0;
        }
        if (++k % 200 == 0) fprintf(stderr, "[ai] alarm checks %llu, %llu alarmed, %llu differences\n", (unsigned long long)k, (unsigned long long)alarmed, (unsigned long long)n_bad);
        return;
    }
#endif
    if (yes || (__wrap_f_107ff60(rdi, rsp - 0x100) & 0xff)) { ST32(rdi + 0xac8, LD32(rdi + 0xac8) | 1); ST32(rdi + 0xac0, 0); }
}
