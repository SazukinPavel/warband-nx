/* The launcher: the first screen, before the game takes the display. Drawn here in software into the Switch's
 * framebuffer (libnx framebuffer on the default window, closed before the game starts its renderer), with the
 * console's own font (pl: the shared system font) through stb_truetype.
 *   Home:     Play (starts the game) / Controls / Graphics (anti-aliasing, texture smoothing).
 *   Controls: layout (the built-in Steam one, d-pad = army orders, the edited one, any Steam .vdf in
 *             /switch/warband/controls/), face buttons by position or by label, mouse speed, then every button
 *             and stick of the layout with what it does; A on a button opens the list of actions.
 * Stick, d-pad and touch everywhere; A select, B back, + play. The choice is saved when leaving Controls.
 * Linux test builds: WN_LAUNCHER_TEST="d,a,..." (u d l r a b p = up down left right A B plus) runs it with those
 * presses on a host font and writes every screen to $WN_LAUNCHER_SHOTS/NN.ppm. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include "wn_nx_pad.h"
#include "wn_nx_setup.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb_truetype.h"

#define W 1280
#define H 720
static uint32_t *fbuf;      /* 0xAABBGGRR, as the Switch framebuffer (RGBA8888) */

/* ---------------------------------------------------------------- drawing */
#define RGB(r, g, b) (0xff000000u | (uint32_t)(b) << 16 | (uint32_t)(g) << 8 | (uint32_t)(r))
static const uint32_t C_BG0 = RGB(0x1c, 0x1e, 0x24), C_BG1 = RGB(0x2b, 0x2e, 0x36), C_TILE = RGB(0x36, 0x39, 0x42),
                      C_TILE_SEL = RGB(0x40, 0x44, 0x4f), C_ACCENT = RGB(0x00, 0xc3, 0xe3), C_TEXT = RGB(0xf2, 0xf2, 0xf2),
                      C_DIM = RGB(0x9a, 0x9e, 0xa8), C_LINE = RGB(0x4a, 0x4d, 0x57), C_RED = RGB(0xe6, 0x00, 0x12);

static void blend(int x, int y, uint32_t c, int a) {      /* a 0..255 */
    if (x < 0 || y < 0 || x >= W || y >= H || a <= 0) return;
    uint32_t *p = &fbuf[y * W + x];
    if (a >= 255) { *p = c; return; }
    uint32_t d = *p;
    uint32_t r = ((c & 0xff) * a + (d & 0xff) * (255 - a)) / 255, g = ((c >> 8 & 0xff) * a + (d >> 8 & 0xff) * (255 - a)) / 255,
             b = ((c >> 16 & 0xff) * a + (d >> 16 & 0xff) * (255 - a)) / 255;
    *p = 0xff000000u | b << 16 | g << 8 | r;
}
static void background(void) {
    for (int y = 0; y < H; y++) {
        float t = (float)y / H;
        uint32_t r = (uint32_t)((C_BG0 & 0xff) * (1 - t) + (C_BG1 & 0xff) * t), g = (uint32_t)((C_BG0 >> 8 & 0xff) * (1 - t) + (C_BG1 >> 8 & 0xff) * t),
                 b = (uint32_t)((C_BG0 >> 16 & 0xff) * (1 - t) + (C_BG1 >> 16 & 0xff) * t);
        for (int x = 0; x < W; x++) fbuf[y * W + x] = RGB(r, g, b);
    }
}
static void rect(int x, int y, int w, int h, uint32_t c) {
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) blend(i, j, c, 255);
}
/* a rounded rectangle, anti-aliased corners; border > 0: only a ring that wide */
static void rrect(int x, int y, int w, int h, int r, uint32_t c, int border) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            float dx = 0, dy = 0;
            if (i < r) dx = (float)(r - i) - 0.5f; else if (i >= w - r) dx = (float)(i - (w - r)) + 0.5f;
            if (j < r) dy = (float)(r - j) - 0.5f; else if (j >= h - r) dy = (float)(j - (h - r)) + 0.5f;
            float d = sqrtf(dx * dx + dy * dy);       /* distance from the corner circle's centre (0 inside the straight parts) */
            float cov = dx > 0 && dy > 0 ? (float)r - d + 0.5f : 1.0f;
            if (border > 0) {
                float inner;
                if (dx > 0 && dy > 0) inner = d - ((float)r - border) + 0.5f;
                else {
                    int e = i < border ? border - i : i >= w - border ? i - (w - border) + 1 : 0;
                    int f = j < border ? border - j : j >= h - border ? j - (h - border) + 1 : 0;
                    inner = (e || f) ? 1.0f : 0.0f;
                }
                if (inner < cov) cov = inner;
            }
            if (cov > 1) cov = 1;
            if (cov > 0) blend(x + i, y + j, c, (int)(cov * 255));
        }
}
static void circle(int cx, int cy, int r, uint32_t c) {
    for (int j = -r - 1; j <= r + 1; j++)
        for (int i = -r - 1; i <= r + 1; i++) {
            float cov = (float)r - sqrtf((float)(i * i + j * j)) + 0.5f;
            if (cov > 1) cov = 1;
            if (cov > 0) blend(cx + i, cy + j, c, (int)(cov * 255));
        }
}

/* a filled triangle pointing up (0), right (1), down (2) or left (3), centred on cx,cy, half-size r */
static void tri(int cx, int cy, int dir, int r, uint32_t c) {
    for (int j = -r - 1; j <= r + 1; j++)
        for (int i = -r - 1; i <= r + 1; i++) {
            float a = (float)i, b = (float)j, t;      /* rotate so that it points up */
            if (dir == 1) { t = a; a = b; b = -t; } else if (dir == 2) { b = -b; } else if (dir == 3) { t = a; a = -b; b = t; }
            /* the triangle: apex (0,-r), base y = r*0.7, half width r */
            float e1 = (b + r) * 0.5f - fabsf(a), e2 = r * 0.7f - b, e = e1 < e2 ? e1 : e2;
            if (e > -0.5f) blend(cx + i, cy + j, c, e >= 0.5f ? 255 : (int)((e + 0.5f) * 255));
        }
}

/* ---------------------------------------------------------------- text */
static stbtt_fontinfo font;
static int font_ok;
typedef struct { int cp, px, w, h, xo, yo, adv; uint8_t *bm; } glyph;
#define GC 1024
static glyph gcache[GC];
static float scale_for(int px) { return stbtt_ScaleForPixelHeight(&font, (float)px); }
static glyph *get_glyph(int cp, int px) {
    unsigned h = ((unsigned)cp * 31u + (unsigned)px) % GC;
    for (int k = 0; k < GC; k++) {
        glyph *g = &gcache[(h + k) % GC];
        if (g->bm && g->cp == cp && g->px == px) return g;
        if (g->bm) continue;
        float s = scale_for(px);
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&font, cp, &adv, &lsb);
        g->bm = stbtt_GetCodepointBitmap(&font, s, s, cp, &g->w, &g->h, &g->xo, &g->yo);
        if (!g->bm) g->bm = calloc(1, 1);
        g->cp = cp; g->px = px; g->adv = (int)lroundf(adv * s);
        return g;
    }
    return NULL;
}
static int utf8(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    int c = *p++;
    if (c >= 0xf0) { c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; }
    else if (c >= 0xe0) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (c >= 0xc0) { c = (c & 31) << 6 | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}
static int text_w(const char *s, int px) {
    if (!font_ok) return 0;
    int w = 0;
    while (*s) { glyph *g = get_glyph(utf8(&s), px); if (g) w += g->adv; }
    return w;
}
/* y = the baseline */
static int text(int x, int y, const char *s, int px, uint32_t c) {
    if (!font_ok) return x;
    while (*s) {
        glyph *g = get_glyph(utf8(&s), px);
        if (!g) continue;
        for (int j = 0; j < g->h; j++)
            for (int i = 0; i < g->w; i++) blend(x + g->xo + i, y + g->yo + j, c, g->bm[j * g->w + i]);
        x += g->adv;
    }
    return x;
}
static void text_c(int cx, int y, const char *s, int px, uint32_t c) { text(cx - text_w(s, px) / 2, y, s, px, c); }
static void text_r(int rx, int y, const char *s, int px, uint32_t c) { text(rx - text_w(s, px), y, s, px, c); }
/* the lines of a help text (NULL ends it, "" starts a new paragraph) joined into paragraphs and wrapped to maxw
 * (the right panel's text ran past its edge, 12-13); returns the y after the last line */
static int text_wrap(int x, int y, int maxw, const char *const *lines, int px, int lh, uint32_t c) {
    char para[512];
    for (int i = 0;;) {
        para[0] = 0;
        while (lines[i] && lines[i][0]) {
            if (para[0]) strncat(para, " ", sizeof para - strlen(para) - 1);
            strncat(para, lines[i], sizeof para - strlen(para) - 1);
            i++;
        }
        char line[512] = "";
        for (char *w = strtok(para, " "); w; w = strtok(NULL, " ")) {
            char t[512];
            snprintf(t, sizeof t, "%s%s%s", line, line[0] ? " " : "", w);
            if (line[0] && text_w(t, px) > maxw) { text(x, y, line, px, c); y += lh; snprintf(line, sizeof line, "%s", w); }
            else snprintf(line, sizeof line, "%s", t);
        }
        if (line[0]) { text(x, y, line, px, c); y += lh; }
        if (!lines[i]) return y;
        i++; y += lh;      /* the empty line between paragraphs */
    }
}

/* a controller button as a badge: round for face buttons, rounded for the others */
static void badge(int x, int cy, const char *label, uint32_t bg, uint32_t fg) {
    int px = 20, tw = text_w(label, px);
    if (strlen(label) <= 1) { circle(x + 15, cy, 15, bg); text_c(x + 15, cy + 7, label, px, fg); }
    else { rrect(x, cy - 15, tw + 20 > 30 ? tw + 20 : 30, 30, 15, bg, 0); text(x + 10, cy + 7, label, px, fg); }
}
/* the hints at the bottom: "(A) Select   (B) Back" */
static void hints(const char *const *pairs, int n) {
    rect(48, H - 72, W - 96, 1, C_LINE);
    int x = W - 64;
    for (int i = n - 1; i >= 0; i--) {
        x -= text_w(pairs[2 * i + 1], 22);
        text(x, H - 30, pairs[2 * i + 1], 22, C_TEXT);
        x -= 40;
        badge(x, H - 37, pairs[2 * i], C_TEXT, C_BG0);
        x -= 28;
    }
}
static void header(const char *title, const char *sub) {
    text(64, 82, title, 40, C_TEXT);
    if (sub) text(64 + text_w(title, 40) + 24, 82, sub, 24, C_DIM);
    rect(48, 108, W - 96, 1, C_LINE);
}

/* ---------------------------------------------------------------- input */
enum { K_NONE, K_UP, K_DOWN, K_LEFT, K_RIGHT, K_A, K_B, K_PLUS, K_TOUCH, K_QUIT };
static int touch_x, touch_y;
static const char *script;
#ifdef __SWITCH__
static PadState pad;
static Framebuffer fb;
#endif
static int shots;
static void present(void) {
#ifdef __SWITCH__
    if (!script) {
        u32 stride;
        uint8_t *p = framebufferBegin(&fb, &stride);
        for (int y = 0; y < H; y++) memcpy(p + (size_t)y * stride, fbuf + (size_t)y * W, W * 4);
        framebufferEnd(&fb);
        return;
    }
#endif
    const char *dir = getenv("WN_LAUNCHER_SHOTS");
    if (!dir) return;
    char p[512];
    snprintf(p, sizeof p, "%s/%02d.ppm", dir, shots++);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) { uint32_t c = fbuf[i]; fputc(c & 0xff, f); fputc(c >> 8 & 0xff, f); fputc(c >> 16 & 0xff, f); }
    fclose(f);
}
static int next_key(void) {
    if (script) {
        if (!*script) return K_QUIT;
        char c = *script++;
        if (*script == ',') script++;
        if (c == 't') {     /* t<x>:<y>, a touch */
            touch_x = (int)strtol(script, (char **)&script, 10);
            if (*script == ':') script++;
            touch_y = (int)strtol(script, (char **)&script, 10);
            if (*script == ',') script++;
            return K_TOUCH;
        }
        return c == 'u' ? K_UP : c == 'd' ? K_DOWN : c == 'l' ? K_LEFT : c == 'r' ? K_RIGHT : c == 'a' ? K_A :
               c == 'b' ? K_B : c == 'p' ? K_PLUS : K_NONE;
    }
#ifdef __SWITCH__
    static u64 held_since, last_rep;
    static int touching;
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad), h = padGetButtons(&pad);
        u64 now = armTicksToNs(armGetSystemTick()) / 1000000;
        const u64 UP = HidNpadButton_Up | HidNpadButton_StickLUp, DN = HidNpadButton_Down | HidNpadButton_StickLDown,
                  LF = HidNpadButton_Left | HidNpadButton_StickLLeft, RT = HidNpadButton_Right | HidNpadButton_StickLRight;
        if (k & (UP | DN | LF | RT)) held_since = last_rep = now;
        else if (h & (UP | DN | LF | RT)) {      /* held: repeat after 400 ms, every 70 ms */
            if (now - held_since > 400 && now - last_rep > 70) { last_rep = now; k |= h & (UP | DN | LF | RT); }
        }
        if (k & UP) return K_UP;
        if (k & DN) return K_DOWN;
        if (k & LF) return K_LEFT;
        if (k & RT) return K_RIGHT;
        if (k & HidNpadButton_A) return K_A;
        if (k & HidNpadButton_B) return K_B;
        if (k & HidNpadButton_Plus) return K_PLUS;
        HidTouchScreenState ts;
        if (hidGetTouchScreenStates(&ts, 1) && ts.count > 0) {
            if (!touching) { touching = 1; touch_x = (int)ts.touches[0].x; touch_y = (int)ts.touches[0].y; return K_TOUCH; }
        } else touching = 0;
        svcSleepThread(16000000);
    }
#endif
    return K_QUIT;
}

/* ---------------------------------------------------------------- screens */
static const char *const badge_of[PAD_ITEMS] = {"B", "A", "Y", "X", "", "", "", "", "L", "R", "ZL", "ZR", "-", "+", "LS", "RS",
                                                "L stick", "R stick"};
static const char *const item_desc[PAD_ITEMS] = {"Bottom button", "Right button", "Left button", "Top button", "D-pad up",
    "D-pad right", "D-pad down", "D-pad left", "L", "R", "ZL", "ZR", "Minus", "Plus", "Left stick press", "Right stick press",
    "Left stick", "Right stick"};
extern int wnx_nav_on;      /* the console layout: always by label (wn_nx_input.c) */
static int by_label(void) { return wnx_buttons_by_label || wnx_nav_on; }
static const char *face_badge(int i) {
    static const char *const lab[4] = {"A", "B", "X", "Y"};
    return by_label() && i < 4 ? lab[i] : badge_of[i];
}
static const char *item_text(int i) {      /* where that button is on a Switch */
    static const char *const lab[4] = {"Right button", "Bottom button", "Top button", "Left button"};
    return by_label() && i < 4 ? lab[i] : item_desc[i];
}

/* a Switch Pro controller, centred on cx,cy, s = scale (1: 300 px wide); hl = the PAD_* item to light up, or -1 */
static void draw_pad(int cx, int cy, float s, int hl, uint32_t body, uint32_t part, uint32_t acc) {
#define S(v) ((int)lroundf((v) * s))
    uint32_t c;
    /* shoulders behind the body: ZL/ZR, then L/R */
    c = hl == PAD_LT ? acc : part; rrect(cx - S(140), cy - S(92), S(90), S(30), S(14), c, 0);
    c = hl == PAD_RT ? acc : part; rrect(cx + S(50), cy - S(92), S(90), S(30), S(14), c, 0);
    c = hl == PAD_LB ? acc : part; rrect(cx - S(150), cy - S(74), S(110), S(26), S(12), c, 0);
    c = hl == PAD_RB ? acc : part; rrect(cx + S(40), cy - S(74), S(110), S(26), S(12), c, 0);
    /* body and grips */
    rrect(cx - S(150), cy - S(62), S(300), S(120), S(54), body, 0);
    circle(cx - S(100), cy + S(52), S(48), body);
    circle(cx + S(100), cy + S(52), S(48), body);
    /* left stick (top left), d-pad (below), face buttons (top right), right stick (below) */
    int lx = cx - S(92), ly = cy - S(14), rx = cx + S(46), ry = cy + S(38), dx = cx - S(46), dy = cy + S(38), fx = cx + S(92), fy = cy - S(14);
    c = hl == PAD_LSTICK || hl == PAD_LS ? acc : part; circle(lx, ly, S(24), c); circle(lx, ly, S(14), body);
    c = hl == PAD_RSTICK || hl == PAD_RS ? acc : part; circle(rx, ry, S(24), c); circle(rx, ry, S(14), body);
    rrect(dx - S(9), dy - S(26), S(18), S(52), S(4), part, 0);
    rrect(dx - S(26), dy - S(9), S(52), S(18), S(4), part, 0);
    if (hl >= PAD_UP && hl <= PAD_LEFT) {
        int ox[4] = {0, 1, 0, -1}, oy[4] = {-1, 0, 1, 0}, d = hl - PAD_UP;
        rrect(dx + ox[d] * S(17) - S(9), dy + oy[d] * S(17) - S(9), S(18), S(18), S(4), acc, 0);
    }
    /* face buttons: top X, right A, bottom B, left Y (items: PAD_A bottom, PAD_B right, PAD_X left, PAD_Y top) */
    int bx[4] = {0, S(20), -S(20), 0}, by[4] = {S(20), 0, 0, -S(20)};
    for (int i = 0; i < 4; i++) circle(fx + bx[i], fy + by[i], S(10), hl == i ? acc : part);
    c = hl == PAD_BACK ? acc : part; rrect(cx - S(34), cy - S(36), S(18), S(8), S(3), c, 0);
    c = hl == PAD_START ? acc : part; rrect(cx + S(16), cy - S(36), S(18), S(8), S(3), c, 0);
#undef S
}

/* a list to choose from (name(i), i < n; cur marked "current"); returns the choice or -1 */
static int pick_list(const char *sub, int n, const char *(*name)(int, void *), void *ctx, int cur) {
    int sel = cur >= 0 ? cur : 0, top = 0;
    const int rows = 10, rh = 44, x0 = 300, y0 = 150, w = 680;
    for (;;) {
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;
        background();
        header("Controls", sub);
        rrect(x0 - 24, y0 - 24, w + 48, rows * rh + 48, 18, C_TILE, 0);
        for (int r = 0; r < rows && top + r < n; r++) {
            int i = top + r, y = y0 + r * rh;
            if (i == sel) { rrect(x0, y, w, rh - 4, 10, C_TILE_SEL, 0); rrect(x0, y, w, rh - 4, 10, C_ACCENT, 3); }
            text(x0 + 24, y + 29, name(i, ctx), 24, i == sel ? C_TEXT : C_DIM);
            if (i == cur) text_r(x0 + w - 24, y + 29, "current", 18, C_ACCENT);
        }
        if (top > 0) tri(x0 + w / 2, y0 - 10, 0, 6, C_DIM);
        if (top + rows < n) tri(x0 + w / 2, y0 + rows * rh + 6, 2, 6, C_DIM);
        static const char *const hp[] = {"A", "Choose", "B", "Back"};
        hints(hp, 2);
        present();
        int k = next_key();
        if (k == K_UP) sel = sel > 0 ? sel - 1 : n - 1;
        else if (k == K_DOWN) sel = sel < n - 1 ? sel + 1 : 0;
        else if (k == K_LEFT) sel = sel >= 10 ? sel - 10 : 0;
        else if (k == K_RIGHT) sel = sel + 10 < n ? sel + 10 : n - 1;
        else if (k == K_A) return sel;
        else if (k == K_TOUCH) {
            int r = (touch_y - y0) / rh;
            if (touch_x >= x0 && touch_x < x0 + w && touch_y >= y0 && r >= 0 && r < rows && top + r < n) return top + r;
            if (touch_x < x0 - 24 || touch_x > x0 + w + 24) return -1;
        } else if (k == K_B || k == K_QUIT) return -1;
    }
}
static const char *item_act_name(int i, void *ctx) { return ctl_act_name(*(int *)ctx, i); }
/* the list of actions for one button; returns when chosen or cancelled */
static void pick_action(int item) {
    char t[96];
    snprintf(t, sizeof t, "%s does", item_text(item));
    int i = pick_list(t, ctl_nacts(item), item_act_name, &item, ctl_act_current(item));
    if (i >= 0) ctl_set_act(item, i);
}

/* ---------------------------------------------------------------- combos */
/* the buttons a combo can use, in the order the editor steps through them (PB_*; PB_CLICK only as the second) */
static const int combo_btns[] = {PB_LB, PB_RB, PB_LT, PB_RT, PB_BACK, PB_START, PB_A, PB_B, PB_X, PB_Y, PB_UP, PB_RIGHT,
                                 PB_DOWN, PB_LEFT, PB_LS, PB_RS, PB_CLICK};
#define NCB (int)(sizeof combo_btns / sizeof combo_btns[0])
static int pb_item(int pb) {     /* PB_* -> PAD_* (the launcher's names and badges) */
    static const int m[PB_N] = {[PB_A] = PAD_A, [PB_B] = PAD_B, [PB_X] = PAD_X, [PB_Y] = PAD_Y, [PB_LB] = PAD_LB, [PB_RB] = PAD_RB,
        [PB_LT] = PAD_LT, [PB_RT] = PAD_RT, [PB_BACK] = PAD_BACK, [PB_START] = PAD_START, [PB_LS] = PAD_LS, [PB_RS] = PAD_RS,
        [PB_UP] = PAD_UP, [PB_DOWN] = PAD_DOWN, [PB_LEFT] = PAD_LEFT, [PB_RIGHT] = PAD_RIGHT, [PB_CAPTURE] = -1};
    return pb >= 0 && pb < PB_N ? m[pb] : -1;
}
static const char *pb_badge(int pb) {
    static const char *const dp[4] = {"Up", "Right", "Down", "Left"};
    if (pb == PB_CLICK) return "Click";
    int it = pb_item(pb);
    if (it >= PAD_UP && it <= PAD_LEFT) return dp[it - PAD_UP];
    return it >= 0 ? face_badge(it) : "?";
}
static const char *pb_desc(int pb) { return pb == PB_CLICK ? "Any click (ZR, touch)" : pb_item(pb) >= 0 ? item_text(pb_item(pb)) : "?"; }
static int cb_step(int pb, int d, int other, int click_ok) {     /* the next button in combo_btns, not `other` */
    int i = 0;
    for (int k = 0; k < NCB; k++) if (combo_btns[k] == pb) i = k;
    for (int n = 0; n < NCB; n++) {
        i = (i + d + NCB) % NCB;
        if (combo_btns[i] != other && (click_ok || combo_btns[i] != PB_CLICK)) return combo_btns[i];
    }
    return pb;
}
/* badge, " + ", badge at x; returns the x after it */
static int combo_badges(int x, int cy, int mod, int btn) {
    const char *a = pb_badge(mod), *b = pb_badge(btn);
    int aw = text_w(a, 20) + 20 > 30 ? text_w(a, 20) + 20 : 30, bw = text_w(b, 20) + 20 > 30 ? text_w(b, 20) + 20 : 30;
    badge(x, cy, a, C_LINE, C_TEXT);
    text(x + aw + 8, cy + 8, "+", 22, C_DIM);
    badge(x + aw + 30, cy, b, C_LINE, C_TEXT);
    return x + aw + 30 + bw;
}
static const char *const when_name[3] = {"Always", "In battle", "In menus"};
static const char *combo_act_name(int i, void *ctx) { (void)ctx; return ctl_combo_act_name(i); }
/* one combo: what to hold, what to press, when, what it does; delete. Returns when left. */
static void combo_edit(int ci) {
    int sel = 0;
    const int rows = 5, rh = 56, x0 = 200, y0 = 150, w = 880;
    for (;;) {
        int mod, btn, when;
        const char *act;
        if (!pad_combo_get(ci, &mod, &btn, &when, &act)) return;
        background();
        header("Controls", "a combo: hold the first button, press the second");
        rrect(x0 - 24, y0 - 24, w + 48, rows * rh + 48, 18, C_TILE, 0);
        char buf[160];
        for (int r = 0; r < rows; r++) {
            int y = y0 + r * rh;
            if (r == sel) { rrect(x0, y, w, rh - 6, 10, C_TILE_SEL, 0); rrect(x0, y, w, rh - 6, 10, r == 4 ? C_RED : C_ACCENT, 3); }
            static const char *const lbl[5] = {"Hold", "Press", "When", "Does", "Delete this combo"};
            text(x0 + 24, y + 34, lbl[r], 24, r == 4 ? (r == sel ? C_TEXT : C_DIM) : C_TEXT);
            if (r == 4) continue;
            const char *val = r == 0 ? pb_desc(mod) : r == 1 ? pb_desc(btn) : r == 2 ? when_name[when] : ctl_combo_act_text(act, buf, sizeof buf);
            uint32_t vc = r == sel ? C_ACCENT : C_DIM;
            text_r(x0 + w - 44, y + 34, val, 22, vc);
            if (r < 3) { tri(x0 + w - 64 - text_w(val, 22), y + 26, 3, 7, vc); tri(x0 + w - 26, y + 26, 1, 7, vc); }
        }
        int by = y0 + rows * rh + 70;
        text(x0, by, "In the game:", 22, C_DIM);
        int ex = combo_badges(x0 + 150, by - 8, mod, btn);
        text(ex + 20, by, ctl_combo_act_text(act, buf, sizeof buf), 22, C_TEXT);
        text(x0, by + 40, btn == PB_CLICK ? "A click (ZR or the touch screen) with the first button held." :
             !strncmp(act, "hold ", 5) ? "The second button does what it always does, with the key held." :
             "Instead of what the second button does on its own.", 20, C_DIM);
        static const char *const hp[] = {"A", "Change", "B", "Back"};
        hints(hp, 2);
        present();
        int k = next_key();
        if (k == K_TOUCH) {
            int r = (touch_y - y0) / rh;
            if (touch_x >= x0 && touch_x < x0 + w && touch_y >= y0 && r >= 0 && r < rows) { sel = r; k = K_A; }
            else if (touch_y > H - 72) return;
            else continue;
        }
        if (k == K_UP) sel = (sel + rows - 1) % rows;
        else if (k == K_DOWN) sel = (sel + 1) % rows;
        else if ((k == K_LEFT || k == K_RIGHT || k == K_A) && sel < 3) {
            int d = k == K_LEFT ? -1 : 1;
            if (sel == 0) mod = cb_step(mod, d, btn, 0);
            else if (sel == 1) {
                btn = cb_step(btn, d, mod, 1);
                if (btn == PB_CLICK && strncmp(act, "hold ", 5)) act = "hold LEFT_CONTROL";
            } else when = (when + d + 3) % 3;
            pad_combo_set(ci, mod, btn, when, act);
            ctl_combos_changed();
        } else if (k == K_A && sel == 3) {
            int i = pick_list("the combo does", ctl_combo_nacts(btn), combo_act_name, NULL, ctl_combo_act_index(act));
            if (i >= 0) { pad_combo_set(ci, mod, btn, when, ctl_combo_act_bind(i)); ctl_combos_changed(); }
        } else if (k == K_A && sel == 4) { pad_combo_del(ci); ctl_combos_changed(); return; }
        else if (k == K_B || k == K_QUIT) return;
    }
}

/* Controls; returns 1 to play */
static int controls(void) {
    char names[32][128];
    /* the rows: 0-3 the settings, 3.. the items, then the combos and "Add a combo"; section titles before the
     * settings, the buttons, the sticks and the combos */
    enum { NSET = 4, R_ITEMS = NSET, R_COMBOS = NSET + PAD_ITEMS };
    const int rows = 10, rh = 46, x0 = 64, y0 = 128, w = 760;
    int nl, sel = 0, top = 0;      /* top: the first visible line (titles count as lines) */
    for (;;) {
        int nc = pad_combo_count(), nrows = R_COMBOS + nc + 1;
        int line_of[R_COMBOS + 32], nlines = 0, row_at[R_COMBOS + 40];
        const char *title_at[R_COMBOS + 40] = {0};
        for (int i = 0; i < nrows; i++) {
            const char *t = i == 0 ? "SETTINGS" : i == R_ITEMS ? "BUTTONS" : i == R_ITEMS + PAD_LSTICK ? "STICKS" : i == R_COMBOS ? "COMBOS: HOLD ONE BUTTON, PRESS ANOTHER" : NULL;
            if (t) { title_at[nlines] = t; row_at[nlines++] = -1; }
            line_of[i] = nlines; row_at[nlines++] = i;
        }
        if (sel >= nrows) sel = nrows - 1;
        nl = ctl_layouts(names, 32);
        int first = line_of[sel] - (row_at[line_of[sel] - 1 >= 0 ? line_of[sel] - 1 : 0] < 0 && line_of[sel] > 0);
        if (first < top) top = first;
        if (line_of[sel] >= top + rows) top = line_of[sel] - rows + 1;
        background();
        header("Controls", ctl_edited() ? "changed - saved when you leave" : NULL);
        for (int r = 0; r < rows && top + r < nlines; r++) {
            int ln = top + r, y = y0 + r * rh, i = row_at[ln];
            if (i < 0) { text(x0 + 4, y + 32, title_at[ln], 18, C_ACCENT); rect(x0 + 4 + text_w(title_at[ln], 18) + 16, y + 26, w - text_w(title_at[ln], 18) - 24, 1, C_LINE); continue; }
            if (i == sel) { rrect(x0, y, w, rh - 4, 10, C_TILE_SEL, 0); rrect(x0, y, w, rh - 4, 10, C_ACCENT, 3); }
            char buf[160];
            if (i < NSET) {
                const char *lbl = i == 0 ? "Layout" : i == 1 ? "Face buttons" : i == 2 ? "Camera speed" : "Cursor speed (menus, map)";
                const char *val;
                if (i == 0) val = ctl_layout_name(ctl_layout());
                else if (i == 1) val = by_label() ? "By label (A is A)" : "By position (as on Steam)";
                else { snprintf(buf, sizeof buf, "%d%%", i == 2 ? ctl_mouse() : ctl_cursor()); val = buf; }
                text(x0 + 20, y + 29, lbl, 24, C_TEXT);
                uint32_t vc = i == sel ? C_ACCENT : C_DIM;
                int vw = text_w(val, 22);
                text_r(x0 + w - 44, y + 29, val, 22, vc);
                tri(x0 + w - 64 - vw, y + 21, 3, 7, vc);
                tri(x0 + w - 26, y + 21, 1, 7, vc);
            } else if (i < R_COMBOS) {
                int it = i - R_ITEMS;
                if (it >= PAD_UP && it <= PAD_LEFT) {      /* the d-pad: a drawn arrow */
                    circle(x0 + 34, y + 21, 15, C_LINE);
                    tri(x0 + 34, y + 21, it - PAD_UP, 7, C_TEXT);
                } else {
                    const char *b = face_badge(it);
                    int bw = text_w(b, 20) + 20 > 30 ? text_w(b, 20) + 20 : 30;
                    badge(x0 + 34 - bw / 2, y + 21, b, it < 4 ? C_TEXT : C_LINE, it < 4 ? C_BG0 : C_TEXT);
                }
                text(x0 + 84, y + 29, item_text(it), 22, C_DIM);
                text_r(x0 + w - 20, y + 29, wnx_nav_on && it >= PAD_UP && it <= PAD_LEFT ? "Orders (in battle)" : ctl_item_action(it, buf, sizeof buf), 22, C_TEXT);
            } else if (i < R_COMBOS + nc) {
                int mod, btn, when;
                const char *act;
                pad_combo_get(i - R_COMBOS, &mod, &btn, &when, &act);
                int ex = combo_badges(x0 + 20, y + 21 - 15 + 15, mod, btn);
                if (when) text(ex + 14, y + 29, when == PC_BATTLE ? "in battle" : "in menus", 18, C_DIM);
                text_r(x0 + w - 20, y + 29, ctl_combo_act_text(act, buf, sizeof buf), 22, C_TEXT);
            } else {
                circle(x0 + 34, y + 21, 15, C_LINE);
                text_c(x0 + 34, y + 29, "+", 24, C_TEXT);
                text(x0 + 84, y + 29, "Add a combo", 22, i == sel ? C_TEXT : C_DIM);
            }
        }
        if (top > 0) tri(x0 + w / 2, y0 - 8, 0, 6, C_DIM);
        if (top + rows < nlines) tri(x0 + w / 2, y0 + rows * rh + 2, 2, 6, C_DIM);
        /* the right panel: the controller with the selected button lit, and what to do */
        int px = 872, pw = W - 64 - px;
        rrect(px, y0, pw, rows * rh - 4, 18, C_TILE, 0);
        int hl = sel >= R_ITEMS && sel < R_COMBOS ? sel - R_ITEMS : -1;
        if (sel >= R_COMBOS && sel < R_COMBOS + nc) { int m, b, wh; const char *a; pad_combo_get(sel - R_COMBOS, &m, &b, &wh, &a); hl = pb_item(m); }
        draw_pad(px + pw / 2, y0 + 134, 0.9f, hl, C_TILE_SEL, C_LINE, C_ACCENT);
        const char *help[4] = {0};
        if (sel == 0) { help[0] = "The whole layout. Steam"; help[1] = "layouts (.vdf) from"; help[2] = "/switch/warband/controls/"; }
        else if (sel == 1) { help[0] = "By position: the bottom"; help[1] = "button is Xbox A (Steam)."; help[2] = "By label: A is A."; }
        else if (sel == 2) { help[0] = "How fast the stick turns"; help[1] = "the camera in battle."; }
        else if (sel == 3) { help[0] = "How fast the stick moves"; help[1] = "the cursor in menus and on"; help[2] = "the map. A light push is"; help[3] = "always slow."; }
        else if (sel < R_COMBOS) { help[0] = item_text(sel - R_ITEMS); help[1] = "Press A to choose what"; help[2] = "it does."; }
        else if (sel < R_COMBOS + nc) { help[0] = "Hold the first button,"; help[1] = "press the second."; help[2] = "A: change or delete it."; }
        else { help[0] = "A new combo: choose the"; help[1] = "buttons and what it does."; }
        int hy = y0 + 270;
        if (sel < NSET) { tri(px + 32, hy - 8, 3, 7, C_ACCENT); tri(px + 52, hy - 8, 1, 7, C_ACCENT); text(px + 70, hy, "change", 22, C_ACCENT); }
        else { badge(px + 24, hy - 8, "A", C_ACCENT, C_BG0); text(px + 66, hy, sel == R_COMBOS + nc ? "add" : "change", 22, C_ACCENT); }
        for (int i = 0; i < 4 && help[i]; i++) text(px + 24, hy + 44 + i * 32, help[i], 22, i == 0 && sel >= R_ITEMS && sel < R_COMBOS ? C_TEXT : C_DIM);
        static const char *const hp[] = {"A", "Change", "B", "Back", "+", "Play"};
        hints(hp, 3);
        present();
        int k = next_key();
        if (k == K_TOUCH) {
            int r = (touch_y - y0) / rh;
            if (touch_x >= x0 && touch_x < x0 + w && touch_y >= y0 && r >= 0 && r < rows && top + r < nlines && row_at[top + r] >= 0) { sel = row_at[top + r]; k = K_A; }
            else if (touch_y > H - 72) k = K_B;
            else continue;
        }
        if (k == K_UP) sel = sel > 0 ? sel - 1 : nrows - 1;
        else if (k == K_DOWN) sel = sel < nrows - 1 ? sel + 1 : 0;
        else if ((k == K_LEFT || k == K_RIGHT || k == K_A) && sel < NSET) {
            int d = k == K_LEFT ? -1 : 1;
            if (sel == 0) {
                int cur = 0;
                for (int i = 0; i < nl; i++) if (!strcmp(names[i], ctl_layout())) cur = i;
                ctl_set_layout(names[(cur + d + nl) % nl]);
            } else if (sel == 1) { if (!wnx_nav_on) wnx_buttons_by_label = !wnx_buttons_by_label; }
            else if (sel == 3) ctl_set_cursor(ctl_cursor() + 25 * d > 300 ? 25 : ctl_cursor() + 25 * d < 25 ? 300 : ctl_cursor() + 25 * d);
            else ctl_set_mouse(ctl_mouse() + 25 * d > 400 ? 25 : ctl_mouse() + 25 * d < 25 ? 400 : ctl_mouse() + 25 * d);
        } else if (k == K_A && sel < R_COMBOS) pick_action(sel - R_ITEMS);
        else if (k == K_A && sel < R_COMBOS + nc) combo_edit(sel - R_COMBOS);
        else if (k == K_A) {     /* a new one: L + a button no combo of L has yet, doing nothing until chosen */
            int btn = PB_A;
            for (int t = 0; t < NCB; t++) {
                int used = combo_btns[t] == PB_LB || combo_btns[t] == PB_CLICK;
                for (int c = 0, m, b, wh; c < nc && !used; c++) { const char *a; pad_combo_get(c, &m, &b, &wh, &a); used = m == PB_LB && b == combo_btns[t]; }
                if (!used) { btn = combo_btns[t]; break; }
            }
            if (pad_combo_set(nc, PB_LB, btn, PC_ALWAYS, "")) { ctl_combos_changed(); combo_edit(nc); }
        }
        else if (k == K_B || k == K_QUIT) { ctl_save(); return 0; }
        else if (k == K_PLUS) { ctl_save(); return 1; }
    }
}

/* Graphics: anti-aliasing and texture smoothing (the port's), then the game's own quality options (wn_nx_quality.c);
 * returns 1 to play */
int q_count(void);
const char *q_label(int i);
const char *const *q_help(int i);
const char *q_value(int i);
void q_step(int i, int d);
void q_save(void);
/* ---------------------------------------------------------------- the game's language: the folders of
 * <game>/languages (and en), kept as the PC launcher keeps it, in $HOME/.mbwarband/language.txt; written only
 * when changed here, so the player's language stays as it is otherwise */
#include <dirent.h>
#ifdef __SWITCH__
#define LANG_DIR WN_NX_GAMEDIR "languages"
#else
#define LANG_DIR "languages"
#endif
static char langs[32][16];
static int nlangs, lang_cur, lang_start = -1;
static const char *lang_name(int i) {
    static const struct { const char *code, *name; } names[] = {{"en", "English"}, {"de", "Deutsch"}, {"fr", "Fran\xc3\xa7" "ais"},
        {"es", "Espa\xc3\xb1ol"}, {"pl", "Polski"}, {"cz", "\xc4\x8c" "e\xc5\xa1tina"}, {"hu", "Magyar"}, {"tr", "T\xc3\xbcrk\xc3\xa7" "e"},
        {"ru", "\xd0\xa0\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9"}, {"cns", "Chinese (Simplified)"}, {"cnt", "Chinese (Traditional)"},
        {"it", "Italiano"}, {"pt", "Portugu\xc3\xaas"}, {"ja", "Japanese"}};
    if (i < 0 || i >= nlangs) return "English";
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) if (!strcmp(names[k].code, langs[i])) return names[k].name;
    return langs[i];
}
static void lang_path(char *p, size_t n) { const char *h = getenv("HOME"); snprintf(p, n, "%s/.mbwarband/language.txt", h ? h : "."); }
static void lang_load(void) {
    if (lang_start >= 0) return;
    nlangs = 0;
    snprintf(langs[nlangs++], sizeof langs[0], "en");
    DIR *d = opendir(LANG_DIR);
    for (struct dirent *e; d && (e = readdir(d)) && nlangs < 32;) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof langs[0] || !strcmp(e->d_name, "en")) continue;
        snprintf(langs[nlangs++], sizeof langs[0], "%s", e->d_name);
    }
    if (d) closedir(d);
    for (int i = 1; i < nlangs; i++)      /* sorted after en */
        for (int j = i + 1; j < nlangs; j++)
            if (strcmp(langs[i], langs[j]) > 0) { char t[16]; memcpy(t, langs[i], 16); memcpy(langs[i], langs[j], 16); memcpy(langs[j], t, 16); }
    char p[300], cur[16] = "en";
    lang_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (f) { if (fscanf(f, "%15s", cur) != 1) snprintf(cur, sizeof cur, "en"); fclose(f); }
    lang_cur = 0;
    for (int i = 0; i < nlangs; i++) if (!strcmp(langs[i], cur)) lang_cur = i;
    lang_start = lang_cur;
    fprintf(stderr, "[wn] launcher: %d languages, the game's is %s\n", nlangs, cur);
}
static void lang_save(void) {
    if (lang_start < 0 || lang_cur == lang_start) return;
    char p[300];
    lang_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (f) { fprintf(f, "%s", langs[lang_cur]); fclose(f); lang_start = lang_cur; fprintf(stderr, "[wn] launcher: language %s\n", langs[lang_cur]); }
}

static const char *lim_name(void) {
    static char t[16];
    if (!ctl_battle_limit()) return "No limit";
    snprintf(t, sizeof t, "%d", ctl_battle_limit());
    return t;
}
static int graphics(void) {
    static const char *const aa[3] = {"Off", "FXAA", "MSAA 4x"};
    static const char *const onoff[2] = {"Off", "On"};
    const int nrows = 6 + q_count();     /* anti-aliasing, texture smoothing, HD textures, FPS counter, battle size limit, the game's options, language */
    lang_load();
    int sel = 0;
    const int x0 = 64, y0 = 132, w = 760, rh = 42;
    for (;;) {
        background();
        header("Graphics", NULL);
        for (int i = 0; i < nrows; i++) {
            int y = y0 + i * rh;
            if (i == sel) { rrect(x0, y, w, rh - 4, 10, C_TILE_SEL, 0); rrect(x0, y, w, rh - 4, 10, C_ACCENT, 3); }
            int lang_row = i == nrows - 1;
            text(x0 + 20, y + 27, i == 0 ? "Anti-aliasing" : i == 1 ? "Texture smoothing" : i == 2 ? "HD textures" : i == 3 ? "FPS counter" : i == 4 ? "Battle size limit" : lang_row ? "Language" : q_label(i - 5), 24, C_TEXT);
            const char *val = i == 0 ? aa[ctl_aa()] : i == 1 ? onoff[ctl_tex_smooth()] : i == 2 ? (ctl_hd_available() ? onoff[ctl_hd()] : "Not on the card") :
                              i == 3 ? onoff[ctl_show_fps()] : i == 4 ? lim_name() : lang_row ? lang_name(lang_cur) : q_value(i - 5);
            uint32_t vc = i == sel ? C_ACCENT : C_DIM;
            int vw = text_w(val, 22);
            text_r(x0 + w - 44, y + 27, val, 22, vc);
            tri(x0 + w - 64 - vw, y + 19, 3, 7, vc);
            tri(x0 + w - 26, y + 19, 1, 7, vc);
        }
        int px = 872, pw = W - 64 - px;
        rrect(px, y0, pw, nrows * rh - 4, 18, C_TILE, 0);
        static const char *const help0[] = {"Smooths the stair-steps on", "edges (roofs, walls, poles).", "", "FXAA: cheap, a little softer.",
                                            "MSAA 4x: sharper, costs more", "of the GPU.", NULL};
        static const char *const help1[] = {"Distant fine textures (stone,", "roof tiles) shimmer less when", "you move; they get a little", "softer.", NULL};
        static const char *const help_lang[] = {"The language of the game's texts: the languages in the game's", "languages folder.", "", "Takes effect when the game starts.", NULL};
        static const char *const help_hd[] = {"The game's TexturesHD: sharper", "armour, horses, faces (up to", "2048 px), as on the PC. Uses", "more memory; loads a little", "longer. Needs the TexturesHD", "folder on the card.", NULL};
        static const char *const help_lim[] = {"Soldiers on the field at most.", "The rest of the armies come as", "reinforcements. Counts for mods", "whose battles are larger", "(Prophesy of Pendor: 530).", "Fewer: faster.", NULL};
        static const char *const help_fps[] = {"The number of frames per", "second in the corner of the", "screen while you play.", NULL};
        const char *const *help = sel == 3 ? help_fps : sel == 4 ? help_lim : sel == 0 ? help0 : sel == 1 ? help1 : sel == 2 ? help_hd : sel == nrows - 1 ? help_lang : q_help(sel - 5);
        text_wrap(px + 24, y0 + 50, pw - 48, help, 22, 34, C_DIM);
        static const char *const hp[] = {"B", "Back", "+", "Play"};
        hints(hp, 2);
        present();
        int k = next_key();
        if (k == K_TOUCH) {
            int r = (touch_y - y0) / rh;
            if (touch_x >= x0 && touch_x < x0 + w && touch_y >= y0 && r >= 0 && r < nrows) { sel = r; k = K_RIGHT; }
            else if (touch_y > H - 72) k = K_B;
            else continue;
        }
        if (k == K_UP) sel = sel > 0 ? sel - 1 : nrows - 1;
        else if (k == K_DOWN) sel = sel < nrows - 1 ? sel + 1 : 0;
        else if (k == K_LEFT || k == K_RIGHT || k == K_A) {
            int d = k == K_LEFT ? -1 : 1;
            if (sel == 0) ctl_set_aa(ctl_aa() + d);
            else if (sel == 1) ctl_set_tex_smooth(!ctl_tex_smooth());
            else if (sel == 2) { if (ctl_hd_available()) ctl_set_hd(!ctl_hd()); }
            else if (sel == 3) ctl_set_fps(!ctl_show_fps());
            else if (sel == 4) ctl_step_battle_limit(d);
            else if (sel == nrows - 1) { if (nlangs) lang_cur = (lang_cur + d + nlangs) % nlangs; }
            else q_step(sel - 5, d);
        } else if (k == K_B || k == K_QUIT) { ctl_save(); q_save(); lang_save(); return 0; }
        else if (k == K_PLUS) { ctl_save(); q_save(); lang_save(); return 1; }
    }
}

/* leave without starting the game (the launcher's B on its first screen) */
static void launcher_exit(void) {
    fprintf(stderr, "[wn] launcher: exit\n");
#ifdef __SWITCH__
    if (!script) {
        framebufferClose(&fb);
        plExit();
        extern void wnx_exit_process(int) __attribute__((noreturn));
        wnx_exit_process(0);
    }
#endif
}
static void home(void) {
    int sel = 0;
    for (;;) {
        background();
        /* the title: the game's name large, the port's line under it */
        text(64, 86, "Mount & Blade: Warband", 48, C_TEXT);
        text(66, 122, "for Nintendo Switch", 22, C_DIM);
        rect(48, 146, W - 96, 1, C_LINE);
        /* three tiles of one size on a grid; the picture in the upper part, the name centred under it */
        const int gap = 28, tw = (W - 128 - 2 * gap) / 3, th = 340, ty = 186;
        const char *const title[3] = {"Play", "Controls", "Graphics"};
        for (int i = 0; i < 3; i++) {
            int tx = 64 + i * (tw + gap), on = i == sel;
            if (on) rrect(tx - 6, ty - 6, tw + 12, th + 12, 28, C_ACCENT, 4);
            rrect(tx, ty, tw, th, 22, on ? C_TILE_SEL : C_TILE, 0);
            int icx = tx + tw / 2, icy = ty + 140;
            uint32_t ic = on ? C_ACCENT : C_TEXT;
            if (i == 0) {           /* a ring with a play triangle */
                circle(icx, icy, 72, ic);
                circle(icx, icy, 64, on ? C_TILE_SEL : C_TILE);
                tri(icx + 8, icy, 1, 34, ic);
            } else if (i == 1) {    /* the controller */
                draw_pad(icx, icy + 6, 0.72f, -1, ic, on ? C_TILE_SEL : C_TILE, ic);
            } else {                /* a picture frame: sky, sun and hills */
                rrect(icx - 86, icy - 62, 172, 124, 16, ic, 0);
                rrect(icx - 76, icy - 52, 152, 104, 10, on ? C_TILE_SEL : C_TILE, 0);
                circle(icx + 36, icy - 22, 14, ic);
                for (int j = 0; j <= 44; j++)
                    for (int x = -70; x <= 70; x++) {
                        float e1 = 44.0f - j - fabsf((float)(x + 24)) * 0.9f, e2 = 30.0f - j - fabsf((float)(x - 40)) * 0.8f;
                        float e = e1 > e2 ? e1 : e2;
                        if (e > -0.5f) blend(icx + x, icy + 48 - j, ic, e >= 0.5f ? 255 : (int)((e + 0.5f) * 255));
                    }
            }
            text_c(tx + tw / 2, ty + th - 42, title[i], 36, C_TEXT);
        }
        /* what is set */
        char line[240];
        static const char *const aa[3] = {"no anti-aliasing", "FXAA", "MSAA 4x"};
        snprintf(line, sizeof line, "%s   \xc2\xb7   %s%s", ctl_layout_name(ctl_layout()), aa[ctl_aa()], ctl_tex_smooth() ? ", texture smoothing" : "");
        text(64, ty + th + 60, line, 22, C_DIM);
        int nm = ctl_modules();
        if (nm > 1) {      /* the mod: up / down, or a touch on the line */
            snprintf(line, sizeof line, "Module: %s", ctl_module_name(ctl_module()));
            tri(76, ty + th + 88, 0, 7, C_ACCENT); tri(76, ty + th + 104, 2, 7, C_ACCENT);
            text(98, ty + th + 104, line, 26, C_TEXT);
        }
        static const char *const hp[] = {"B", "Exit", "A", "Select", "+", "Play"};
        hints(hp, 3);
        present();
        int k = next_key();
        if (k == K_TOUCH) {
            for (int i = 0; i < 3; i++) {
                int tx = 64 + i * (tw + gap);
                if (touch_x >= tx && touch_x < tx + tw && touch_y >= ty && touch_y < ty + th) { sel = i; k = K_A; }
            }
        }
        if (nm > 1 && (k == K_UP || k == K_DOWN || (k == K_TOUCH && touch_y > ty + th + 70 && touch_y <= H - 72))) {
            ctl_set_module((ctl_module() + (k == K_UP ? nm - 1 : 1)) % nm);
            ctl_save();
            continue;
        }
        if (k == K_B) { launcher_exit(); return; }      /* B on the first screen: back to the homebrew menu */
        if (k == K_LEFT || k == K_UP) sel = sel > 0 ? sel - 1 : 0;
        else if (k == K_RIGHT || k == K_DOWN) sel = sel < 2 ? sel + 1 : 2;
        else if (k == K_PLUS || (k == K_A && sel == 0) || k == K_QUIT) return;
        else if (k == K_A && sel == 1) { if (controls()) return; }
        else if (k == K_A && sel == 2) { if (graphics()) return; }
    }
}

void wnx_launcher(void) {
    script = getenv("WN_LAUNCHER_TEST");
#ifndef __SWITCH__
    if (!script) return;
    const char *fp = getenv("WN_LAUNCHER_FONT");
    FILE *f = fopen(fp ? fp : "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "rb");
    static uint8_t *ttf;
    if (f) { fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); ttf = malloc((size_t)n); if (fread(ttf, 1, (size_t)n, f) != (size_t)n) {} fclose(f); }
    font_ok = ttf && stbtt_InitFont(&font, ttf, stbtt_GetFontOffsetForIndex(ttf, 0));
#else
    if (getenv("WN_NO_LAUNCHER")) return;
    PlFontData fd;
    if (R_SUCCEEDED(plInitialize(PlServiceType_User)) && R_SUCCEEDED(plGetSharedFontByType(&fd, PlSharedFontType_Standard)))
        font_ok = stbtt_InitFont(&font, fd.address, stbtt_GetFontOffsetForIndex(fd.address, 0));
    if (!script) {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad);
        hidInitializeTouchScreen();
        if (R_FAILED(framebufferCreate(&fb, nwindowGetDefault(), W, H, PIXEL_FORMAT_RGBA_8888, 2))) { fprintf(stderr, "[wn] launcher: no framebuffer\n"); return; }
        framebufferMakeLinear(&fb);
    }
#endif
    fbuf = malloc((size_t)W * H * 4);
    fprintf(stderr, "[wn] launcher (font %s)\n", font_ok ? "ok" : "missing");
    home();
#ifdef __SWITCH__
    if (!script) framebufferClose(&fb);
    plExit();
#endif
    free(fbuf);
    fbuf = NULL;
    for (int i = 0; i < GC; i++) { if (gcache[i].bm) free(gcache[i].bm); gcache[i].bm = NULL; }
    fprintf(stderr, "[wn] launcher: playing with %s\n", ctl_layout_name(ctl_layout()));
}
