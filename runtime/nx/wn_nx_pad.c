/* Controller layouts in Steam Input's format (the .vdf files of Steam controller configurations), for the
 * Switch, where the game gets only a keyboard and a mouse (it has no gamepad code). The Switch buttons stand for
 * an Xbox controller's (by position: A bottom, B right, X left, Y top; or by label), and a layout says what each
 * does, the way Steam Input does it for a game without controller support:
 *   groups: a mode (four_buttons, dpad, switches, trigger, joystick_mouse / absolute_mouse / mouse_joystick,
 *           joystick_camera) and the bindings of its inputs (button_a, dpad_north, edge, click, left_bumper, ...)
 *           per activator (Full_Press, Long_Press, Start_Press, Release_Press), with settings;
 *   presets (action sets): which group each source (button_diamond, dpad, joystick, right_joystick,
 *           left_trigger, right_trigger, switch) uses; "modeshift" groups replace a source's group while a
 *           mode_shift binding is held; controller_action CHANGE_PRESET n switches the preset.
 * Bindings: key_press <KEY>, mouse_button LEFT|RIGHT|MIDDLE, mouse_wheel SCROLL_UP|SCROLL_DOWN, mode_shift
 * <source> <group>, controller_action CHANGE_PRESET <n> | SHOW_KEYBOARD (the Switch keyboard).
 * Not done (logged once when a layout uses them): Double_Press, Chorded_Press, trackpads, gyro, radial menus.
 * Menus and battles: a preset named "Menu" (or "UI") is used while the game shows the mouse cursor, if the layout
 * has one; otherwise the same preset everywhere, as on Steam. */
#include <SDL2/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "wn_nx_pad.h"

/* ---------------------------------------------------------------- VDF (KeyValues text) */
typedef struct kv { char *k, *v; struct kv *child, *next; } kv;

static const char *skip(const char *p) {
    for (;;) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; continue; }
        return p;
    }
}
static char *token(const char **pp) {
    const char *p = skip(*pp);
    if (*p != '"') {
        if (!*p || *p == '{' || *p == '}') { *pp = p; return NULL; }
        const char *s = p;     /* unquoted word */
        while (*p && !isspace((unsigned char)*p) && *p != '{' && *p != '}' && *p != '"') p++;
        char *t = strndup(s, (size_t)(p - s));
        *pp = p;
        return t;
    }
    p++;
    char *t = malloc(strlen(p) + 1), *o = t;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) { p++; *o++ = *p == 'n' ? '\n' : *p; p++; continue; }
        *o++ = *p++;
    }
    *o = 0;
    *pp = *p ? p + 1 : p;
    return t;
}
static kv *parse_list(const char **pp) {
    kv *head = NULL, **tail = &head;
    for (;;) {
        const char *p = skip(*pp);
        if (!*p || *p == '}') { *pp = *p ? p + 1 : p; return head; }
        *pp = p;
        char *k = token(pp);
        if (!k) { (*pp)++; continue; }
        kv *n = calloc(1, sizeof *n);
        n->k = k;
        p = skip(*pp);
        if (*p == '{') { *pp = p + 1; n->child = parse_list(pp); }
        else n->v = token(pp);
        *tail = n; tail = &n->next;
    }
}
static void kv_free(kv *n) {
    while (n) { kv *x = n->next; kv_free(n->child); free(n->k); free(n->v); free(n); n = x; }
}
static kv *kv_get(kv *n, const char *k) {
    for (; n; n = n->next) if (!strcasecmp(n->k, k)) return n;
    return NULL;
}
static const char *kv_str(kv *n, const char *k) { kv *x = kv_get(n, k); return x && x->v ? x->v : NULL; }

/* ---------------------------------------------------------------- the layout */
enum { SRC_DIAMOND, SRC_DPAD, SRC_LSTICK, SRC_RSTICK, SRC_LTRIG, SRC_RTRIG, SRC_SWITCH, SRC_N };
static const char *const src_names[SRC_N] = {"button_diamond", "dpad", "joystick", "right_joystick", "left_trigger",
                                             "right_trigger", "switch"};
enum { M_NONE, M_BUTTONS, M_DPAD, M_SWITCHES, M_TRIGGER, M_MOUSE, M_CAMERA, M_OTHER };
static const char *const mode_names[] = {"", "four_buttons", "dpad", "switches", "trigger", "joystick_mouse", "joystick_camera", ""};
enum { B_NONE, B_KEY, B_MOUSE, B_WHEEL, B_SHIFT, B_PRESET, B_KEYBOARD };
typedef struct { uint8_t kind; int16_t a, b; char txt[64]; } binding;     /* txt: as written in the layout */
enum { AC_FULL, AC_LONG, AC_START, AC_RELEASE, AC_N };
#define MAXB 4
typedef struct { binding b[AC_N][MAXB]; uint8_t n[AC_N]; } input_binds;
/* inputs of a group, by slot: 0..3 north east south west (button_y b a x, dpad_*), 4 click, 5 edge (triggers),
 * 6.. switches (left_bumper right_bumper button_escape button_menu button_back_left button_back_right button_capture) */
enum { I_N, I_E, I_S, I_W, I_CLICK, I_EDGE, I_LB, I_RB, I_START, I_BACK, I_BACKL, I_BACKR, I_CAPTURE, I_NUM };
typedef struct {
    int id, mode;
    input_binds in[I_NUM];
    float sens, deadzone, curve;     /* mouse modes: sensitivity (Steam's %), dead zone 0..1, curve exponent */
} group;
#define MAXG 96
#define MAXP 8
typedef struct { char name[32]; int id; int16_t grp[SRC_N]; int16_t shift[SRC_N][8]; } preset;     /* group indexes */
static group groups[MAXG];
static int ngroups;
static preset presets[MAXP];
static int npresets;
static char layout_title[96];

static const struct { const char *name; int slot; } input_names[] = {
    {"button_y", I_N}, {"button_b", I_E}, {"button_a", I_S}, {"button_x", I_W},
    {"dpad_north", I_N}, {"dpad_east", I_E}, {"dpad_south", I_S}, {"dpad_west", I_W},
    {"click", I_CLICK}, {"edge", I_EDGE}, {"left_bumper", I_LB}, {"right_bumper", I_RB}, {"button_escape", I_START},
    {"button_menu", I_BACK}, {"button_back_left", I_BACKL}, {"button_back_right", I_BACKR}, {"button_capture", I_CAPTURE}};

static const struct { const char *steam; SDL_Scancode sc; } keys[] = {
    {"SPACE", SDL_SCANCODE_SPACE}, {"ESCAPE", SDL_SCANCODE_ESCAPE}, {"TAB", SDL_SCANCODE_TAB},
    {"RETURN", SDL_SCANCODE_RETURN}, {"ENTER", SDL_SCANCODE_RETURN}, {"BACKSPACE", SDL_SCANCODE_BACKSPACE},
    {"LEFT_SHIFT", SDL_SCANCODE_LSHIFT}, {"RIGHT_SHIFT", SDL_SCANCODE_RSHIFT}, {"LEFT_CONTROL", SDL_SCANCODE_LCTRL},
    {"RIGHT_CONTROL", SDL_SCANCODE_RCTRL}, {"LEFT_ALT", SDL_SCANCODE_LALT}, {"RIGHT_ALT", SDL_SCANCODE_RALT},
    {"UP_ARROW", SDL_SCANCODE_UP}, {"DOWN_ARROW", SDL_SCANCODE_DOWN}, {"LEFT_ARROW", SDL_SCANCODE_LEFT},
    {"RIGHT_ARROW", SDL_SCANCODE_RIGHT}, {"INSERT", SDL_SCANCODE_INSERT}, {"DELETE", SDL_SCANCODE_DELETE},
    {"HOME", SDL_SCANCODE_HOME}, {"END", SDL_SCANCODE_END}, {"PAGE_UP", SDL_SCANCODE_PAGEUP},
    {"PAGE_DOWN", SDL_SCANCODE_PAGEDOWN}, {"CAPSLOCK", SDL_SCANCODE_CAPSLOCK}, {"PERIOD", SDL_SCANCODE_PERIOD},
    {"COMMA", SDL_SCANCODE_COMMA}, {"DASH", SDL_SCANCODE_MINUS}, {"MINUS", SDL_SCANCODE_MINUS},
    {"EQUALS", SDL_SCANCODE_EQUALS}, {"SEMICOLON", SDL_SCANCODE_SEMICOLON}, {"SINGLE_QUOTE", SDL_SCANCODE_APOSTROPHE},
    {"FORWARD_SLASH", SDL_SCANCODE_SLASH}, {"BACK_SLASH", SDL_SCANCODE_BACKSLASH}, {"BACKTICK", SDL_SCANCODE_GRAVE},
    {"LEFT_BRACKET", SDL_SCANCODE_LEFTBRACKET}, {"RIGHT_BRACKET", SDL_SCANCODE_RIGHTBRACKET},
    {"KEYPAD_ENTER", SDL_SCANCODE_KP_ENTER}, {"KEYPAD_PLUS", SDL_SCANCODE_KP_PLUS}, {"KEYPAD_DASH", SDL_SCANCODE_KP_MINUS},
    {"KEYPAD_MINUS", SDL_SCANCODE_KP_MINUS}, {"KEYPAD_ASTERISK", SDL_SCANCODE_KP_MULTIPLY}};

static SDL_Scancode key_code(const char *k) {
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) if (!strcasecmp(keys[i].steam, k)) return keys[i].sc;
    if (strlen(k) == 1 && isalpha((unsigned char)*k)) return (SDL_Scancode)(SDL_SCANCODE_A + (toupper((unsigned char)*k) - 'A'));
    if (strlen(k) == 1 && isdigit((unsigned char)*k)) return *k == '0' ? SDL_SCANCODE_0 : (SDL_Scancode)(SDL_SCANCODE_1 + (*k - '1'));
    if ((k[0] == 'F' || k[0] == 'f') && atoi(k + 1) >= 1 && atoi(k + 1) <= 12) return (SDL_Scancode)(SDL_SCANCODE_F1 + atoi(k + 1) - 1);
    if (!strncasecmp(k, "KEYPAD_", 7) && isdigit((unsigned char)k[7])) return k[7] == '0' ? SDL_SCANCODE_KP_0 : (SDL_Scancode)(SDL_SCANCODE_KP_1 + (k[7] - '1'));
    return SDL_GetScancodeFromName(k);     /* SDL's own names ("Left Shift") too */
}

static int unsupported_logged;
static void unsupported(const char *what) {
    if (unsupported_logged++ < 12) fprintf(stderr, "[wn] controls: not supported, ignored: %s\n", what);
}

/* "key_press SPACE, Jump" -> binding; 0: nothing usable */
static int parse_bind(const char *s, binding *out) {
    char w1[32] = "", w2[32] = "", w3[32] = "";
    sscanf(s, "%31s %31[^ ,] %31[^ ,]", w1, w2, w3);
    memset(out, 0, sizeof *out);
    if (!strcmp(w1, "key_press")) {
        SDL_Scancode sc = key_code(w2);
        if (sc == SDL_SCANCODE_UNKNOWN) { unsupported(s); return 0; }
        *out = (binding){B_KEY, (int16_t)sc, 0, ""};
    } else if (!strcmp(w1, "mouse_button")) {
        int b = !strcasecmp(w2, "LEFT") ? SDL_BUTTON_LEFT : !strcasecmp(w2, "RIGHT") ? SDL_BUTTON_RIGHT :
                !strcasecmp(w2, "MIDDLE") ? SDL_BUTTON_MIDDLE : !strcasecmp(w2, "BUTTON_BACK") || !strcasecmp(w2, "X1") ? SDL_BUTTON_X1 :
                !strcasecmp(w2, "BUTTON_FORWARD") || !strcasecmp(w2, "X2") ? SDL_BUTTON_X2 : 0;
        if (!b) { unsupported(s); return 0; }
        *out = (binding){B_MOUSE, (int16_t)b, 0, ""};
    } else if (!strcmp(w1, "mouse_wheel")) {
        *out = (binding){B_WHEEL, (int16_t)(!strcasecmp(w2, "SCROLL_UP") ? 1 : -1), 0, ""};
    } else if (!strcmp(w1, "mode_shift")) {
        int s2 = -1;
        for (int i = 0; i < SRC_N; i++) if (!strcmp(w2, src_names[i])) s2 = i;
        if (s2 < 0) { unsupported(s); return 0; }
        *out = (binding){B_SHIFT, (int16_t)s2, (int16_t)atoi(w3), ""};     /* group id; index resolved later */
    } else if (!strcmp(w1, "controller_action")) {
        if (!strcasecmp(w2, "CHANGE_PRESET")) *out = (binding){B_PRESET, (int16_t)atoi(w3), 0, ""};
        else if (!strcasecmp(w2, "SHOW_KEYBOARD")) *out = (binding){B_KEYBOARD, 0, 0, ""};
        else { if (strcasecmp(w2, "SCREENSHOT")) unsupported(s); return 0; }
    } else { unsupported(s); return 0; }
    snprintf(out->txt, sizeof out->txt, "%s", s);
    return 1;
}

static int mode_of(const char *m) {
    if (!m || !strcmp(m, "disabled")) return M_NONE;
    if (!strcmp(m, "four_buttons")) return M_BUTTONS;
    if (!strcmp(m, "dpad")) return M_DPAD;
    if (!strcmp(m, "switches")) return M_SWITCHES;
    if (!strcmp(m, "trigger")) return M_TRIGGER;
    if (!strcmp(m, "joystick_mouse") || !strcmp(m, "absolute_mouse") || !strcmp(m, "mouse_joystick") ||
        !strcmp(m, "relative_mouse")) return M_MOUSE;
    if (!strcmp(m, "joystick_camera") || !strcmp(m, "flickstick")) return M_CAMERA;
    return M_OTHER;
}

static float setting(kv *settings, const char *k, float def) {
    const char *v = kv_str(settings, k);
    return v ? (float)atof(v) : def;
}

static void load_group(kv *g) {
    if (ngroups == MAXG) return;
    group *gr = &groups[ngroups];
    memset(gr, 0, sizeof *gr);
    gr->id = kv_str(g->child, "id") ? atoi(kv_str(g->child, "id")) : -1;
    const char *m = kv_str(g->child, "mode");
    gr->mode = mode_of(m);
    if (gr->mode == M_OTHER) { char t[64]; snprintf(t, sizeof t, "mode %s", m); unsupported(t); }
    kv *st = kv_get(g->child, "settings");
    st = st ? st->child : NULL;
    gr->sens = setting(st, "sensitivity", 100);
    gr->deadzone = setting(st, "deadzone_inner_radius", 3000) / 32767.0f;
    gr->curve = setting(st, "curve_exponent", 0);
    kv *ins = kv_get(g->child, "inputs");
    for (kv *in = ins ? ins->child : NULL; in; in = in->next) {
        int slot = -1;
        for (unsigned i = 0; i < sizeof input_names / sizeof input_names[0]; i++)
            if (!strcmp(in->k, input_names[i].name)) slot = input_names[i].slot;
        if (slot < 0) continue;
        kv *acts = kv_get(in->child, "activators");
        for (kv *a = acts ? acts->child : NULL; a; a = a->next) {
            int ac = !strcmp(a->k, "Full_Press") ? AC_FULL : !strcmp(a->k, "Long_Press") ? AC_LONG :
                     !strcmp(a->k, "Start_Press") ? AC_START : !strcmp(a->k, "Release_Press") ? AC_RELEASE : -1;
            if (ac < 0) { unsupported(a->k); continue; }
            kv *bs = kv_get(a->child, "bindings");
            for (kv *b = bs ? bs->child : NULL; b; b = b->next) {
                if (strcmp(b->k, "binding") || !b->v) continue;
                input_binds *ib = &gr->in[slot];
                if (ib->n[ac] < MAXB && parse_bind(b->v, &ib->b[ac][ib->n[ac]])) ib->n[ac]++;
            }
        }
    }
    ngroups++;
}

static int group_index(int id) {
    for (int i = 0; i < ngroups; i++) if (groups[i].id == id) return i;
    return -1;
}

static void load_preset(kv *p) {
    if (npresets == MAXP) return;
    preset *pr = &presets[npresets];
    memset(pr, 0, sizeof *pr);
    for (int s = 0; s < SRC_N; s++) { pr->grp[s] = -1; for (int k = 0; k < 8; k++) pr->shift[s][k] = -1; }
    snprintf(pr->name, sizeof pr->name, "%s", kv_str(p->child, "name") ? kv_str(p->child, "name") : "");
    pr->id = kv_str(p->child, "id") ? atoi(kv_str(p->child, "id")) : npresets;
    kv *gsb = kv_get(p->child, "group_source_bindings");
    for (kv *b = gsb ? gsb->child : NULL; b; b = b->next) {
        char src[32] = "", state[16] = "", extra[16] = "";
        if (!b->v || sscanf(b->v, "%31s %15s %15s", src, state, extra) < 2) continue;
        int s = -1;
        for (int i = 0; i < SRC_N; i++) if (!strcmp(src, src_names[i])) s = i;
        int gi = group_index(atoi(b->k));
        if (s < 0 || gi < 0) continue;
        if (!strcmp(extra, "modeshift")) {
            for (int k = 0; k < 8; k++) if (pr->shift[s][k] < 0) { pr->shift[s][k] = (int16_t)gi; break; }
        } else if (!strcmp(state, "active")) pr->grp[s] = (int16_t)gi;
    }
    npresets++;
}

int pad_load_text(const char *text, const char *what) {
    const char *p = text;
    kv *root = parse_list(&p);
    kv *cm = kv_get(root, "controller_mappings");
    if (!cm) { fprintf(stderr, "[wn] controls: %s is not a Steam controller configuration\n", what); kv_free(root); return 0; }
    ngroups = npresets = 0;
    unsupported_logged = 0;
    snprintf(layout_title, sizeof layout_title, "%s", kv_str(cm->child, "title") ? kv_str(cm->child, "title") : what);
    for (kv *n = cm->child; n; n = n->next) if (!strcmp(n->k, "group") && n->child) load_group(n);
    for (kv *n = cm->child; n; n = n->next) if (!strcmp(n->k, "preset") && n->child) load_preset(n);
    /* mode_shift bindings name a group id: make it an index */
    for (int g = 0; g < ngroups; g++)
        for (int i = 0; i < I_NUM; i++)
            for (int a = 0; a < AC_N; a++)
                for (int k = 0; k < groups[g].in[i].n[a]; k++) {
                    binding *b = &groups[g].in[i].b[a][k];
                    if (b->kind == B_SHIFT) b->b = (int16_t)group_index(b->b);
                }
    kv_free(root);
    fprintf(stderr, "[wn] controls: \"%s\" (%s): %d groups, %d action sets\n", layout_title, what, ngroups, npresets);
    return npresets > 0;
}

int pad_load_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *t = malloc((size_t)n + 1);
    t[fread(t, 1, (size_t)n, f)] = 0;
    fclose(f);
    int ok = pad_load_text(t, path);
    free(t);
    return ok;
}

const char *pad_title(void) { return layout_title; }

/* ---------------------------------------------------------------- running it */
float pad_mouse_scale = 1.0f;     /* the setup screen's mouse speed: the camera in battle */
float pad_cursor_scale = 1.0f;    /* the cursor's speed in menus and on the map */
float pad_screen_h = 720.0f;
typedef struct { uint8_t down; uint32_t t0; uint8_t long_fired; const input_binds *ib; int grp; } in_state;
static in_state ist[SRC_N][I_NUM];
static int cur_preset = -1, shift_on[SRC_N];
static const pad_io *io;
static float mx_acc, my_acc;

static void fire(const binding *b, int down) {
    switch (b->kind) {
    case B_KEY: io->key(b->a, down); break;
    case B_MOUSE: io->mbutton(b->a, down); break;
    case B_WHEEL: if (down) io->wheel(b->a); break;
    case B_SHIFT: shift_on[b->a] = down ? b->b + 1 : 0; break;
    case B_PRESET: if (down) for (int p = 0; p < npresets; p++) if (presets[p].id == b->a - 1) {     /* Steam numbers them from 1 */ cur_preset = p; break; } break;
    case B_KEYBOARD: if (down) io->keyboard(); break;
    }
}
static void fire_all(const input_binds *ib, int ac, int down) {
    for (int k = 0; k < ib->n[ac]; k++) fire(&ib->b[ac][k], down);
}
static void tap_all(const input_binds *ib, int ac) { fire_all(ib, ac, 1); fire_all(ib, ac, 0); }

/* one digital input of a source: press / hold / release with the activators */
static void input(int s, int slot, int down, const group *g, uint32_t now) {
    in_state *st = &ist[s][slot];
    if (down && !st->down) {
        st->down = 1; st->t0 = now; st->long_fired = 0;
        st->ib = g ? &g->in[slot] : NULL;
        if (!st->ib) return;
        fire_all(st->ib, AC_START, 1); fire_all(st->ib, AC_START, 0);
        if (!st->ib->n[AC_LONG]) fire_all(st->ib, AC_FULL, 1);     /* with a long press, the short one waits */
    } else if (down && st->ib && st->ib->n[AC_LONG] && !st->long_fired && now - st->t0 >= 400) {
        st->long_fired = 1;
        fire_all(st->ib, AC_LONG, 1);
    } else if (!down && st->down) {
        st->down = 0;
        if (!st->ib) return;
        if (st->ib->n[AC_LONG]) {
            if (st->long_fired) fire_all(st->ib, AC_LONG, 0);
            else tap_all(st->ib, AC_FULL);
        } else fire_all(st->ib, AC_FULL, 0);
        tap_all(st->ib, AC_RELEASE);
        st->ib = NULL;
    }
}

/* Combos (the launcher's Controls > COMBOS, controls.txt combo=): hold one button (the modifier), press another,
 * and that does the combo's action instead of the second button's own; "hold <KEY>" instead keeps the second
 * button's own action and holds the key with it (Ctrl + click). The pseudo button PB_CLICK is any mouse click
 * (a trigger, the touch screen). A combo works always, only in battle, or only in menus (the cursor shown). The
 * modifier's own binding fires when it is let go, and only if nothing else was pressed while it was held; a button
 * whose binding is a mode shift is not taken as a modifier. */
typedef struct { uint8_t mod, btn, when, on; char act[64]; binding b; int hold; } combo;
#define MAXC 24
static combo combos[MAXC];
static int ncombos, c_menu;
static uint8_t m_held[PB_N], m_used[PB_N], c_prev[PB_N];
static const struct { int src, slot; } pb_in[PB_N] = {
    [PB_A] = {SRC_DIAMOND, I_S}, [PB_B] = {SRC_DIAMOND, I_E}, [PB_X] = {SRC_DIAMOND, I_W}, [PB_Y] = {SRC_DIAMOND, I_N},
    [PB_LB] = {SRC_SWITCH, I_LB}, [PB_RB] = {SRC_SWITCH, I_RB}, [PB_LT] = {SRC_LTRIG, I_EDGE}, [PB_RT] = {SRC_RTRIG, I_EDGE},
    [PB_BACK] = {SRC_SWITCH, I_BACK}, [PB_START] = {SRC_SWITCH, I_START}, [PB_LS] = {SRC_LSTICK, I_CLICK},
    [PB_RS] = {SRC_RSTICK, I_CLICK}, [PB_UP] = {SRC_DPAD, I_N}, [PB_DOWN] = {SRC_DPAD, I_S}, [PB_LEFT] = {SRC_DPAD, I_W},
    [PB_RIGHT] = {SRC_DPAD, I_E}, [PB_CAPTURE] = {SRC_SWITCH, I_CAPTURE}};
static const char *const pb_tok[PB_N + 1] = {"a", "b", "x", "y", "l", "r", "zl", "zr", "minus", "plus", "ls", "rs", "up", "down",
                                             "left", "right", "capture", "click"};
const char *pad_btn_token(int pb) { return pb >= 0 && pb <= PB_N ? pb_tok[pb] : ""; }
int pad_btn_from_token(const char *t) {
    for (int i = 0; i <= PB_N; i++) if (!strcasecmp(t, pb_tok[i])) return i;
    return -1;
}
static int c_applies(const combo *c, int menu) { return c->when == PC_ALWAYS || (c->when == PC_BATTLE) == !menu; }
static int c_parse(combo *c) {
    memset(&c->b, 0, sizeof c->b);
    c->hold = 0;
    if (!strncmp(c->act, "hold ", 5)) {
        char k[64];
        snprintf(k, sizeof k, "key_press %s", c->act + 5);
        if (!parse_bind(k, &c->b) || c->b.kind != B_KEY) return 0;
        c->hold = c->b.a;
        return 1;
    }
    if (c->btn == PB_CLICK) return 0;     /* a click can only add a held key */
    return !*c->act || parse_bind(c->act, &c->b);
}
static void c_off(combo *c) {
    if (!c->on) return;
    c->on = 0;
    if (!io) return;
    if (c->hold) io->key(c->hold, 0);
    else if (c->b.kind) fire(&c->b, 0);
}
int pad_combo_count(void) { return ncombos; }
int pad_combo_get(int i, int *mod, int *btn, int *when, const char **act) {
    if (i < 0 || i >= ncombos) return 0;
    *mod = combos[i].mod; *btn = combos[i].btn; *when = combos[i].when; *act = combos[i].act;
    return 1;
}
int pad_combo_set(int i, int mod, int btn, int when, const char *act) {
    if (i < 0 || i > ncombos || i >= MAXC || mod < 0 || mod >= PB_N || btn < 0 || btn > PB_N || mod == btn) return 0;
    combo c = {(uint8_t)mod, (uint8_t)btn, (uint8_t)when, 0, "", {0}, 0};
    snprintf(c.act, sizeof c.act, "%s", act);
    if (!c_parse(&c)) return 0;
    if (i < ncombos) c_off(&combos[i]);
    combos[i] = c;
    if (i == ncombos) ncombos++;
    return 1;
}
void pad_combo_del(int i) {
    if (i < 0 || i >= ncombos) return;
    c_off(&combos[i]);
    memmove(&combos[i], &combos[i + 1], (size_t)(ncombos - i - 1) * sizeof combos[0]);
    ncombos--;
}
void pad_combo_clear(void) { while (ncombos) pad_combo_del(ncombos - 1); }
void pad_combo_defaults(void) {
    pad_combo_clear();
    pad_combo_set(0, PB_LB, PB_CLICK, PC_MENUS, "hold LEFT_CONTROL");
    pad_combo_set(1, PB_LB, PB_UP, PC_BATTLE, "key_press 1");
    pad_combo_set(2, PB_LB, PB_RIGHT, PC_BATTLE, "key_press 2");
    pad_combo_set(3, PB_LB, PB_DOWN, PC_BATTLE, "key_press 3");
    pad_combo_set(4, PB_LB, PB_LEFT, PC_BATTLE, "key_press 4");
}
/* wn_nx_input.c, before a mouse button goes down (from any source): 1 = hold Ctrl for it -> now: the held key
 * of a click combo is pressed here (released with the modifier); returns 0 */
int pad_combo_click(void) {
    for (int i = 0; i < ncombos; i++) {
        combo *c = &combos[i];
        if (c->btn != PB_CLICK || !m_held[c->mod] || !c_applies(c, c_menu)) continue;
        m_used[c->mod] = 1;
        if (!c->on && io) { c->on = 1; io->key(c->hold, 1); }
    }
    return 0;
}

void pad_release_all(void) {
    for (int s = 0; s < SRC_N; s++)
        for (int i = 0; i < I_NUM; i++) if (ist[s][i].down) input(s, i, 0, NULL, 0);
    memset(shift_on, 0, sizeof shift_on);
    for (int i = 0; i < ncombos; i++) c_off(&combos[i]);
    for (int m = 0; m < PB_N; m++) m_used[m] = 1;     /* a modifier still held: no tap of its binding when let go */
}

static int pick_preset(int menu) {
    if (menu)
        for (int p = 0; p < npresets; p++)
            if (!strcasecmp(presets[p].name, "Menu") || !strcasecmp(presets[p].name, "UI") || !strcasecmp(presets[p].name, "Menus")) return p;
    for (int p = 0; p < npresets; p++)
        if (strcasecmp(presets[p].name, "Menu") && strcasecmp(presets[p].name, "UI") && strcasecmp(presets[p].name, "Menus")) return p;
    return 0;
}

static float curve(float v, const group *g) {      /* dead zone, then |v|^(1 + curve) */
    float a = v < 0 ? -v : v;
    if (a <= g->deadzone) return 0;
    a = (a - g->deadzone) / (1 - g->deadzone);
    if (a > 1) a = 1;
    float e = 2.0f + g->curve * 0.5f;     /* Steam's default joystick mouse feels close to a square curve */
    float r = a;
    for (int i = 1; i < (int)e; i++) r *= a;
    return v < 0 ? -r : r;
}

/* The cursor in menus and on the map. The stick as a mouse was made for the camera: each axis had a dead zone and a curve
 * of its own (slanting moves bent towards the axes), a stick resting a little off its centre kept the cursor creeping,
 * the raw readings shook it, and full speed crossed the screen in under a second. Here: one dead zone around the
 * centre, wider to begin a move than to keep it; the readings smoothed over ~35 ms, stopping at once on letting go;
 * a light push is slow, the direction is kept, and full speed is reached after a third of a second. */
typedef struct { float x, y, held; int on; } cursor_st;
static void cursor_step(cursor_st *c, float x, float y, float dt, float *dx, float *dy) {
    float m = sqrtf(x * x + y * y);
    *dx = *dy = 0;
    if (m < (c->on ? 0.18f : 0.22f)) { memset(c, 0, sizeof *c); return; }
    float a = 1.0f - expf(-dt / 0.035f);
    if (!c->on) { c->on = 1; c->x = x; c->y = y; }
    c->x += (x - c->x) * a; c->y += (y - c->y) * a;
    m = sqrtf(c->x * c->x + c->y * c->y);
    if (m < 0.001f) return;
    float t = (m - 0.16f) / 0.82f;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    c->held = t > 0.7f ? c->held + dt : 0;
    float f = 0.15f * t + 0.85f * powf(t, 1.9f), cap = 0.6f + (c->held > 0.35f ? 0.4f : c->held / 0.35f * 0.4f);
    float v = (f < cap ? f : cap) * 800.0f * (pad_screen_h / 720.0f) * pad_cursor_scale;
    *dx = c->x / m * v * dt; *dy = c->y / m * v * dt;
}

int pad_cursor_move(float x, float y, float dt, float *dx, float *dy) { static cursor_st c; cursor_step(&c, x, y, dt, dx, dy); return c.on; }

void pad_frame(const pad_io *out, const pad_state *ps, int menu, float dt, uint32_t now) {
    io = out;
    static int last_menu = -1;
    if (menu != last_menu) {     /* menus <-> battle: the layout's menu set, if it has one; nothing stays held */
        int p = pick_preset(menu);
        if (last_menu < 0 || p != cur_preset) { pad_release_all(); cur_preset = p; }
        last_menu = menu;
    }
    if (cur_preset < 0 || cur_preset >= npresets) return;
    const preset *pr = &presets[cur_preset];
    uint8_t eb[PB_N];     /* the buttons as the layout sees them: modifiers and combo buttons taken out */
    memcpy(eb, ps->b, sizeof eb);
    c_menu = menu;
    {   /* combos */
        uint8_t is_mod[PB_N] = {0};
        for (int i = 0; i < ncombos; i++) if (c_applies(&combos[i], menu)) is_mod[combos[i].mod] = 1;
        for (int m = 0; m < PB_N; m++) {
            if (is_mod[m]) {     /* not a button that shifts a mode */
                int gi = shift_on[pb_in[m].src] ? shift_on[pb_in[m].src] - 1 : pr->grp[pb_in[m].src];
                const input_binds *ib = gi >= 0 ? &groups[gi].in[pb_in[m].slot] : NULL;
                for (int a = 0; ib && a < AC_N; a++)
                    for (int k = 0; k < ib->n[a]; k++) if (ib->b[a][k].kind == B_SHIFT) is_mod[m] = 0;
            }
            if (!is_mod[m]) {
                if (m_held[m]) { m_held[m] = 0; for (int i = 0; i < ncombos; i++) if (combos[i].mod == m && combos[i].btn == PB_CLICK) c_off(&combos[i]); }
                continue;
            }
            if (ps->b[m] && !m_held[m]) {
                if (c_prev[m]) continue;     /* down from before it became a modifier: its own binding */
                m_held[m] = 1; m_used[m] = 0;
            }
            if (!m_held[m]) continue;
            if (ps->b[m]) {
                eb[m] = 0;
                for (int i = 0; i < PB_N; i++) if (i != m && ps->b[i] && !c_prev[i]) m_used[m] = 1;
            } else {
                m_held[m] = 0;
                for (int i = 0; i < ncombos; i++) if (combos[i].mod == m && combos[i].btn == PB_CLICK) c_off(&combos[i]);
                if (!m_used[m]) eb[m] = 1;     /* a tap of its own binding: down now, up next frame */
            }
        }
        for (int i = 0; i < ncombos; i++) {
            combo *c = &combos[i];
            if (c->btn == PB_CLICK) continue;
            int b = c->btn;
            if (!c->on && ps->b[b] && !c_prev[b] && m_held[c->mod] && c_applies(c, menu)) {
                c->on = 1;
                if (c->hold) io->key(c->hold, 1);
                else if (c->b.kind) fire(&c->b, 1);
            }
            if (c->on) {
                if (!ps->b[b]) c_off(c);
                else if (!c->hold) eb[b] = 0;     /* instead of its own binding */
            }
        }
        memcpy(c_prev, ps->b, sizeof c_prev);
    }
    for (int s = 0; s < SRC_N; s++) {
        int gi = shift_on[s] ? shift_on[s] - 1 : pr->grp[s];
        const group *g = gi >= 0 ? &groups[gi] : NULL;
        int mode = g ? g->mode : M_NONE;
        uint8_t d[I_NUM] = {0};
        float x = 0, y = 0;
        switch (s) {
        case SRC_DIAMOND: d[I_N] = eb[PB_Y]; d[I_E] = eb[PB_B]; d[I_S] = eb[PB_A]; d[I_W] = eb[PB_X]; break;
        case SRC_DPAD: d[I_N] = eb[PB_UP]; d[I_E] = eb[PB_RIGHT]; d[I_S] = eb[PB_DOWN]; d[I_W] = eb[PB_LEFT];
            break;
        case SRC_LSTICK: x = ps->lx; y = ps->ly; d[I_CLICK] = eb[PB_LS]; break;
        case SRC_RSTICK: x = ps->rx; y = ps->ry; d[I_CLICK] = eb[PB_RS]; break;
        case SRC_LTRIG: d[I_EDGE] = d[I_CLICK] = eb[PB_LT]; break;
        case SRC_RTRIG: d[I_EDGE] = d[I_CLICK] = eb[PB_RT]; break;
        case SRC_SWITCH: d[I_LB] = eb[PB_LB]; d[I_RB] = eb[PB_RB]; d[I_START] = eb[PB_START];
                         d[I_BACK] = eb[PB_BACK]; d[I_CAPTURE] = eb[PB_CAPTURE]; break;
        }
        if (s == SRC_LSTICK || s == SRC_RSTICK) {
            if (mode == M_DPAD || mode == M_BUTTONS) {     /* the stick as four keys (WASD) */
                float th = g->deadzone > 0.2f ? g->deadzone : 0.3f;
                d[I_N] = y < -th; d[I_S] = y > th; d[I_W] = x < -th; d[I_E] = x > th;
            } else if (menu && (mode == M_MOUSE || mode == M_CAMERA)) {
                static cursor_st cs[2];
                float dx, dy;
                cursor_step(&cs[s == SRC_RSTICK], x, y, dt, &dx, &dy);
                extern void wnx_ui_cursor(float dx, float dy, float x, float y, float dt) __attribute__((weak));     /* wn_nx_uinav.c */
                if (wnx_ui_cursor) { if (dx || dy) wnx_ui_cursor(dx * g->sens / 100.0f, dy * g->sens / 100.0f, x, y, dt); }
                else { mx_acc += dx * g->sens / 100.0f; my_acc += dy * g->sens / 100.0f; }
            } else if (mode == M_MOUSE || mode == M_CAMERA) {
                float k = 1000.0f * g->sens / 100.0f * pad_mouse_scale;     /* px/s at full deflection, sensitivity 100 */
                mx_acc += curve(x, g) * k * dt;
                my_acc += curve(y, g) * k * dt * 0.6f;
            }
        }
        for (int i = 0; i < I_NUM; i++) input(s, i, d[i], g, now);
    }
    int ix = (int)mx_acc, iy = (int)my_acc;
    mx_acc -= ix; my_acc -= iy;
    if (ix || iy) io->mouse(ix, iy);
}


/* ---------------------------------------------------------------- editing (the setup screen) and saving
 * Items: the buttons and sticks of the first action set; a button's binding is its Full_Press binding. */
static const struct { int src, slot, mode; } items[PAD_ITEMS] = {
    [PAD_A] = {SRC_DIAMOND, I_S, M_BUTTONS}, [PAD_B] = {SRC_DIAMOND, I_E, M_BUTTONS},
    [PAD_X] = {SRC_DIAMOND, I_W, M_BUTTONS}, [PAD_Y] = {SRC_DIAMOND, I_N, M_BUTTONS},
    [PAD_UP] = {SRC_DPAD, I_N, M_DPAD}, [PAD_RIGHT] = {SRC_DPAD, I_E, M_DPAD},
    [PAD_DOWN] = {SRC_DPAD, I_S, M_DPAD}, [PAD_LEFT] = {SRC_DPAD, I_W, M_DPAD},
    [PAD_LB] = {SRC_SWITCH, I_LB, M_SWITCHES}, [PAD_RB] = {SRC_SWITCH, I_RB, M_SWITCHES},
    [PAD_LT] = {SRC_LTRIG, I_EDGE, M_TRIGGER}, [PAD_RT] = {SRC_RTRIG, I_EDGE, M_TRIGGER},
    [PAD_BACK] = {SRC_SWITCH, I_BACK, M_SWITCHES}, [PAD_START] = {SRC_SWITCH, I_START, M_SWITCHES},
    [PAD_LS] = {SRC_LSTICK, I_CLICK, -1}, [PAD_RS] = {SRC_RSTICK, I_CLICK, -1},
    [PAD_LSTICK] = {SRC_LSTICK, -1, -1}, [PAD_RSTICK] = {SRC_RSTICK, -1, -1}};

/* the group a source uses in the first action set, made if there is none (mode: for a new one) */
static group *edit_group(int src, int mode) {
    if (!npresets) { memset(&presets[0], 0, sizeof presets[0]); for (int i = 0; i < SRC_N; i++) presets[0].grp[i] = -1; npresets = 1; }
    preset *pr = &presets[0];
    if (pr->grp[src] >= 0) return &groups[pr->grp[src]];
    if (ngroups == MAXG) return NULL;
    group *g = &groups[ngroups];
    memset(g, 0, sizeof *g);
    int id = 0;
    for (int i = 0; i < ngroups; i++) if (groups[i].id >= id) id = groups[i].id + 1;
    g->id = id; g->mode = mode; g->sens = 100; g->deadzone = 3000 / 32767.0f;
    pr->grp[src] = (int16_t)ngroups++;
    return g;
}

/* "key_press SPACE" etc. of an item; "" if none; sticks: "keys" (WASD), "mouse", "" */
const char *pad_item_binding(int item) {
    if (item < 0 || item >= PAD_ITEMS || !npresets) return "";
    int gi = presets[0].grp[items[item].src];
    if (gi < 0) return "";
    const group *g = &groups[gi];
    if (items[item].slot < 0) return g->mode == M_MOUSE || g->mode == M_CAMERA ? "mouse" : g->mode == M_DPAD || g->mode == M_BUTTONS ? "keys" : "";
    const input_binds *ib = &g->in[items[item].slot];
    return ib->n[AC_FULL] ? ib->b[AC_FULL][0].txt : ib->n[AC_LONG] ? ib->b[AC_LONG][0].txt : "";
}

/* set an item's binding ("" = nothing); sticks: "keys" (W A S D, Shift on the left click if empty), "mouse", "" */
int pad_item_set(int item, const char *bind) {
    if (item < 0 || item >= PAD_ITEMS) return 0;
    int src = items[item].src, slot = items[item].slot;
    if (slot < 0) {
        group *g = edit_group(src, M_DPAD);
        if (!g) return 0;
        if (!strcmp(bind, "mouse")) g->mode = M_MOUSE;
        else if (!strcmp(bind, "keys")) {
            g->mode = M_DPAD;
            static const char *const wasd[4] = {"key_press W", "key_press D", "key_press S", "key_press A"};
            static const char *const arrows[4] = {"key_press UP_ARROW", "key_press RIGHT_ARROW", "key_press DOWN_ARROW", "key_press LEFT_ARROW"};
            for (int d = 0; d < 4; d++) {
                input_binds *ib = &g->in[d];
                memset(ib, 0, sizeof *ib);
                if (parse_bind(src == SRC_LSTICK ? wasd[d] : arrows[d], &ib->b[AC_FULL][0])) ib->n[AC_FULL] = 1;
            }
        } else g->mode = M_NONE;
        return 1;
    }
    int mode = items[item].mode;
    group *g = edit_group(src, mode < 0 ? M_DPAD : mode);
    if (!g) return 0;
    input_binds *ib = &g->in[slot];
    memset(ib, 0, sizeof *ib);
    if (*bind && parse_bind(bind, &ib->b[AC_FULL][0])) ib->n[AC_FULL] = 1;
    return 1;
}

/* the layout as a Steam controller configuration */
int pad_save(const char *path, const char *title) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    static const char *const slot_names[2][I_NUM] = {     /* [dpad-like][slot] */
        {"button_y", "button_b", "button_a", "button_x", "click", "edge", "left_bumper", "right_bumper", "button_escape", "button_menu", "button_back_left", "button_back_right", "button_capture"},
        {"dpad_north", "dpad_east", "dpad_south", "dpad_west", "click", "edge", "left_bumper", "right_bumper", "button_escape", "button_menu", "button_back_left", "button_back_right", "button_capture"}};
    static const char *const ac_names[AC_N] = {"Full_Press", "Long_Press", "Start_Press", "Release_Press"};
    fprintf(f, "\"controller_mappings\"\n{\n\t\"version\"\t\t\"3\"\n\t\"title\"\t\t\"%s\"\n", title);
    for (int gi = 0; gi < ngroups; gi++) {
        const group *g = &groups[gi];
        fprintf(f, "\t\"group\"\n\t{\n\t\t\"id\"\t\t\"%d\"\n\t\t\"mode\"\t\t\"%s\"\n\t\t\"inputs\"\n\t\t{\n", g->id,
                mode_names[g->mode][0] ? mode_names[g->mode] : "disabled");
        for (int i = 0; i < I_NUM; i++) {
            const input_binds *ib = &g->in[i];
            int any = 0;
            for (int a = 0; a < AC_N; a++) any |= ib->n[a];
            if (!any) continue;
            fprintf(f, "\t\t\t\"%s\"\n\t\t\t{\n\t\t\t\t\"activators\"\n\t\t\t\t{\n", slot_names[g->mode != M_BUTTONS][i]);
            for (int a = 0; a < AC_N; a++) {
                if (!ib->n[a]) continue;
                fprintf(f, "\t\t\t\t\t\"%s\"\n\t\t\t\t\t{\n\t\t\t\t\t\t\"bindings\"\n\t\t\t\t\t\t{\n", ac_names[a]);
                for (int k = 0; k < ib->n[a]; k++) fprintf(f, "\t\t\t\t\t\t\t\"binding\"\t\t\"%s\"\n", ib->b[a][k].txt);
                fprintf(f, "\t\t\t\t\t\t}\n\t\t\t\t\t}\n");
            }
            fprintf(f, "\t\t\t\t}\n\t\t\t}\n");
        }
        fprintf(f, "\t\t}\n\t\t\"settings\"\n\t\t{\n\t\t\t\"sensitivity\"\t\t\"%d\"\n\t\t\t\"deadzone_inner_radius\"\t\t\"%d\"\n\t\t}\n\t}\n",
                (int)g->sens, (int)(g->deadzone * 32767));
    }
    for (int p = 0; p < npresets; p++) {
        const preset *pr = &presets[p];
        fprintf(f, "\t\"preset\"\n\t{\n\t\t\"id\"\t\t\"%d\"\n\t\t\"name\"\t\t\"%s\"\n\t\t\"group_source_bindings\"\n\t\t{\n", pr->id, pr->name[0] ? pr->name : "Default");
        for (int s = 0; s < SRC_N; s++) {
            if (pr->grp[s] >= 0) fprintf(f, "\t\t\t\"%d\"\t\t\"%s active\"\n", groups[pr->grp[s]].id, src_names[s]);
            for (int k = 0; k < 8; k++)
                if (pr->shift[s][k] >= 0) fprintf(f, "\t\t\t\"%d\"\t\t\"%s active modeshift\"\n", groups[pr->shift[s][k]].id, src_names[s]);
        }
        fprintf(f, "\t\t}\n\t}\n");
    }
    fprintf(f, "}\n");
    return fclose(f) == 0;
}

/* the default layout: Valve's "Keyboard (WASD) and Mouse" template, as Steam applies it to a game without
 * controller support (left stick WASD, right stick the mouse, triggers the mouse buttons); written out here, with
 * the labels of what the keys do in Warband */
const char *const pad_default_vdf =
    "\"controller_mappings\" {\n"
    " \"version\" \"3\" \"title\" \"Keyboard (WASD) and Mouse\"\n"
    " \"group\" { \"id\" \"0\" \"mode\" \"four_buttons\" \"inputs\" {\n"
    "  \"button_a\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press SPACE, Jump\" } } } }\n"
    "  \"button_b\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press E, Kick\" } } } }\n"
    "  \"button_x\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press R\" } } } }\n"
    "  \"button_y\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press F, Use / talk\" } } } } } }\n"
    " \"group\" { \"id\" \"1\" \"mode\" \"dpad\" \"inputs\" {\n"
    "  \"dpad_north\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press 1\" } } } }\n"
    "  \"dpad_east\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press 2\" } } } }\n"
    "  \"dpad_south\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press 3\" } } } }\n"
    "  \"dpad_west\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press 4\" } } } } } }\n"
    " \"group\" { \"id\" \"2\" \"mode\" \"dpad\" \"inputs\" {\n"
    "  \"dpad_north\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press W, Forward\" } } } }\n"
    "  \"dpad_south\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press S, Back\" } } } }\n"
    "  \"dpad_east\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press D, Right\" } } } }\n"
    "  \"dpad_west\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press A, Left\" } } } }\n"
    "  \"click\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press LEFT_SHIFT, Zoom\" } } } } } }\n"
    " \"group\" { \"id\" \"3\" \"mode\" \"joystick_mouse\" \"inputs\" {\n"
    "  \"click\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"mouse_button LEFT\" } } } } } }\n"
    " \"group\" { \"id\" \"4\" \"mode\" \"trigger\" \"inputs\" {\n"
    "  \"edge\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"mouse_button RIGHT\" } } } } } }\n"
    " \"group\" { \"id\" \"5\" \"mode\" \"trigger\" \"inputs\" {\n"
    "  \"edge\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"mouse_button LEFT\" } } } } } }\n"
    " \"group\" { \"id\" \"6\" \"mode\" \"switches\" \"inputs\" {\n"
    "  \"button_escape\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press ESCAPE, Menu\" } } } }\n"
    "  \"button_menu\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"key_press TAB, Leave / scores\" } } } }\n"
    "  \"left_bumper\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"mouse_wheel SCROLL_DOWN, Previous Weapon\" } } } }\n"
    "  \"right_bumper\" { \"activators\" { \"Full_Press\" { \"bindings\" { \"binding\" \"mouse_wheel SCROLL_UP, Next Weapon\" } } } } } }\n"
    " \"preset\" { \"id\" \"0\" \"name\" \"Default\" \"group_source_bindings\" {\n"
    "  \"0\" \"button_diamond active\" \"1\" \"dpad active\" \"2\" \"joystick active\" \"3\" \"right_joystick active\"\n"
    "  \"4\" \"left_trigger active\" \"5\" \"right_trigger active\" \"6\" \"switch active\" } }\n"
    "}\n";
