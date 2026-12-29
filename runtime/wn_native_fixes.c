/* Bugs of the original engine that mods run into (found with Prophesy of Pendor; the original Linux game has them too).
 *
 * update_sun_flare_entity (0xfdd5e0): the render thread draws the sun flare from cur_mission->scene while the logic
 * thread may already have ended the mission and cleared the scene (a crash at scene + 0x140). Without a scene the
 * flare gets an all-zero frame: nothing is drawn.
 *
 * The other one, the bone matrix buffers allocated once for the first mesh's bone count, is fixed in the generated
 * code: GROW in lifter/emit.py. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_rt.h"

void __real_f_fdd5e0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
void __wrap_f_fdd5e0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    uint64_t mission = LD64(S(0x40f5b40ull));
    uint64_t scene = mission ? LD64(mission) : 0;
    if (!scene || !LD64(scene + 0x140)) { memset((void *)(uintptr_t)rsi, 0, 64); return; }
    __real_f_fdd5e0(rdi, rsi, rdx, rsp);
}

/* The render lock (rglCritical_section 0x20fd480: a counter that is -1 when free, a recursive mutex). The logic thread
 * holds it for its part of a frame, rglRenderer::render_all of the render thread for the drawing. Functions that load
 * or change textures (rglTexture::update, get_dynamic_image_texture, create_resources_from_stream, ...) do
 *     leave(); enter(the resource lock); enter();
 * and so assume that their thread holds it. When it does not, the leave has no effect but the enter does: the thread
 * holds the lock once too often without knowing. The next wait_directx_operations gives it back once, keeps it, and
 * waits for the render thread, which waits for the lock: the game stands still for ever, the counter at -1 (seen on the
 * host in a battle of 251 against 596, 2026-12-24; the original has the same code). wnx_pthread_mutex_unlock/lock
 * (runtime/nx/wn_nx_libc.c) skip such a leave and its enter; is_hold (0xeb9ce0, used only by wait_directx_operations)
 * says whether the calling thread holds the lock, not whether anyone does. */
extern void *wnx_owned_mutex __attribute__((weak));
extern int wnx_owned_fix __attribute__((weak));
extern int wnx_owned_by_me(void) __attribute__((weak));
uint64_t __real_f_eb9ce0(uint64_t rdi, uint64_t rsp);
uint64_t __wrap_f_eb9ce0(uint64_t rdi, uint64_t rsp) {
    if (!&wnx_owned_mutex || wnx_owned_mutex != (void *)(uintptr_t)(rdi + 8)) return __real_f_eb9ce0(rdi, rsp);
#ifndef __SWITCH__
    /* WN_HOLD_TEST=old|new (host): once, when the logic thread waits without the lock, what rglTexture::update does */
    static int test = -1;
    if (test < 0) { const char *t = getenv("WN_HOLD_TEST"); test = t != NULL; if (t && t[0] == 'o') wnx_owned_fix = 0; }
    if (test == 1 && !wnx_owned_by_me()) {
        test = 2;
        fprintf(stderr, "[hold] test: a leave and an enter without the lock, fix %d\n", wnx_owned_fix);
        f_eb9cb0(rdi, 1, 0, rsp - 8); f_eb9c70(rdi, 1, 0, rsp - 8);
    }
    if (!wnx_owned_fix) return __real_f_eb9ce0(rdi, rsp);
#endif
    return (uint64_t)wnx_owned_by_me();
}
void wn_fixes_init(void) {      /* wn_runtime_start, once the image has its place */
    if (&wnx_owned_mutex) wnx_owned_mutex = (void *)(uintptr_t)S(0x20fd488ull);
}
