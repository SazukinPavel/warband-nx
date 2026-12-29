/* "Battle size limit" (launcher, Graphics; controls.txt battle=, 0 = none): the number of soldiers on the field at most.
 * A module gives the ends of the game's Battle Size slider (module.ini battle_size_min / _max; Prophesy of Pendor: 100 and
 * 530); the slider's place is rgl_config's battle_size, 0..1. Where the game works out how many soldiers a side gets
 * (Mission::setup_battle_scene, compute_normalized_count, add_reinforcements), where a script asks for the size
 * (options_get_battle_size) and where the options window writes the number, the slider is taken as at most the place
 * that means the limit. The setting itself (rgl_config.txt) stays as the player left it. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wn_decls.h"
#include "wn_rt.h"

static inline void STF(uint64_t a, float v) { memcpy((void *)(uintptr_t)a, &v, 4); }
#define SLIDER S(0x448fb24ull)
#define SIZE_MIN S(0x448fa2cull)
#define SIZE_MAX_ S(0x448fa30ull)

int ctl_battle_limit(void) __attribute__((weak));
static float now_, was_;
static int depth;
void wn_battle_in(void) {
    if (depth++) return;
    was_ = now_ = LDF(SLIDER);
    int lim = ctl_battle_limit ? ctl_battle_limit() : 0;
    int lo = (int32_t)LD32(SIZE_MIN), hi = (int32_t)LD32(SIZE_MAX_);
    if (lim <= 0 || hi <= lim || hi <= lo) return;
    float cap = lim <= lo ? 0.0f : (float)(lim - lo) / (float)(hi - lo);
    if (now_ <= cap) return;
    now_ = cap;
    STF(SLIDER, cap);
    static int told;
    if (told != lim) { told = lim; fprintf(stderr, "[wn] battle size: the slider means %d, limited to %d (the module's %d..%d)\n", lo + (int)((float)(hi - lo) * was_ + 0.5f), lim, lo, hi); }
}
void wn_battle_out(void) {
    if (--depth) return;
    if (LDF(SLIDER) == now_ && now_ != was_) STF(SLIDER, was_);      /* (not if a script has set a new size meanwhile) */
}

v4f __real_f_ffc750(uint64_t rdi, uint64_t rsp);
v4f __wrap_f_ffc750(uint64_t rdi, uint64_t rsp) {
    wn_battle_in(); v4f r = __real_f_ffc750(rdi, rsp); wn_battle_out(); return r;
}
uint64_t __real_f_105c580(uint64_t rdi, uint64_t rsi, uint64_t rsp);
uint64_t __wrap_f_105c580(uint64_t rdi, uint64_t rsi, uint64_t rsp) {
    wn_battle_in(); uint64_t r = __real_f_105c580(rdi, rsi, rsp); wn_battle_out(); return r;
}
wn_ret_xmm0_xmm1 __real_f_105c6f0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp);
wn_ret_xmm0_xmm1 __wrap_f_105c6f0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rsp) {
    wn_battle_in(); wn_ret_xmm0_xmm1 r = __real_f_105c6f0(rdi, rsi, rdx, rsp); wn_battle_out(); return r;
}
v4f __real_f_f03080(uint64_t rdi, uint64_t rsp);
v4f __wrap_f_f03080(uint64_t rdi, uint64_t rsp) {      /* Options_window::update_battle_size: the number beside the slider */
    wn_battle_in(); v4f r = __real_f_f03080(rdi, rsp); wn_battle_out(); return r;
}
