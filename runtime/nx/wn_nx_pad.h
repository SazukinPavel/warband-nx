/* Steam Input layouts for the controller (wn_nx_pad.c) */
#pragma once
#include <stdint.h>

/* the controller as an Xbox one: A bottom, B right, X left, Y top */
enum { PB_A, PB_B, PB_X, PB_Y, PB_LB, PB_RB, PB_LT, PB_RT, PB_BACK, PB_START, PB_LS, PB_RS, PB_UP, PB_DOWN, PB_LEFT,
       PB_RIGHT, PB_CAPTURE, PB_N };
typedef struct { uint8_t b[PB_N]; float lx, ly, rx, ry; } pad_state;     /* sticks -1..1, y down */
typedef struct {
    void (*key)(int scancode, int down);
    void (*mbutton)(int button, int down);
    void (*wheel)(int notches);
    void (*mouse)(int dx, int dy);
    void (*keyboard)(void);
} pad_io;

int pad_load_text(const char *text, const char *what);     /* 1: loaded */
int pad_load_file(const char *path);
const char *pad_title(void);
extern const char *const pad_default_vdf;
void pad_frame(const pad_io *io, const pad_state *s, int menu, float dt, uint32_t now_ms);
void pad_release_all(void);
/* combos: hold a button (mod), press another (btn, or PB_CLICK: any mouse click) -> act: a Steam binding
 * ("key_press 1") instead of btn's own, or "hold <KEY>" (btn keeps its own action, the key is held with it) */
#define PB_CLICK PB_N
enum { PC_ALWAYS, PC_BATTLE, PC_MENUS };
int pad_combo_count(void);
int pad_combo_get(int i, int *mod, int *btn, int *when, const char **act);
int pad_combo_set(int i, int mod, int btn, int when, const char *act);     /* i == count: a new one; 0: not usable */
void pad_combo_del(int i);
void pad_combo_clear(void);
void pad_combo_defaults(void);     /* L + click = Ctrl + click (menus), L + d-pad = 1 2 3 4 (battle) */
int pad_combo_click(void);         /* before a mouse button goes down (wn_nx_input.c) */
const char *pad_btn_token(int pb);
int pad_btn_from_token(const char *t);

/* the setup screen: the buttons and sticks of the first action set */
enum { PAD_A, PAD_B, PAD_X, PAD_Y, PAD_UP, PAD_RIGHT, PAD_DOWN, PAD_LEFT, PAD_LB, PAD_RB, PAD_LT, PAD_RT, PAD_BACK,
       PAD_START, PAD_LS, PAD_RS, PAD_LSTICK, PAD_RSTICK, PAD_ITEMS };
const char *pad_item_binding(int item);
int pad_item_set(int item, const char *binding);
int pad_save(const char *path, const char *title);
extern float pad_mouse_scale, pad_cursor_scale, pad_screen_h;
