/* the controls, for the launcher (wn_nx_setup.c) */
#pragma once
#include <stddef.h>
void ctl_init(void);
int ctl_layouts(char names[][128], int max);
const char *ctl_layout(void);
const char *ctl_layout_name(const char *l);
void ctl_set_layout(const char *l);
int ctl_mouse(void);
void ctl_set_mouse(int pct);
int ctl_cursor(void);             /* the cursor's speed in menus and on the map, percent */
void ctl_set_cursor(int pct);
const char *ctl_item_name(int item);
const char *ctl_item_action(int item, char *buf, size_t n);
int ctl_nacts(int item);
const char *ctl_act_name(int item, int i);
int ctl_act_current(int item);
void ctl_set_act(int item, int i);
int ctl_edited(void);
void ctl_combos_changed(void);
int ctl_combo_nacts(int btn);                  /* the actions a combo on btn can have */
const char *ctl_combo_act_name(int i);
const char *ctl_combo_act_bind(int i);
int ctl_combo_act_index(const char *act);      /* -1: not in the list */
const char *ctl_combo_act_text(const char *act, char *buf, size_t n);
void ctl_save(void);
extern int wnx_buttons_by_label;
int ctl_aa(void);
void ctl_set_aa(int v);
int ctl_tex_smooth(void);
void ctl_set_tex_smooth(int v);
int ctl_hd(void);                 /* HD textures (TexturesHD on the card) */
int ctl_show_fps(void);
void ctl_set_fps(int on);
int ctl_battle_limit(void);        /* soldiers on the field at most, 0 = no limit (wn_native_battle.c) */
void ctl_step_battle_limit(int d);
int ctl_hd_available(void);
void ctl_set_hd(int on);
void ctl_apply_hd(void);          /* before the game starts: the folder renamed to match */
/* the module (mod) to play: the folders of <game>/Modules with a module.ini, Native first */
int ctl_modules(void);
const char *ctl_module_name(int i);
int ctl_module(void);
void ctl_set_module(int i);
const char *ctl_module_arg(void);  /* the game's argument "-sm <module>", or NULL when only Native is there */
