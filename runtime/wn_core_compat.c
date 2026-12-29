/* General engine fallback for missing base materials when a module overrides
 * CommonRes/core_materials.brf with an older (pre-1.174) version.
 *
 * Verified mechanism in mb_warband_linux / lifted code:
 *   - Application::OneTimeSceneInit() (0xf4dbb0) and module init (0xec9e10) iterate over
 *     {core_shaders, core_textures, core_materials, core_ui_meshes, core_pictures}.
 *     If Resource/<name>.brf exists in the active module, the engine calls
 *       rglResource_manager::process_stream(&rgl_rm, name, 1, 0)   (0xe3fcc0)
 *     and skips CommonRes/<name>.brf completely.
 *   - rglResource_manager::get_material (0xe35d80) searches rm->materials (rm + 0x4d8..0x4e0)
 *     front-to-back using rglString::same_as (0xdebc90, exact length + strcmp).
 *   - rglResource_manager::create_resources_from_stream (0xe3cb10) is called ONLY by
 *     process_stream (0xe3fcc0), taking an rglIO_binary_stream (vtable 0x141bd50) backed by
 *     an in-memory rglString buffer at stream + 0xb0.
 *
 * Behavior:
 *   - Native and mods without Resource/core_materials.brf (rdx != 1): single branch, untouched.
 *   - Newer/complete mods overriding core_materials.brf (0 missing entries): no materials added,
 *     no textures/shaders touched, untouched.
 *   - Older mods missing base materials from CommonRes/core_materials.brf: loads the mod's BRF
 *     first (mod materials stay first and take priority), builds a minimal in-memory BRF holding
 *     ONLY the missing base material records verbatim, and feeds it to the original
 *     create_resources_from_stream() with is_mod=1 so unload_current_module() (0xe42680) removes
 *     both the fallback materials and their chunk array cleanly on module unload.
 *
 * No mod-specific checks, no hardcoded material names, no duplicate material entries. */
#define _GNU_SOURCE
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "wn_decls.h"
#include "wn_rt.h"

#define RM_MATERIALS_BEG    0x4d8ull
#define RM_MATERIALS_END    0x4e0ull

#define RGL_STR_SIZE        0x98u
#define RGL_STR_DATA        0x08ull
#define RGL_STR_LEN         0x14ull

#define RGL_STREAM_SIZE     0x160u
#define RGL_STREAM_VT_BASE  0x141bc48ull
#define RGL_STREAM_VT_BIN   0x141bd50ull
#define RGL_STREAM_NAME     0x08ull
#define RGL_STREAM_F_A0     0xa0ull
#define RGL_STREAM_F_A4     0xa4ull
#define RGL_STREAM_F_A8     0xa8ull
#define RGL_STREAM_F_AC     0xacull
#define RGL_STREAM_BUF      0xb0ull
#define RGL_STREAM_BUF_DATA (RGL_STREAM_BUF + RGL_STR_DATA)
#define RGL_STREAM_BUF_LEN  (RGL_STREAM_BUF + RGL_STR_LEN)
#define RGL_STREAM_FP       0x148ull
#define RGL_STREAM_CLOSED   0x150ull

#define CORE_MAT_NAME       "core_materials"
#define CORE_MAT_NAME_LEN   14u
#define CORE_MAT_REL_PATH   "CommonRes/core_materials.brf"
#define CORE_MAT_MAX_BYTES  (4u * 1024u * 1024u)

typedef struct {
    const uint8_t *name;
    uint32_t name_len;
    size_t off;
    size_t len;
} brf_mat_rec_t;

static int ascii_ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
    }
    return 1;
}

static int rd_u32(const uint8_t *buf, size_t sz, size_t *pos, uint32_t *out) {
    if (*pos > sz || sz - *pos < 4) return 0;
    memcpy(out, buf + *pos, 4);
    *pos += 4;
    return 1;
}

static int rd_str(const uint8_t *buf, size_t sz, size_t *pos, const uint8_t **ptr, uint32_t *len) {
    uint32_t n = 0;
    if (!rd_u32(buf, sz, pos, &n)) return 0;
    if (n > sz - *pos) return 0;
    if (ptr) *ptr = buf + *pos;
    if (len) *len = n;
    *pos += n;
    return 1;
}

static int skip_bytes(size_t sz, size_t *pos, size_t n) {
    if (n > sz - *pos) return 0;
    *pos += n;
    return 1;
}

static void wr_u32(uint8_t *buf, size_t *pos, uint32_t v) {
    memcpy(buf + *pos, &v, 4);
    *pos += 4;
}

static void wr_str(uint8_t *buf, size_t *pos, const char *s, uint32_t n) {
    wr_u32(buf, pos, n);
    memcpy(buf + *pos, s, n);
    *pos += n;
}

static int rm_has_material(uint64_t rm, const uint8_t *name, uint32_t name_len) {
    if (!name || name_len == 0) return 0;
    uint64_t beg = LD64(rm + RM_MATERIALS_BEG);
    uint64_t end = LD64(rm + RM_MATERIALS_END);
    if (end < beg || ((end - beg) & 7ull)) return 0;
    for (uint64_t p = beg; p < end; p += 8) {
        uint64_t mat = LD64(p);
        if (!mat) continue;
        uint32_t mlen = LD32(mat + RGL_STR_DATA + RGL_STR_LEN);
        if (mlen != name_len) continue;
        const char *mdata = (const char *)(uintptr_t)LD64(mat + RGL_STR_DATA + RGL_STR_DATA);
        if (mdata && memcmp(mdata, name, name_len) == 0) return 1;
    }
    return 0;
}

static int list_has_name(const brf_mat_rec_t *recs, size_t n, const uint8_t *name, uint32_t name_len) {
    for (size_t i = 0; i < n; i++) {
        if (recs[i].name_len == name_len && memcmp(recs[i].name, name, name_len) == 0)
            return 1;
    }
    return 0;
}

/* Parse CommonRes/core_materials.brf and collect missing base material records.
 * Returns 1 on valid parse (even if *out_n == 0), 0 on unexpected format/error. */
static int collect_missing_materials(uint64_t rm, const uint8_t *buf, size_t sz,
                                     brf_mat_rec_t **out_recs, size_t *out_n, size_t *out_payload_bytes) {
    brf_mat_rec_t *recs = NULL;
    size_t n = 0, cap = 0, payload = 0;
    size_t pos = 0;
    int saw_end = 0;

    while (pos < sz) {
        const uint8_t *tag = NULL;
        uint32_t tag_len = 0;
        if (!rd_str(buf, sz, &pos, &tag, &tag_len)) goto fail;

        if (tag_len == 6 && memcmp(tag, "rfver ", 6) == 0) {
            uint32_t ver = 0;
            if (!rd_u32(buf, sz, &pos, &ver) || ver != 1u) goto fail;
        } else if (tag_len == 8 && memcmp(tag, "material", 8) == 0) {
            uint32_t cnt = 0;
            if (!rd_u32(buf, sz, &pos, &cnt)) goto fail;
            for (uint32_t i = 0; i < cnt; i++) {
                size_t rec_start = pos;
                const uint8_t *name = NULL;
                uint32_t name_len = 0;
                uint32_t flags = 0;
                if (!rd_str(buf, sz, &pos, &name, &name_len)) goto fail;
                if (!rd_u32(buf, sz, &pos, &flags)) goto fail;
                (void)flags;
                if (!rd_str(buf, sz, &pos, NULL, NULL)) goto fail; /* shader */
                for (int t = 0; t < 5; t++) {
                    if (!rd_str(buf, sz, &pos, NULL, NULL)) goto fail; /* texture[t] */
                }
                if (!skip_bytes(sz, &pos, 16)) goto fail; /* spec_coef, r, g, b */
                size_t rec_len = pos - rec_start;

                if (name_len == 0) continue;
                if (rm_has_material(rm, name, name_len)) continue;
                if (list_has_name(recs, n, name, name_len)) continue;

                if (n == cap) {
                    size_t ncap = cap ? cap * 2 : 16;
                    brf_mat_rec_t *nr = (brf_mat_rec_t *)realloc(recs, ncap * sizeof(*nr));
                    if (!nr) goto fail;
                    recs = nr;
                    cap = ncap;
                }
                recs[n].name = name;
                recs[n].name_len = name_len;
                recs[n].off = rec_start;
                recs[n].len = rec_len;
                n++;
                payload += rec_len;
            }
        } else if (tag_len == 3 && memcmp(tag, "end", 3) == 0) {
            saw_end = 1;
            break;
        } else {
            goto fail;
        }
    }

    if (!saw_end) goto fail;
    *out_recs = recs;
    *out_n = n;
    *out_payload_bytes = payload;
    return 1;

fail:
    free(recs);
    return 0;
}

/* the engine reads a BRF made here as if it came from the file `path` */
static int feed_brf(uint64_t rm, const uint8_t *out_buf, size_t wp, const char *path, uint64_t rsp) {
    /* Build an in-memory rglIO_binary_stream matching process_stream (0xe3fcc0). */
    _Alignas(16) uint8_t stream[RGL_STREAM_SIZE];
    _Alignas(16) uint8_t path_str[RGL_STR_SIZE];
    memset(stream, 0, sizeof(stream));
    uint64_t saddr = (uint64_t)(uintptr_t)stream;
    uint64_t paddr = (uint64_t)(uintptr_t)path_str;

    f_deb9a0(saddr + RGL_STREAM_NAME, rsp - 8);
    f_deb9a0(saddr + RGL_STREAM_BUF, rsp - 8);
    ST32(saddr + RGL_STREAM_F_A0, 0);
    ST8(saddr + RGL_STREAM_F_A4, 0);
    ST32(saddr + RGL_STREAM_F_A8, 0);
    ST8(saddr + RGL_STREAM_F_AC, 1);
    ST64(saddr + RGL_STREAM_FP, 0);
    ST8(saddr + RGL_STREAM_CLOSED, 0);
    ST64(saddr, S(RGL_STREAM_VT_BIN));

    f_debbc0(saddr + RGL_STREAM_NAME, (uint64_t)(uintptr_t)path, rsp - 8);
    /* Allocate via engine's rglString allocator so f_deba90 frees it with matching allocator. */
    f_deb7a0(saddr + RGL_STREAM_BUF, (uint64_t)(uint32_t)wp, rsp - 8);
    uint8_t *dst = (uint8_t *)(uintptr_t)LD64(saddr + RGL_STREAM_BUF_DATA);
    if (!dst) {
        ST64(saddr, S(RGL_STREAM_VT_BASE));
        f_deba90(saddr + RGL_STREAM_BUF, rsp - 8);
        f_deba90(saddr + RGL_STREAM_NAME, rsp - 8);
        return 0;
    }
    memcpy(dst, out_buf, wp);
    dst[wp] = 0;
    ST32(saddr + RGL_STREAM_BUF_LEN, (uint32_t)wp);

    f_deb9d0(paddr, (uint64_t)(uintptr_t)path, rsp - 8);
    /* Mark as module resource (is_mod=1) so unload_current_module removes fallback entries
     * alongside the module's own core_materials.brf without shadowing a subsequent module load. */
    int32_t is_mod = 1;
    f_e3cb10(rm, saddr, paddr, (uint64_t)(uintptr_t)&is_mod, 0, 0, rsp - 8);

    f_deba90(paddr, rsp - 8);
    ST8(saddr + RGL_STREAM_CLOSED, 1);
    ST64(saddr, S(RGL_STREAM_VT_BASE));
    f_deba90(saddr + RGL_STREAM_BUF, rsp - 8);
    f_deba90(saddr + RGL_STREAM_NAME, rsp - 8);
    return 1;
}

static void load_missing_base_core_materials(uint64_t rm, uint64_t rsp) {
    const char *base_dir = (const char *)(uintptr_t)f_ebc8d0(rsp - 8);
    char base_path[512];
    int pn = snprintf(base_path, sizeof(base_path), "%s%s",
                      base_dir ? base_dir : "", CORE_MAT_REL_PATH);
    if (pn <= 0 || (size_t)pn >= sizeof(base_path)) return;

    FILE *fp = (FILE *)(uintptr_t)f_ebc740((uint64_t)(uintptr_t)base_path,
                                           (uint64_t)(uintptr_t)"rb", rsp - 8).rax;
    if (!fp) return;

    uint64_t raw_sz64 = f_e685f0((uint64_t)(uintptr_t)fp, rsp - 8);
    if (raw_sz64 == 0 || raw_sz64 > CORE_MAT_MAX_BYTES) {
        fclose(fp);
        return;
    }
    size_t raw_sz = (size_t)raw_sz64;
    uint8_t *raw_buf = (uint8_t *)malloc(raw_sz);
    if (!raw_buf) {
        fclose(fp);
        return;
    }
    size_t got = fread(raw_buf, 1, raw_sz, fp);
    fclose(fp);
    if (got != raw_sz) {
        free(raw_buf);
        return;
    }

    brf_mat_rec_t *recs = NULL;
    size_t missing_n = 0, payload_bytes = 0;
    if (!collect_missing_materials(rm, raw_buf, raw_sz, &recs, &missing_n, &payload_bytes)) {
        fprintf(stderr, "[wn] compat: could not parse %s; skipping base material fallback\n",
                base_path);
        free(raw_buf);
        return;
    }
    if (missing_n == 0) {
        free(recs);
        free(raw_buf);
        return;
    }

    /* Minimal valid BRF: "rfver " (14B) + "material" + count (16B) + records + "end" (7B). */
    size_t out_sz = 14u + 16u + payload_bytes + 7u;
    if (out_sz > CORE_MAT_MAX_BYTES) {
        free(recs);
        free(raw_buf);
        return;
    }
    uint8_t *out_buf = (uint8_t *)malloc(out_sz);
    if (!out_buf) {
        free(recs);
        free(raw_buf);
        return;
    }

    size_t wp = 0;
    wr_str(out_buf, &wp, "rfver ", 6);
    wr_u32(out_buf, &wp, 1u);
    wr_str(out_buf, &wp, "material", 8);
    wr_u32(out_buf, &wp, (uint32_t)missing_n);
    for (size_t i = 0; i < missing_n; i++) {
        memcpy(out_buf + wp, raw_buf + recs[i].off, recs[i].len);
        wp += recs[i].len;
    }
    wr_str(out_buf, &wp, "end", 3);

    /* Format log list before freeing recs/raw_buf. */
    char names_log[512];
    size_t lp = 0;
    names_log[0] = '\0';
    for (size_t i = 0; i < missing_n; i++) {
        if (i > 0 && lp + 2 < sizeof(names_log)) {
            names_log[lp++] = ',';
            names_log[lp++] = ' ';
        }
        size_t avail = (lp < sizeof(names_log) - 1) ? (sizeof(names_log) - 1 - lp) : 0;
        if (recs[i].name_len > avail) {
            if (avail >= 3) {
                memcpy(names_log + lp, "...", 3);
                lp += 3;
            }
            break;
        }
        memcpy(names_log + lp, recs[i].name, recs[i].name_len);
        lp += recs[i].name_len;
        names_log[lp] = '\0';
    }
    names_log[lp] = '\0';

    free(recs);
    free(raw_buf);

    int fed = feed_brf(rm, out_buf, wp, base_path, rsp);
    free(out_buf);
    if (!fed) return;

    fprintf(stderr, "[wn] compat: added %zu missing base material(s) from %s: %s\n",
            missing_n, base_path, names_log);
}

/* ---------------------------------------------------------------- materials for the game's own models
 * A mod whose module.ini loads models of the game (load_resource = tree_f) but materials of its own instead of the game's
 * (load_mod_resource = native.materials, made for an older version) leaves the models without the materials that came
 * later: they are drawn with the default one, white (Star Wars Conquest: the trees tree_a01.., 166 materials; the
 * original game does the same). Before a file of the game is read, the materials of CommonRes/materials.brf that it
 * names and nobody has loaded are added, with their entries of CommonRes/textures.brf. A material the mod brings
 * later goes before the one added here. Modules that load the game's materials: nothing is missing, nothing is read. */
#define RM_TEXTURES_BEG 0x478ull
#define RM_TEXTURES_END 0x480ull
typedef struct { const uint8_t *name, *rec; uint32_t name_len, rec_len; const uint8_t *tex[5]; uint32_t tex_len[5]; } bmat;
static bmat *bm; static size_t nbm;                                       /* CommonRes/materials.brf */
static struct { const uint8_t *name; uint32_t len; uint32_t flags; } *bt; static size_t nbt;      /* CommonRes/textures.brf */
static int base_state;                                                    /* 0 not read, 1 ready, -1 unusable */
#define HN 2048
static int16_t bhash[HN];                                                 /* name -> bm index + 1, open addressing */
static uint32_t hname(const uint8_t *s, uint32_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ *s++) * 16777619u; return h; }

static uint8_t *read_common(const char *name, size_t *n, uint64_t rsp) {
    const char *dir = (const char *)(uintptr_t)f_ebc8d0(rsp - 8);
    char path[600];
    if ((size_t)snprintf(path, sizeof path, "%sCommonRes/%s.brf", dir ? dir : "", name) >= sizeof path) return NULL;
    FILE *f = (FILE *)(uintptr_t)f_ebc740((uint64_t)(uintptr_t)path, (uint64_t)(uintptr_t)"rb", rsp - 8).rax;
    if (!f) return NULL;
    size_t sz = (size_t)f_e685f0((uint64_t)(uintptr_t)f, rsp - 8);
    uint8_t *b = sz && sz < (256u << 20) ? malloc(sz) : NULL;
    if (b && fread(b, 1, sz, f) != sz) { free(b); b = NULL; }
    fclose(f);
    *n = sz;
    return b;
}
static int base_lists(uint64_t rsp) {
    if (base_state) return base_state > 0;
    base_state = -1;
    size_t ms, ts, p = 0, q = 0; const uint8_t *t; uint32_t tl, cnt = 0, ver;
    uint8_t *m = read_common("materials", &ms, rsp), *x = m ? read_common("textures", &ts, rsp) : NULL;      /* both kept: the lists point into them */
    if (!x || !rd_str(m, ms, &p, &t, &tl) || tl != 6 || memcmp(t, "rfver ", 6) || !rd_u32(m, ms, &p, &ver) || ver != 1 ||
        !rd_str(m, ms, &p, &t, &tl) || tl != 8 || memcmp(t, "material", 8) || !rd_u32(m, ms, &p, &cnt) || cnt > HN / 2) goto bad;
    bm = calloc(cnt, sizeof *bm);
    if (!bm) goto bad;
    for (nbm = 0; nbm < cnt; nbm++) {
        bmat *b = &bm[nbm]; size_t at = p; uint32_t fl;
        if (!rd_str(m, ms, &p, &b->name, &b->name_len) || !rd_u32(m, ms, &p, &fl) || !rd_str(m, ms, &p, NULL, NULL)) goto bad;
        for (int k = 0; k < 5; k++) if (!rd_str(m, ms, &p, &b->tex[k], &b->tex_len[k])) goto bad;
        if (!skip_bytes(ms, &p, 16)) goto bad;
        b->rec = m + at; b->rec_len = (uint32_t)(p - at);
        uint32_t h = hname(b->name, b->name_len) % HN;
        while (bhash[h]) h = (h + 1) % HN;
        bhash[h] = (int16_t)(nbm + 1);
    }
    if (!rd_str(x, ts, &q, &t, &tl) || tl != 6 || !rd_u32(x, ts, &q, &ver) || ver != 1 || !rd_str(x, ts, &q, &t, &tl) || tl != 7 ||
        memcmp(t, "texture", 7) || !rd_u32(x, ts, &q, &cnt) || cnt > 100000) goto bad;
    bt = calloc(cnt ? cnt : 1, sizeof *bt);
    if (!bt) goto bad;
    for (nbt = 0; nbt < cnt; nbt++) if (!rd_str(x, ts, &q, &bt[nbt].name, &bt[nbt].len) || !rd_u32(x, ts, &q, &bt[nbt].flags)) goto bad;
    base_state = 1;
    return 1;
bad:
    fprintf(stderr, "[wn] compat: CommonRes/materials.brf or textures.brf not read, the mod's models stay as they are\n");
    return 0;
}
static int rm_has_texture(uint64_t rm, const uint8_t *name, uint32_t len) {
    for (uint64_t p = LD64(rm + RM_TEXTURES_BEG), e = LD64(rm + RM_TEXTURES_END); p < e; p += 8) {
        uint64_t t = LD64(p);
        if (!t || LD32(t + RGL_STR_DATA + RGL_STR_LEN) != len) continue;
        const char *d = (const char *)(uintptr_t)LD64(t + RGL_STR_DATA + RGL_STR_DATA);
        if (d && !strncasecmp(d, (const char *)name, len)) return 1;
    }
    return 0;
}

/* those added here, for hiding them while a file of the mod is read */
static struct { uint64_t mat; uint8_t first; uint8_t off; } added[HN / 2];
static size_t nadded;
static uint64_t mat_name(uint64_t mat) { return LD64(mat + RGL_STR_DATA + RGL_STR_DATA); }
static void added_hide(void) {
    for (size_t i = 0; i < nadded; i++) if (!added[i].off) ST8(mat_name(added[i].mat), 1);
}
static void added_show(uint64_t rm) {
    for (size_t i = 0; i < nadded; i++) {
        if (added[i].off) continue;
        uint64_t n = mat_name(added[i].mat); uint8_t name[256]; uint32_t len = LD32(added[i].mat + RGL_STR_DATA + RGL_STR_LEN);
        if (len >= sizeof name) continue;
        memcpy(name, (const void *)(uintptr_t)n, len); name[0] = added[i].first;
        if (rm_has_material(rm, name, len)) added[i].off = 1;      /* the mod has brought its own: that one from now on */
        else ST8(n, added[i].first);
    }
}

static void base_materials_for(uint64_t rm, const char *res, uint64_t rsp) {
    if (!base_lists(rsp)) return;
    static uint8_t need[HN / 2], miss[HN / 2];
    size_t left = 0;
    for (size_t i = 0; i < nbm; i++) left += miss[i] = !rm_has_material(rm, bm[i].name, bm[i].name_len);
    if (!left) return;
    size_t sz = 0, n = 0, bytes = 0;
    uint8_t *f = read_common(res, &sz, rsp);
    if (!f) return;
    memset(need, 0, sizeof need);
    for (size_t p = 0; p + 4 < sz; p++) {      /* names are written as a length and the letters */
        if (f[p + 1] | f[p + 2] | f[p + 3] || f[p] < 2 || p + 4 + f[p] > sz) continue;
        uint32_t len = f[p];
        for (uint32_t h = hname(f + p + 4, len) % HN; bhash[h]; h = (h + 1) % HN) {
            size_t i = (size_t)bhash[h] - 1;
            if (bm[i].name_len != len || memcmp(bm[i].name, f + p + 4, len)) continue;
            if (miss[i] && !need[i]) { need[i] = 1; n++; bytes += bm[i].rec_len; }
            break;
        }
    }
    free(f);
    if (!n) return;
    size_t ntex = 0, tb = 0;
    uint8_t *tex = calloc(nbt ? nbt : 1, 1);
    for (size_t i = 0; tex && i < nbm; i++) if (need[i])
        for (int k = 0; k < 5; k++)
            for (size_t j = 0; j < nbt; j++) {      /* "tree_new_a" is the texture "tree_new_a.dds" */
                uint32_t l = bm[i].tex_len[k];
                if (tex[j] || bt[j].len < l || strncasecmp((const char *)bt[j].name, (const char *)bm[i].tex[k], l) ||
                    !(bt[j].len == l || (bt[j].len == l + 4 && !strncasecmp((const char *)bt[j].name + l, ".dds", 4)))) continue;
                if (!rm_has_texture(rm, bt[j].name, bt[j].len)) { tex[j] = 1; ntex++; tb += 8 + bt[j].len; }
            }
    uint8_t *o = malloc(64 + tb + bytes);
    size_t w = 0;
    if (!o || !tex) { free(o); free(tex); return; }
    wr_str(o, &w, "rfver ", 6); wr_u32(o, &w, 1);
    if (ntex) {
        wr_str(o, &w, "texture", 7); wr_u32(o, &w, (uint32_t)ntex);
        for (size_t j = 0; j < nbt; j++) if (tex[j]) { wr_str(o, &w, (const char *)bt[j].name, bt[j].len); wr_u32(o, &w, bt[j].flags); }
    }
    wr_str(o, &w, "material", 8); wr_u32(o, &w, (uint32_t)n);
    for (size_t i = 0; i < nbm; i++) if (need[i]) { memcpy(o + w, bm[i].rec, bm[i].rec_len); w += bm[i].rec_len; }
    wr_str(o, &w, "end", 3);
    uint64_t was = (LD64(rm + RM_MATERIALS_END) - LD64(rm + RM_MATERIALS_BEG)) / 8;
    int ok = feed_brf(rm, o, w, "CommonRes/materials.brf", rsp);
    free(o); free(tex);
    if (!ok) return;
    for (uint64_t p = LD64(rm + RM_MATERIALS_BEG) + 8 * was, e = LD64(rm + RM_MATERIALS_END); p < e && nadded < sizeof added / sizeof added[0]; p += 8) {
        uint64_t m = LD64(p);
        added[nadded].mat = m; added[nadded].first = LD8(mat_name(m)); added[nadded++].off = 0;
    }
    fprintf(stderr, "[wn] compat: %s: %zu materials and %zu textures of the game added, the mod does not load them\n", res, n, ntex);
}

uint64_t __real_f_e3fcc0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp);
uint64_t __wrap_f_e3fcc0(uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t rcx, uint64_t r8, uint64_t rsp) {
    static int off = -1;
    if (off < 0) off = getenv("WN_NO_BASE_MATERIALS") != NULL;
    const char *res = rsi ? (const char *)(uintptr_t)LD64(rsi + RGL_STR_DATA) : NULL;
    int mod_file = (uint32_t)rdx == 1u;
    if (!off && res && !mod_file && strncasecmp(res, "core_", 5) && strcasecmp(res, "materials") && !strcasestr(res, "texture") && !strcasestr(res, "shader"))
        base_materials_for(rdi, res, rsp);
    if (mod_file || (res && !strcasecmp(res, "materials"))) added_hide();
    uint64_t ret = __real_f_e3fcc0(rdi, rsi, rdx, rcx, r8, rsp);
    if (mod_file || (res && !strcasecmp(res, "materials"))) added_show(rdi);
    if ((uint32_t)rdx == 1u && (uint32_t)rcx == 0u && rsi != 0) {
        uint32_t nlen = LD32(rsi + RGL_STR_LEN);
        const char *ndata = (const char *)(uintptr_t)LD64(rsi + RGL_STR_DATA);
        if (nlen == CORE_MAT_NAME_LEN && ndata && ascii_ieq_n(ndata, CORE_MAT_NAME, CORE_MAT_NAME_LEN)) {
            load_missing_base_core_materials(rdi, rsp);
        }
    }
    return ret;
}
