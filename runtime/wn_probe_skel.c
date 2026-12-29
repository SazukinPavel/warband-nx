/* Probe (host, PROBE_SKEL=1): how many rglSkeleton::setup_frames_dynamic calls have the same inputs as the skeleton's
 * last call: the header and the channels (0xe0 bytes each at +0x70, count +0x78). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_rt.h"
wn_ret_xmm0_xmm1 __real_f_e1a930(uint64_t rdi, uint64_t rsp);
static uint64_t h(uint64_t x, const void *p, size_t n) { const uint64_t *q = p; for (size_t i = 0; i < n / 8; i++) x = (x ^ q[i]) * 0x9E3779B97F4A7C15ull, x ^= x >> 29; return x; }
#define T 65536
static struct { uint64_t skel, head, chan, chan2; } last[T];
static uint64_t n, same_chan, same_all, same_chan2, chans[8];
wn_ret_xmm0_xmm1 __wrap_f_e1a930(uint64_t rdi, uint64_t rsp) {
    int nc = (int)LD32(rdi + 0x78); uint64_t ch = LD64(rdi + 0x70);
    uint64_t c = h(1, (void *)ch, (size_t)(nc > 0 && nc < 16 ? nc : 0) * 0xe0), hd = h(1, (void *)rdi, 0x18);
    hd = h(hd, (void *)(rdi + 0x80), 0x1a0);
    wn_ret_xmm0_xmm1 r = __real_f_e1a930(rdi, rsp);
    uint64_t c2 = h(1, (void *)ch, (size_t)(nc > 0 && nc < 16 ? nc : 0) * 0xe0);
    unsigned i = (unsigned)((rdi >> 4) * 0x9E3779B1u) % T;
    uint64_t k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    if (nc >= 0 && nc < 8) chans[nc]++;
    if (last[i].skel == rdi) { same_chan += last[i].chan == c; same_chan2 += last[i].chan2 == c; same_all += (last[i].chan == c || last[i].chan2 == c) && last[i].head == hd; }
    last[i].skel = rdi; last[i].chan = c; last[i].chan2 = c2; last[i].head = hd;
    if (k % 100000 == 0) { fprintf(stderr, "[skel] %llu calls, same channels %.1f%% (after the call %.1f%%), header too %.1f%%; channels 1:%llu 2:%llu 3:%llu\n", (unsigned long long)k, 100. * same_chan / k, 100. * same_chan2 / k, 100. * same_all / k, (unsigned long long)chans[1], (unsigned long long)chans[2], (unsigned long long)chans[3]); }
    return r;
}
