/* std::deque<int>: an empty one without its 512 bytes. Every scene of a module has 3 stacks of troops for each of its entry
 * points; Pendor's are 188 000 deques, nearly all empty for the whole game, and libstdc++ gives each a node of 512 bytes
 * at once: 100 MB. Here a new empty deque starts at the last element of its node, a state it also gets into by
 * itself after 127 pushes and pops: the next push fills that element and takes a normal node for the ones after it. So only
 * the last 4 bytes of the first node are ever touched, and the nodes' other parts overlap in one block. The game only
 * pushes and pops at the back and copies. Such a node's address lies in that block: operator delete (the game's calls,
 * WN_SYM__ZdlPv) knows it by that and keeps it for the next deque. */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include "wn_decls.h"
#include "wn_rt.h"

uint64_t __real_f_f2ccf0(uint64_t rdi, uint64_t rsi, uint64_t rsp);

#ifdef WN_LAZY_DEQUE
#define NODES (1u << 20)      /* at most; the block is made in parts of 64 K nodes */
#define PART (1u << 16)
#define NODE 512
static uint8_t *part[NODES / PART];
static int nparts;
static uint32_t used = PART;      /* of the last part */
static uint64_t spare;      /* freed ones, linked through their 4 bytes: index + 1 */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
void _ZdlPv(void *p);
void *_Znwm(size_t n);

static uint64_t node_of(uint32_t i) { return (uint64_t)(uintptr_t)part[i / PART] + (uint64_t)(i % PART) * 4; }
static uint64_t take(void) {
    uint64_t n = 0;
    pthread_mutex_lock(&mu);
    if (spare) {
        n = node_of((uint32_t)spare - 1);
        spare = LD32(n + NODE - 4);
    } else {
        if (used == PART && nparts < (int)(NODES / PART)) {
            uint8_t *b = malloc(PART * 4 + NODE);
            if (b) { part[nparts] = b; __atomic_store_n(&nparts, nparts + 1, __ATOMIC_RELEASE); used = 0; }
        }
        if (used < PART) n = node_of((uint32_t)(nparts - 1) * PART + used++);
    }
    pthread_mutex_unlock(&mu);
    return n;
}
void wnx_ZdlPv(void *p) {
    int n = __atomic_load_n(&nparts, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) {
        uint64_t o = (uint64_t)((uint8_t *)p - part[i]);
        if (__builtin_expect(o < PART * 4, 0)) {
            pthread_mutex_lock(&mu);
            ST32((uint64_t)(uintptr_t)p + NODE - 4, (uint32_t)spare);
            spare = (uint64_t)i * PART + o / 4 + 1;
            pthread_mutex_unlock(&mu);
            return;
        }
    }
    _ZdlPv(p);
}
#endif

uint64_t __wrap_f_f2ccf0(uint64_t rdi, uint64_t rsi, uint64_t rsp) {      /* _Deque_base<int>::_M_initialize_map(n) */
#ifdef WN_LAZY_DEQUE
    uint64_t node;
    if (!rsi && (node = take())) {
        uint64_t map = (uint64_t)(uintptr_t)_Znwm(64), slot = map + 3 * 8, end = node + NODE, cur = end - 4;
        ST64(slot, node);
        ST64(rdi, map); ST64(rdi + 8, 8);
        for (int k = 0; k < 2; k++) {      /* start and finish: cur, first, last, node */
            uint64_t it = rdi + 0x10 + (uint64_t)k * 0x20;
            ST64(it, cur); ST64(it + 8, node); ST64(it + 16, end); ST64(it + 24, slot);
        }
        return end;      /* (rax: nobody uses it) */
    }
#endif
    return __real_f_f2ccf0(rdi, rsi, rsp);
}
