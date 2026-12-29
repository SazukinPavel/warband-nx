/* The game's own quality options in the launcher (wn_nx_launcher.c, Graphics): read from and written to
 * $HOME/.mbwarband/rgl_config.txt, the file the game's Video Options use, so a change made in the game shows here
 * and the other way round. Only the lines of these keys are touched; a value the game has that is none of the
 * choices here shows as "Custom" until changed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct { const char *label, *key; int n; const char *names[4], *values[4]; const char *help[7]; } qrow;
static const qrow rows[] = {
    {"Character detail", "character_detail", 3, {"Low", "Medium", "High"}, {"0.2500", "0.5000", "1.0000"},
     {"How detailed soldiers are", "at a distance (the game's", "Character Detail slider).", "Lower: faster in big battles.", NULL}},
    {"Character shadows", "enable_character_shadows", 2, {"Off", "On"}, {"0", "1"},
     {"Shadows of soldiers and", "horses on the ground.", "Off: faster in big battles.", NULL}},
    {"Environment shadows", "enable_environment_shadows", 2, {"Off", "On"}, {"0", "1"},
     {"Shadows of buildings, trees", "and the land.", NULL}},
    {"Grass density", "grass_density", 4, {"Off", "Low", "Medium", "High"}, {"0", "25", "50", "100"},
     {"How much grass is drawn", "(the game's Grass Density).", NULL}},
    {"Fallen soldiers kept", "number_of_corpses", 4, {"0", "3", "10", "40"}, {"0", "3", "10", "40"},
     {"How many bodies stay on the", "field (the game's Number of", "Corpses). Fewer: faster.", NULL}},
    {"Falling physics", "number_of_ragdolls", 4, {"Off", "3 bodies", "10 bodies", "No limit"}, {"0", "3", "10", "99"},
     {"Bodies that fall by physics", "at the same time (the game's", "Number of Ragdolls). Off: they", "play a falling animation;", "faster in big battles.", NULL}},
};
#define NQ (int)(sizeof rows / sizeof rows[0])
static int cur[NQ], changed[NQ];      /* cur: index of the choice, -1 = the game's own value (Custom) */
static int loaded;

static void path(char *p, size_t n) {
    const char *h = getenv("HOME");
    snprintf(p, n, "%s/.mbwarband/rgl_config.txt", h ? h : ".");
}
static void load(void) {
    if (loaded) return;
    loaded = 1;
    for (int i = 0; i < NQ; i++) cur[i] = -1;
    char p[320], l[256];
    path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    while (fgets(l, sizeof l, f)) {
        char k[64];
        float v;
        if (sscanf(l, " %63[a-z_0-9] = %f", k, &v) != 2) continue;
        for (int i = 0; i < NQ; i++) {
            if (strcmp(k, rows[i].key)) continue;
            for (int c = 0; c < rows[i].n; c++) if (fabsf(v - (float)atof(rows[i].values[c])) < 1e-3f) cur[i] = c;
        }
    }
    fclose(f);
}

int q_count(void) { return NQ; }
const char *q_label(int i) { return rows[i].label; }
const char *const *q_help(int i) { return rows[i].help; }
const char *q_value(int i) { load(); return cur[i] < 0 ? "Custom" : rows[i].names[cur[i]]; }
void q_step(int i, int d) {
    load();
    int n = rows[i].n;
    cur[i] = cur[i] < 0 ? (d > 0 ? 0 : n - 1) : (cur[i] + d + n) % n;
    changed[i] = 1;
}

/* the changed keys written into the game's file (the rest of it as it was; a key it lacks is added) */
void q_save(void) {
    int any = 0;
    for (int i = 0; i < NQ; i++) any |= changed[i] && cur[i] >= 0;
    if (!any) return;
    char p[320], l[256];
    path(p, sizeof p);
    FILE *f = fopen(p, "r");
    size_t cap = 1 << 14, len = 0;
    char *out = malloc(cap);
    int done[NQ] = {0};
    if (f) {
        while (fgets(l, sizeof l, f)) {
            char k[64];
            const char *put = l;
            char repl[128];
            if (sscanf(l, " %63[a-z_0-9] =", k) == 1)
                for (int i = 0; i < NQ; i++)
                    if (changed[i] && cur[i] >= 0 && !strcmp(k, rows[i].key)) {
                        snprintf(repl, sizeof repl, "%s = %s\n", rows[i].key, rows[i].values[cur[i]]);
                        put = repl; done[i] = 1;
                    }
            size_t n = strlen(put);
            if (len + n + 1 > cap) out = realloc(out, cap *= 2);
            memcpy(out + len, put, n); len += n;
        }
        fclose(f);
    }
    for (int i = 0; i < NQ; i++)
        if (changed[i] && cur[i] >= 0 && !done[i]) {
            if (len + 160 > cap) out = realloc(out, cap *= 2);
            len += (size_t)snprintf(out + len, 160, "\n%s = %s\n", rows[i].key, rows[i].values[cur[i]]);
        }
    f = fopen(p, "w");
    if (f) { fwrite(out, 1, len, f); fclose(f); }
    free(out);
    for (int i = 0; i < NQ; i++) changed[i] = 0;
    fprintf(stderr, "[wn] quality options written to %s\n", p);
}
