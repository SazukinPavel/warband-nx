/* rglResource_manager::texture_loader_step (0xe39c10) without the queue locked while a file is read. The game's texture thread
 * held the lock of the queue (0x20fd560) over the reading and unpacking of up to 15 files; whoever wanted to add a texture
 * or ask whether all are there - the logic and the render thread, hundreds of times at the start of a battle - waited for all of
 * them (journal's stacks of the first seconds of a battle, 2026-12-29). Here the lock is held only while the queue is looked at or changed.
 *
 * What others may see stays as it was:
 *  - a task stays in the queue until it is in the list of read ones, so rgl_wait_for_all_textures still waits for it;
 *  - the game empties the queue when it unloads a module, resets or quits: it frees the bytes (task + 0xa0) of every task in it and
 *    forgets the tasks (without freeing them). The bytes being read are therefore put into the task only when it is done, under the lock
 *    and only if the task is still queued; otherwise they are freed here and the task is forgotten too;
 *  - as many at one step, and no more than 16 read ones waiting, as the original.
 * Without the texture thread (rgl_config + 0xb0 is 0) the render thread calls the original. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_rt.h"

#define THREADS   0x448fb50ull      /* rgl_config + 0xb0: locks in use, a texture thread */
#define LIMITED   0x448fa5cull      /* module_ini_options + 0x27c */
#define CS_QUEUE  0x20fd560ull
#define CS_READ   0x20fd520ull
#define RM_HURRY  0x744             /* > 0: that many steps without the limit (tableaus) */
#define RM_QUEUE  0x778             /* vectors of tasks: begin, end, capacity */
#define RM_READ   0x790
/* a task: u8 read, rglString path at 8, bytes at 0xa0, u32 size at 0xa8, the texture at 0xb0 */

WN_FN wn_ret_rdx __real_f_e39c10(uint64_t rdi, uint64_t rsp);
extern void *_Znam(size_t), *_Znwm(size_t);
extern void _ZdaPv(void *), _ZdlPv(void *);

static void lock(uint64_t cs, uint64_t rsp) { f_eb9c70(S(cs), 1, 0, rsp - 8); }
static void unlock(uint64_t cs, uint64_t rsp) { f_eb9cb0(S(cs), 1, 0, rsp - 8); }

static uint8_t *read_file(uint64_t path, uint32_t *size, uint64_t rsp) {
    *size = 0;
    FILE *f = (FILE *)(uintptr_t)f_ebc740(path, S(0x141b0beull) /* "rb" */, rsp - 8).rax;      /* fcaseopen */
    if (!f) {
        v4f z = {0};
        f_e68100(S(0x141b153ull), path, 0, 0, 0, 0, rsp - 8, 0, z, z, z, z, z, z, z, z);       /* rgl_warning, as the original */
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 ? _Znam((size_t)n + 1) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {     /* the original made a picture of whatever was in the memory */
        fprintf(stderr, "[wn] texture %s: %ld bytes not read\n", (const char *)(uintptr_t)path, n);
        _ZdaPv(b); b = NULL;
    }
    fclose(f);
    if (b) *size = (uint32_t)n;
    return b;
}
static void push(uint64_t v, uint64_t task) {      /* std::vector::push_back */
    uint64_t b = LD64(v), e = LD64(v + 8);
    if (e == LD64(v + 16)) {
        uint64_t n = (e - b) >> 3, cap = n ? 2 * n : 1, nb = (uint64_t)(uintptr_t)_Znwm(cap * 8);
        if (n) memcpy((void *)(uintptr_t)nb, (void *)(uintptr_t)b, n * 8);
        if (b) _ZdlPv((void *)(uintptr_t)b);
        ST64(v, nb); ST64(v + 16, nb + cap * 8);
        e = nb + n * 8;
    }
    ST64(e, task);
    ST64(v + 8, e + 8);
}

/* the texture thread, the queue locked once by the caller, who unlocks it afterwards */
WN_FN wn_ret_rdx __wrap_f_e39c10(uint64_t rm, uint64_t rsp) {
    if (!LD32(S(THREADS))) return __real_f_e39c10(rm, rsp);
    uint64_t q = rm + RM_QUEUE;
    int64_t n = (int64_t)(LD64(q + 8) - LD64(q)) >> 3;
    if (LD32(S(LIMITED)) && !LD32(rm + RM_HURRY)) {
        int32_t room = 16 - (int32_t)((LD64(rm + RM_READ + 8) - LD64(rm + RM_READ)) >> 3);
        if (room > 15) room = 15;
        if (room < 0) room = 0;
        if (n > room) n = room;
    } else if (n && (int32_t)LD32(rm + RM_HURRY) > 0) ST32(rm + RM_HURRY, LD32(rm + RM_HURRY) - 1);
    for (; n > 0 && LD64(q + 8) != LD64(q); n--) {
        uint64_t task = LD64(LD64(q + 8) - 8);      /* the newest first, as the original */
        ST8(task, 0);
        unlock(CS_QUEUE, rsp);
        uint32_t size;
        uint8_t *b = read_file(f_debb00(task + 8, rsp - 8).rax, &size, rsp);
        lock(CS_QUEUE, rsp);
        uint64_t p = LD64(q + 8), first = LD64(q);
        while (p > first && LD64(p - 8) != task) p -= 8;
        if (p <= first) { if (b) _ZdaPv(b); continue; }      /* the queue was emptied meanwhile */
        ST64(task + 0xa0, (uint64_t)(uintptr_t)b);
        ST32(task + 0xa8, size);
        ST8(task, b != NULL);
        lock(CS_READ, rsp);
        push(rm + RM_READ, task);
        unlock(CS_READ, rsp);
        memmove((void *)(uintptr_t)(p - 8), (void *)(uintptr_t)p, LD64(q + 8) - p);
        ST64(q + 8, LD64(q + 8) - 8);
    }
    return (wn_ret_rdx){0};
}
