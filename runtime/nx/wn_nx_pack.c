/* Game files from two big files instead of thousands of small ones: an open on the SD card costs ~2 ms whatever
 * the size. The start opened 524 .glsl files (1040 ms), every scene change 62 more (~120 ms), every battle or scene
 * load 500-600 .dds (1.0-1.2 s) and ~110 .brf (0.1 s). tools/nxpack.py makes, next to the game:
 *   glsl.pack  the .glsl of GLShaders, GLShadersOptimized (1.7 MB): read whole at the first .glsl open, served from memory;
 *   data.pack  the .dds of Textures, the .brf of CommonRes, the .ogg/.wav of Sounds (515 MB): opened once, each
 *              file read from it at its offset (the save load opened ~690 sounds).
 * wn_nx_iotime.c asks here (wnx_pack_path) before opening; a file a pack holds is opened on the "wnpk:" device
 * below instead. No pack, or a file it does not hold: everything as before.
 *   dataz.pack data.pack with the files zstd-compressed (tools/nxpackz.py, 275 MB): taken instead of data.pack when on
 *              the card; a compressed file is unpacked whole at its open, on three cores (unpack() below). It reads
 *              half the bytes from the card (~55 MB/s), the start read ~500 MB.
 *   Modules/<mod>/mod.pack  (tools/nxmodpack.py) the same for a mod's own Textures, Resource and Sounds, optional: a mod's
 *              start opened ~2000 textures twice in a folder of 2000 files, one a frame, ~16 ms each (Pendor, 12-23).
 *              Not used when the mod's module.ini is not the one it was made with (the mod was updated).
 * Pack: "WNPK", u32 count, u32 end of the table, count x {u32 offset, u32 size, u16 name length, name}, the files.
 * "WNPZ": the same with u32 stored size after the size (stored size != size: zstd frames, see unpack()).
 * Names are paths below the game folder in lower case; the game's path is brought to the same form (no "sdmc:",
 * no game folder, no "./" in front). */
#define _GNU_SOURCE        /* strcasestr */
#include <switch.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct { char *name; uint32_t off, size, csize; } pent;     /* csize: stored size (zstd) when it differs from size */
typedef struct {
    const char *file, *exts[7];
    int in_memory;
    int state;              /* 0: not read yet, 1: ready, -1: none or bad */
    uint8_t *mem;           /* in_memory: the whole pack */
    int fd;                 /* else: the pack, open */
    pent *ents;
    int nents;
    uint64_t size_on_card;  /* its size (the windows of read_at stop there) */
    int ra_fd;              /* the read-ahead's own handle (0: not opened yet, -1: none) */
} pack_t;
#define NPACKS 4
#define MODPACK 3
static pack_t packs[NPACKS] = {
    {"glsl.pack", {".glsl"}, 1, 0, NULL, -1, NULL, 0},
    {"data.pack", {".dds", ".brf", ".ogg", ".wav"}, 0, 0, NULL, -1, NULL, 0},
    {"dksh.pack", {".dksh"}, 1, 0, NULL, -1, NULL, 0},     /* the deko3d layer's compiled shaders (dkshaders/, 3.8 MB): 400 opens at the start, 0.8 s */
    {"", {".dds", ".brf", ".ogg", ".wav", ".flac", ".mp3"}, 0, 0, NULL, -1, NULL, 0},     /* the mod's mod.pack: its file is known with the first path */
};
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;     /* loading, and the shared position of data.pack */
static int dev_added;

static int by_name(const void *a, const void *b) { return strcmp(((const pent *)a)->name, ((const pent *)b)->name); }
static int read_full(int fd, void *buf, size_t n) {
    for (size_t got = 0; got < n;) {
        ssize_t k = read(fd, (char *)buf + got, n - got);
        if (k <= 0) return 0;
        got += (size_t)k;
    }
    return 1;
}

/* sdmc:/switch/warband/iobench present: before the game reads data*.pack, how fast the card gives its bytes in
 * the ways the pack is read (log lines "[wn] iobench ..."); the file is deleted after one run. Nothing else changes. */
#ifdef __SWITCH__
static void iobench(const char *path, uint64_t size) {
    char flag[128];
    snprintf(flag, sizeof flag, "%siobench", WN_NX_GAMEDIR);
    struct stat fs;
    if (stat(flag, &fs) || size < (64u << 20)) return;
    unlink(flag);
    const size_t B = 256 * 1024;
    uint8_t *buf = malloc(B);
    if (!buf) return;
    struct { const char *name; int mode; size_t piece; int handles; } t[] = {
        {"sequential 256K from the start", 0, B, 1}, {"sequential 256K near the end", 1, B, 1},
        {"random 256K", 2, B, 1}, {"random 64K", 2, 64 * 1024, 1}, {"random 256K, 2 handles taking turns", 2, B, 2},
        {"random 256K, libnx fsFileRead", 3, B, 1},
    };
    for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
        int fd[2] = {open(path, O_RDONLY), t[k].handles > 1 ? open(path, O_RDONLY) : -1};
        FsFile ff; int nx = 0;
        if (t[k].mode == 3) {
            FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
            char p2[160]; snprintf(p2, sizeof p2, "%s", path + 5);     /* without "sdmc:" */
            nx = sd && R_SUCCEEDED(fsFsOpenFile(sd, p2, FsOpenMode_Read, &ff));
        }
        uint64_t t0 = armGetSystemTick(), bytes = 0, seed = 12345 + k;
        for (int i = 0; i < 128; i++) {
            uint64_t off;
            if (t[k].mode == 0) off = (uint64_t)i * t[k].piece;
            else if (t[k].mode == 1) off = size - (uint64_t)(128 - i) * t[k].piece - 4096;
            else { seed = seed * 6364136223846793005ull + 1442695040888963407ull; off = (seed >> 20) % (size - t[k].piece); }
            if (t[k].mode == 3) {
                u64 got = 0;
                if (!nx || R_FAILED(fsFileRead(&ff, (s64)off, buf, t[k].piece, FsReadOption_None, &got))) break;
                bytes += got;
            } else {
                int h = fd[i & (t[k].handles - 1)];
                if (h < 0 || lseek(h, (off_t)off, SEEK_SET) < 0 || !read_full(h, buf, t[k].piece)) break;
                bytes += t[k].piece;
            }
        }
        double ms = armTicksToNs(armGetSystemTick() - t0) / 1e6;
        fprintf(stderr, "[wn] iobench %s: %.1f MB in %.0f ms, %.1f MB/s, %.2f ms per read\n", t[k].name, bytes / 1048576.0,
                ms, ms > 0 ? bytes / 1048576.0 / (ms / 1000) : 0, ms / 128);
        if (nx) fsFileClose(&ff);
        for (int i = 0; i < 2; i++) if (fd[i] >= 0) close(fd[i]);
    }
    free(buf);
}
#else
static void iobench(const char *path, uint64_t size) { (void)path; (void)size; }
#endif

/* the table (and for glsl.pack the files); state 1 when it all makes sense */
static void load(pack_t *pk) {
    pk->state = -1;
    uint64_t t = armGetSystemTick();
    char path[128];
    snprintf(path, sizeof path, "%s%s", WN_NX_GAMEDIR, pk->file);
    int fd = -1;
    if (!strcmp(pk->file, "data.pack")) {      /* the compressed one first (tools/nxpackz.py); older builds keep data.pack */
        snprintf(path, sizeof path, "%sdataz.pack", WN_NX_GAMEDIR);
        fd = open(path, O_RDONLY);
        if (fd >= 0) pk->file = "dataz.pack";
        else snprintf(path, sizeof path, "%s%s", WN_NX_GAMEDIR, pk->file);
    }
    if (fd < 0) fd = open(path, O_RDONLY);
    if (fd < 0) return;
    struct stat st;
    uint32_t h[3];
    uint8_t *tab = NULL;
    int ok = !fstat(fd, &st) && st.st_size >= 12 && read_full(fd, h, 12) && (!memcmp(h, "WNPK", 4) || !memcmp(h, "WNPZ", 4)) &&
             h[2] >= 12 && h[2] <= (uint64_t)st.st_size;
    int z = ok && !memcmp(h, "WNPZ", 4);      /* entries with a stored size: zstd-compressed files (tools/nxpack.py --zstd) */
    if (ok && pk->in_memory) {      /* the whole file */
        ok = (pk->mem = malloc((size_t)st.st_size)) != NULL && !lseek(fd, 0, SEEK_SET) && read_full(fd, pk->mem, (size_t)st.st_size);
        tab = pk->mem;
    } else if (ok) {                /* the table only */
        ok = (tab = malloc(h[2])) != NULL && !lseek(fd, 0, SEEK_SET) && read_full(fd, tab, h[2]);
    }
    if (ok) ok = (pk->ents = calloc(h[1] ? h[1] : 1, sizeof *pk->ents)) != NULL;
    for (uint32_t i = 0, p = 12; ok && i < h[1]; i++) {
        pent *e = &pk->ents[i];
        uint16_t l;
        if (p + 10 > h[2]) { ok = 0; break; }
        memcpy(&e->off, tab + p, 4); memcpy(&e->size, tab + p + 4, 4);
        e->csize = e->size;
        if (z) { if (p + 14 > h[2]) { ok = 0; break; } memcpy(&e->csize, tab + p + 8, 4); p += 4; }
        memcpy(&l, tab + p + 8, 2);
        p += 10;
        if (p + l > h[2] || !(e->name = strndup((const char *)tab + p, l)) || (l && tab[p] != ':' && (uint64_t)e->off + e->csize > (uint64_t)st.st_size)) ok = 0;
        p += l;
        pk->nents = (int)i + 1;
    }
    if (!pk->in_memory) free(tab);
    if (ok && pk == &packs[MODPACK]) {      /* made for this version of the mod: its module.ini by size (an entry without data) */
        char ini[200];
        struct stat is;
        uint32_t want = 0;
        snprintf(ini, sizeof ini, "%s%.*smodule.ini", WN_NX_GAMEDIR, (int)(strlen(pk->file) - 8), pk->file);
        for (int i = 0; i < pk->nents; i++) if (!strcmp(pk->ents[i].name, ":module.ini")) want = pk->ents[i].size;
        if (stat(ini, &is) || (uint32_t)is.st_size != want) { ok = 0; fprintf(stderr, "[wn] %s: made for another version of the mod\n", pk->file); }
    }
    if (ok) {
        qsort(pk->ents, (size_t)pk->nents, sizeof *pk->ents, by_name);
        pk->state = 1;
    }
    if (ok && !pk->in_memory) { iobench(path, (uint64_t)st.st_size); pk->fd = fd; pk->size_on_card = (uint64_t)st.st_size; }
    else close(fd);
    fprintf(stderr, "[wn] %s: %s, %d files, %.1f MB, %.0f ms\n", pk->file, ok ? "used" : "bad, not used", pk->nents,
            (double)st.st_size / 1048576.0, armTicksToNs(armGetSystemTick() - t) / 1e6);
}

/* the game's path as the packs name it: no "sdmc:", no game folder, no "./" in front, lower case; 0: too long */
static int key_of(const char *path, char *k, size_t n) {
    const char *dir = WN_NX_GAMEDIR;
    if (!strncmp(dir, "sdmc:", 5)) dir += 5;
    if (!strncmp(path, "sdmc:", 5)) path += 5;
    if (!strncasecmp(path, dir, strlen(dir))) path += strlen(dir);
    while (!strncmp(path, "./", 2)) path += 2;
    size_t l = strlen(path);
    if (!l || l >= n) return 0;
    for (size_t i = 0; i <= l; i++) k[i] = (char)((path[i] >= 'A' && path[i] <= 'Z') ? path[i] + 32 : path[i]);
    return 1;
}
static pent *find(pack_t *pk, const char *key) {
    pent want = {(char *)key, 0, 0};
    return bsearch(&want, pk->ents, (size_t)pk->nents, sizeof *pk->ents, by_name);
}

/* the "wnpk:" device: "wnpk:/<pack number>/<key>" */
typedef struct { pack_t *pk; pent *e; uint32_t pos; uint8_t *buf; } pfile;     /* buf: a compressed file, unpacked at its open */
/* the reads of data.pack below the game's read, which wn_nx_iotime.c already times and counts: not through its wrapper */
_ssize_t __real__read_r(struct _reent *r, int fd, void *buf, size_t n);
_off_t __real__lseek_r(struct _reent *r, int fd, _off_t off, int whence);
/* Reads of data(z).pack go through two 2 MB windows of the pack (the least recently used one is refilled): the card
 * costs ~2 ms per read plus 60-70 MB/s (iobench 12-12), and the game opened ~1700 files at the start one small read
 * each. With the pack laid out in the order the game opens its files (tools/nxpackz.py --order) one card read serves
 * the next ~10-20 files. A read bigger than a window goes to the card directly. Same bytes either way. */
#define WINSZ (2u << 20)
static struct { uint8_t *mem; uint32_t off, len; uint64_t used; pack_t *pk; } win[2];
static uint64_t win_clock;
struct wnx_pack_stats { uint64_t card_reads, card_bytes, reads, from_window; } wnx_pack_stats;
static int card_read(struct _reent *r, pack_t *pk, uint32_t off, void *buf, size_t n) {
    int ok = __real__lseek_r(r, pk->fd, (_off_t)off, SEEK_SET) >= 0;
    for (size_t got = 0; ok && got < n;) {
        _ssize_t k = __real__read_r(r, pk->fd, (char *)buf + got, n - got);
        if (k <= 0) ok = 0; else got += (size_t)k;
    }
    wnx_pack_stats.card_reads++;
    wnx_pack_stats.card_bytes += n;
    return ok;
}
/* Reading ahead (12-17): the start spent ~1.6 s of the render thread waiting for pack reads, each window filled
 * when the game asked for it. Since the pack is laid out in the order of the game's opens, a thread of its own
 * (core 3's spare time; its own handle of the pack) keeps the next RA_N windows of 2 MB after the last read in
 * memory, while the game unpacks and uses the ones before. A read that finds its bytes there copies them; one
 * whose window is being read waits for it; anything else reads the card as before. Same bytes either way. */
#define RA_N 12
static struct { uint8_t *mem; uint32_t off, len; int state; pack_t *pk; } ra[RA_N];     /* state 0 empty, 1 reading, 2 ready */
static pthread_cond_t ra_cv = PTHREAD_COND_INITIALIZER, ra_done = PTHREAD_COND_INITIALIZER;
static uint32_t ra_next;          /* the end of the last read: read ahead from here */
static int ra_on = -1;
static pack_t *ra_pk;            /* the pack read ahead: data(z).pack or the mod's, the one the game streams from */
struct wnx_pack_ra { uint64_t hits, waits, chunks; } wnx_pack_ra;
static void *ra_thread(void *p) {
    (void)p;
    pthread_mutex_lock(&mu);
    for (;;) {
        /* the first window of [base, base + RA_N windows) that is neither there nor being read */
        pack_t *pk = ra_pk;
        uint32_t base = ra_next / WINSZ * WINSZ, want = 0;
        int have_want = 0;
        for (int k = 0; k < RA_N && !have_want; k++) {
            uint64_t o = (uint64_t)base + (uint64_t)k * WINSZ;
            if (o >= pk->size_on_card || pk->ra_fd < 0) break;
            int there = 0;
            for (int i = 0; i < RA_N; i++) if (ra[i].state && ra[i].pk == pk && ra[i].off == (uint32_t)o) there = 1;
            if (!there) { want = (uint32_t)o; have_want = 1; }
        }
        int slot = -1;
        if (have_want)      /* a free slot, or one before base (used already) */
            for (int i = 0; i < RA_N && slot < 0; i++) if (!ra[i].state || (ra[i].state == 2 && (ra[i].pk != pk || ra[i].off + ra[i].len <= base))) slot = i;
        if (!have_want || slot < 0) { pthread_cond_wait(&ra_cv, &mu); continue; }
        if (!ra[slot].mem && !(ra[slot].mem = malloc(WINSZ))) { ra_on = 0; break; }
        uint32_t len = pk->size_on_card - want < WINSZ ? (uint32_t)(pk->size_on_card - want) : WINSZ;
        ra[slot].state = 1; ra[slot].pk = pk; ra[slot].off = want; ra[slot].len = len;
        pthread_mutex_unlock(&mu);
        int ok = lseek(pk->ra_fd, (off_t)want, SEEK_SET) == (off_t)want && read_full(pk->ra_fd, ra[slot].mem, len);
        pthread_mutex_lock(&mu);
        ra[slot].state = ok ? 2 : 0;
        if (ok) wnx_pack_ra.chunks++;
        pthread_cond_broadcast(&ra_done);
    }
    pthread_mutex_unlock(&mu);
    return NULL;
}
/* under mu: the read-ahead turned to this pack, from here */
static int ra_turn(pack_t *pk, uint32_t next) {
    if (!pk->ra_fd) {
        char path[200];
        snprintf(path, sizeof path, "%s%s", WN_NX_GAMEDIR, pk->file);
        pk->ra_fd = open(path, O_RDONLY);
    }
    if (pk->ra_fd < 0) return 0;
    ra_pk = pk; ra_next = next;
    pthread_cond_signal(&ra_cv);
    return 1;
}
/* under mu: the bytes from the read-ahead windows (1), after waiting for one being read; 0: not there */
static int ra_take(pack_t *pk, uint32_t off, void *buf, size_t n) {
    if (ra_on < 0) {     /* the first read: start it */
        ra_on = 0;
        pthread_t t;
        if (ra_turn(pk, off) && pthread_create(&t, NULL, ra_thread, NULL) == 0) { pthread_detach(t); ra_on = 1; }
        fprintf(stderr, "[wn] %s: reading ahead %s\n", pk->file, ra_on ? "on (12 windows of 2 MB)" : "off");
    }
    if (!ra_on || pk != ra_pk) return 0;
    for (;;) {
        int found = -1;
        for (int i = 0; i < RA_N; i++)
            if (ra[i].state && ra[i].pk == pk && off >= ra[i].off && (uint64_t)off + n <= (uint64_t)ra[i].off + ra[i].len) found = i;
        if (found < 0) return 0;
        if (ra[found].state == 1) { wnx_pack_ra.waits++; pthread_cond_wait(&ra_done, &mu); continue; }
        memcpy(buf, ra[found].mem + (off - ra[found].off), n);
        wnx_pack_ra.hits++;
        return 1;
    }
}
/* under mu: a read bigger than a window (an HD texture stored whole, 2-5 MB) from the read-ahead windows it spans,
 * in pieces, waiting for those being read; the rest from the card (12-17: these went to the card directly) */
static int ra_take_big(struct _reent *r, pack_t *pk, uint32_t off, void *buf, size_t n) {
    if (!(ra_on > 0 && pk == ra_pk)) return 0;
    size_t done = 0;
    while (done < n) {
        uint32_t pos = off + (uint32_t)done;
        int found = -1;
        for (int i = 0; i < RA_N; i++)
            if (ra[i].state && ra[i].pk == pk && pos >= ra[i].off && pos < ra[i].off + ra[i].len) found = i;
        if (found < 0) break;
        if (ra[found].state == 1) { wnx_pack_ra.waits++; pthread_cond_wait(&ra_done, &mu); continue; }
        size_t k = ra[found].off + ra[found].len - pos;
        if (k > n - done) k = n - done;
        memcpy((uint8_t *)buf + done, ra[found].mem + (pos - ra[found].off), k);
        done += k;
        /* the windows behind this read are free again: tell the reader ahead */
        ra_next = pos + (uint32_t)k;
        pthread_cond_signal(&ra_cv);
    }
    if (done) wnx_pack_ra.hits++;
    return done == n || card_read(r, pk, off + (uint32_t)done, (uint8_t *)buf + done, n - done);
}
/* the read log (tour: "sample 1" .. "sample 0 N" -> readlog_N.txt): every read of a pack while on, with its file,
 * where its bytes came from and how long it took; to see which reads of a load go to the card (12-18) */
typedef struct { uint32_t t_us, off, n, dur_us; char src; uint8_t th; const char *name; } rl_rec;
#define RL_N 8192
static rl_rec *rl; static uint32_t rl_n; static int rl_on; static uint64_t rl_t0;
static __thread const char *rl_name;
/* the end (pack offset) of the file being read, set by the callers: a read that does not continue the last one
 * (a texture somewhere else in the pack, 12-18: each took a 2 MB window, ~25 ms, 15 per battle load) fills its
 * window only up to that end; and only reads that continue the stream move the read-ahead (a jump no longer
 * sends it reading 24 MB nobody asked for, beside the game's reads) */
static __thread uint32_t rd_end;
static uint32_t last_end;
extern int wnx_prof_my_index(void);
#ifdef __aarch64__
static uint64_t rl_now_us(void) { uint64_t v; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v)); return v * 10 / 192; }
#else
static uint64_t rl_now_us(void) { return 0; }      /* the host test */
#endif
void wnx_pack_readlog(int on) {
    pthread_mutex_lock(&mu);
    if (on && !rl) rl = malloc(RL_N * sizeof *rl);
    rl_on = on && rl; rl_n = 0; rl_t0 = rl_now_us();
    pthread_mutex_unlock(&mu);
}
void wnx_pack_readlog_dump(const char *path) {
    pthread_mutex_lock(&mu);
    rl_on = 0;
    FILE *f = rl ? fopen(path, "w") : NULL;
    if (f) {
        fprintf(f, "# t_ms thread src(c card, w window, r read-ahead, m memory) off size dur_ms file\n");
        for (uint32_t i = 0; i < rl_n; i++)
            fprintf(f, "%.1f %d %c %u %u %.2f %s\n", rl[i].t_us / 1000.0, rl[i].th, rl[i].src, rl[i].off, rl[i].n,
                    rl[i].dur_us / 1000.0, rl[i].name ? rl[i].name : "?");
        fclose(f);
    }
    pthread_mutex_unlock(&mu);
}
static int read_at_(struct _reent *r, pack_t *pk, uint32_t off, void *buf, size_t n);
static int read_at(struct _reent *r, pack_t *pk, uint32_t off, void *buf, size_t n) {
    if (!rl_on) return read_at_(r, pk, off, buf, n);
    uint64_t t = rl_now_us(), c0 = wnx_pack_stats.card_reads, w0 = wnx_pack_stats.from_window;
    int ok = read_at_(r, pk, off, buf, n);
    uint64_t t1 = rl_now_us();
    pthread_mutex_lock(&mu);
    if (rl_on && rl_n < RL_N) {
        rl_rec *q = &rl[rl_n++];
        q->t_us = (uint32_t)(t - rl_t0); q->off = off; q->n = (uint32_t)n; q->dur_us = (uint32_t)(t1 - t);
        q->src = wnx_pack_stats.card_reads != c0 ? 'c' : wnx_pack_stats.from_window != w0 ? 'w' : 'r';
        int th = wnx_prof_my_index(); q->th = th < 0 ? 255 : (uint8_t)th; q->name = rl_name;
    }
    pthread_mutex_unlock(&mu);
    return ok;
}
static int read_at_(struct _reent *r, pack_t *pk, uint32_t off, void *buf, size_t n) {
    pthread_mutex_lock(&mu);
    wnx_pack_stats.reads++;
    int ok;
    if (n < WINSZ && pk->size_on_card && ra_take(pk, off, buf, n)) ok = 1;
    else if (n >= WINSZ && pk->size_on_card && ra_on > 0 && pk == ra_pk) ok = ra_take_big(r, pk, off, buf, n);
    else if (n >= WINSZ || pk->size_on_card == 0) ok = card_read(r, pk, off, buf, n);
    else {
        int w = -1;
        for (int i = 0; i < 2; i++)
            if (win[i].mem && win[i].pk == pk && off >= win[i].off && (uint64_t)off + n <= (uint64_t)win[i].off + win[i].len) w = i;
        if (w >= 0) wnx_pack_stats.from_window++;
        else {
            w = win[0].used <= win[1].used ? 0 : 1;
            if (!win[w].mem) win[w].mem = malloc(WINSZ);
            uint32_t len = pk->size_on_card - off < WINSZ ? (uint32_t)(pk->size_on_card - off) : WINSZ;
            if ((off != last_end || pk != win[w].pk) && rd_end > off && rd_end - off < len)      /* a jump: only this file's bytes */
                len = rd_end - off < n ? (uint32_t)n : rd_end - off;
            win[w].len = 0;
            if (win[w].mem && len >= n && card_read(r, pk, off, win[w].mem, len)) { win[w].off = off; win[w].len = len; win[w].pk = pk; }
        }
        if (win[w].len) { memcpy(buf, win[w].mem + (off - win[w].off), n); win[w].used = ++win_clock; ok = 1; }
        else ok = card_read(r, pk, off, buf, n);      /* no memory for a window */
    }
    static pack_t *last_pk;
    static uint32_t last_file_end;
    if (pk != last_pk) last_end = 0;
    /* from the end of one file on to the next: the game streams from the other pack now */
    else if (ra_on > 0 && pk != ra_pk && pk->size_on_card && off == last_end && off == last_file_end) ra_turn(pk, off + (uint32_t)n);
    last_pk = pk; last_file_end = rd_end;
    int stream = off == last_end || (off >= ra_next && off - ra_next < 2 * WINSZ) || (off < ra_next && ra_next - off < 2 * WINSZ);
    last_end = off + (uint32_t)n;
    if (ra_on > 0 && pk == ra_pk && stream) { ra_next = off + (uint32_t)n; pthread_cond_signal(&ra_cv); }
    pthread_mutex_unlock(&mu);
    return ok;
}
#include <zstd.h>
/* Compressed files (dataz.pack, tools/nxpackz.py): independent zstd frames of 128 KiB of the file each. The opener
 * reads the stored bytes in pieces; every frame whose bytes are all in is handed to two helper threads (cores 1 and
 * 2, idle while the game loads) and, once the reading is done, to the opener as well; the open returns when every
 * frame is unpacked. One such open at a time uses the helpers; a second one meanwhile (another thread) unpacks alone.
 * Same bytes either way: each frame goes to its own place of the file. */
#define ZREAD (256 * 1024)          /* the opener's read piece */
typedef struct { uint32_t coff, csz, uoff, usz; } zframe;
static struct {
    pthread_mutex_t m;
    pthread_cond_t work, done;
    int started, busy;              /* helpers made; an open is using them */
    const uint8_t *src; uint8_t *dst;
    zframe *fr; int nfr, cap, next, finished, err;
} zj = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, NULL, NULL, NULL, 0, 0, 0, 0, 0};
static int unpack_frame(ZSTD_DCtx *dc, const uint8_t *src, uint8_t *dst, const zframe *f) {
    size_t n = ZSTD_decompressDCtx(dc, dst + f->uoff, f->usz, src + f->coff, f->csz);
    return !ZSTD_isError(n) && n == f->usz;
}
/* takes frames until told the open is over (zj.m held on entry and exit) */
static void take_frames(ZSTD_DCtx *dc) {
    while (zj.next < zj.nfr) {
        zframe f = zj.fr[zj.next++];
        const uint8_t *src = zj.src; uint8_t *dst = zj.dst;
        pthread_mutex_unlock(&zj.m);
        int ok = dc && unpack_frame(dc, src, dst, &f);
        pthread_mutex_lock(&zj.m);
        if (!ok) zj.err = 1;
        if (++zj.finished == zj.nfr) pthread_cond_broadcast(&zj.done);
    }
}
static void *zhelper(void *p) {
    extern void wnx_pin_core(int, const char *) __attribute__((weak));
    if (wnx_pin_core) wnx_pin_core(1 + (int)(intptr_t)p, "unpack helper");
    ZSTD_DCtx *dc = ZSTD_createDCtx();
    pthread_mutex_lock(&zj.m);
    for (;;) {
        take_frames(dc);
        pthread_cond_wait(&zj.work, &zj.m);
    }
    return NULL;
}
/* new frames from the bytes read so far ([0, avail) of the stored file); 0: a broken one */
static int scan_frames(const uint8_t *src, size_t *pos, size_t avail, uint32_t *uoff, uint32_t usize) {
    while (*pos < avail) {
        size_t c = ZSTD_findFrameCompressedSize(src + *pos, avail - *pos);
        if (ZSTD_isError(c)) return 1;      /* not all in yet (at the end of the file: noticed by the caller) */
        unsigned long long u = ZSTD_getFrameContentSize(src + *pos, c);
        if (u == ZSTD_CONTENTSIZE_UNKNOWN || u == ZSTD_CONTENTSIZE_ERROR || u > usize - *uoff) return 0;
        if (zj.nfr == zj.cap) {
            zframe *n = realloc(zj.fr, (size_t)(zj.cap = zj.cap ? zj.cap * 2 : 256) * sizeof *n);
            if (!n) return 0;
            zj.fr = n;
        }
        zj.fr[zj.nfr++] = (zframe){(uint32_t)*pos, (uint32_t)c, *uoff, (uint32_t)u};
        *pos += c;
        *uoff += (uint32_t)u;
    }
    return 1;
}
static ZSTD_DCtx *opener_dc;        /* the helpers' user's own context (under zj.busy) */
/* the stored bytes of e unpacked into u (e->size bytes); 1: right */
static int unpack(struct _reent *r, pack_t *pk, pent *e, uint8_t *c, uint8_t *u) {
    pthread_mutex_lock(&zj.m);
    int mine = !zj.busy;
    if (mine) {
        zj.busy = 1;
        if (!zj.started) {
            zj.started = 1;
            for (int i = 0; i < 2; i++) {
                pthread_t t;
                if (pthread_create(&t, NULL, zhelper, (void *)(intptr_t)i) == 0) pthread_detach(t);
            }
        }
    }
    pthread_mutex_unlock(&zj.m);
    if (!mine || pk->in_memory || e->csize <= ZREAD) {     /* alone: one read, the frames one after another */
        const uint8_t *src = pk->in_memory ? pk->mem + e->off : c;
        rl_name = e->name; rd_end = e->off + e->csize;
        int ok = pk->in_memory || read_at(r, pk, e->off, c, e->csize);
        ZSTD_DCtx *dc = mine ? (opener_dc ? opener_dc : (opener_dc = ZSTD_createDCtx())) : ZSTD_createDCtx();
        size_t n = ok && dc ? ZSTD_decompressDCtx(dc, u, e->size, src, e->csize) : 0;     /* every frame, in turn */
        ok = ok && dc && !ZSTD_isError(n) && n == e->size;
        if (!mine) ZSTD_freeDCtx(dc);
        if (mine) { pthread_mutex_lock(&zj.m); zj.busy = 0; pthread_mutex_unlock(&zj.m); }
        return ok;
    }
    pthread_mutex_lock(&zj.m);
    zj.src = c; zj.dst = u; zj.nfr = zj.next = zj.finished = zj.err = 0;
    pthread_mutex_unlock(&zj.m);
    size_t got = 0, pos = 0;
    uint32_t uoff = 0;
    int ok = 1;
    while (ok && got < e->csize) {
        size_t n = e->csize - got < ZREAD ? e->csize - got : ZREAD;
        rl_name = e->name; rd_end = e->off + e->csize;
        ok = read_at(r, pk, e->off + (uint32_t)got, c + got, n);
        got += n;
        pthread_mutex_lock(&zj.m);
        int before = zj.nfr;
        if (ok) ok = scan_frames(c, &pos, got, &uoff, e->size);
        if (zj.nfr > before) pthread_cond_broadcast(&zj.work);
        pthread_mutex_unlock(&zj.m);
    }
    ok = ok && pos == e->csize && uoff == e->size;
    if (!opener_dc) opener_dc = ZSTD_createDCtx();
    pthread_mutex_lock(&zj.m);
    if (!ok) zj.nfr = zj.next;              /* nothing more to hand out; wait for the frames already taken */
    take_frames(opener_dc);
    while (zj.finished < zj.next) pthread_cond_wait(&zj.done, &zj.m);
    ok = ok && !zj.err;
    zj.busy = 0;
    pthread_mutex_unlock(&zj.m);
    return ok;
}
/* sdmc:/switch/warband/packorder present at the first open: this run writes the files the game opens from the packs,
 * in order, to packorder.txt (one "<ms> <name>" a line, written in batches) for tools/nxpackz.py --order; the flag
 * file is deleted, so only one run records. */
static int order_state;         /* 0: not looked yet, 1: recording, -1: not */
static int order_fd = -1, order_n;
static char order_buf[16384];
static void order_note(const char *key) {
    pthread_mutex_lock(&mu);
    if (!order_state) {
        char flag[128], out[128];
        snprintf(flag, sizeof flag, "%spackorder", WN_NX_GAMEDIR);
        snprintf(out, sizeof out, "%spackorder.txt", WN_NX_GAMEDIR);
        struct stat st;
        int on = !stat(flag, &st) && !unlink(flag) && (order_fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0;
        __atomic_store_n(&order_state, on ? 1 : -1, __ATOMIC_RELAXED);
    }
    if (order_state == 1) {
        int l = snprintf(order_buf + order_n, sizeof order_buf - order_n, "%llu %s\n",
                         (unsigned long long)(armTicksToNs(armGetSystemTick()) / 1000000), key);
        if (l > 0 && (size_t)l < sizeof order_buf - order_n) order_n += l;
        if (order_n > (int)sizeof order_buf - 300) {
            if (write(order_fd, order_buf, (size_t)order_n) < 0) {}
            fsync(order_fd);
            order_n = 0;
        }
    }
    pthread_mutex_unlock(&mu);
}
void wnx_pack_order_flush(void) {      /* the tour's end */
    pthread_mutex_lock(&mu);
    if (order_state == 1 && order_n) { if (write(order_fd, order_buf, (size_t)order_n) < 0) {} fsync(order_fd); order_n = 0; }
    pthread_mutex_unlock(&mu);
}
/* the file unpacked last, kept after its close: a mod's textures are opened twice in a row (looked at, then loaded) */
static struct { pent *e; uint8_t *u; } last_u;
static int pk_open(struct _reent *r, void *fs, const char *path, int flags, int mode) {
    (void)mode;
    unsigned i = (unsigned)(path[6] - '0');
    pack_t *pk = i < NPACKS && path[7] == '/' ? &packs[i] : NULL;
    pent *e = pk && pk->state == 1 && !(flags & (O_WRONLY | O_RDWR | O_CREAT)) ? find(pk, path + 8) : NULL;
    if (!e) { r->_errno = ENOENT; return -1; }
    if (__atomic_load_n(&order_state, __ATOMIC_RELAXED) >= 0 && !pk->in_memory) order_note(e->name);
    pfile *f = fs;
    f->pk = pk; f->e = e; f->pos = 0; f->buf = NULL;
    if (e->csize != e->size) {      /* compressed: read and unpacked whole now (the file cache reads these whole anyway) */
        pthread_mutex_lock(&mu);
        if (last_u.e == e) { f->buf = last_u.u; last_u.e = NULL; last_u.u = NULL; }
        pthread_mutex_unlock(&mu);
        if (f->buf) return 0;
        uint8_t *c = pk->in_memory ? NULL : malloc(e->csize ? e->csize : 1), *u = malloc(e->size ? e->size : 1);
        int ok = (c || pk->in_memory) && u && unpack(r, pk, e, c, u);
        free(c);
        if (!ok) { free(u); r->_errno = EIO; return -1; }
        f->buf = u;
    }
    return 0;
}
static int pk_close(struct _reent *r, void *fd) {
    (void)r;
    pfile *f = fd;
    uint8_t *old = f->buf;
    if (f->buf && f->pk == &packs[MODPACK]) {
        pthread_mutex_lock(&mu);
        old = last_u.u; last_u.u = f->buf; last_u.e = f->e;
        pthread_mutex_unlock(&mu);
    }
    free(old);
    f->buf = NULL;
    return 0;
}
static ssize_t pk_read(struct _reent *r, void *fd, char *buf, size_t n) {
    pfile *f = fd;
    size_t left = f->pos < f->e->size ? f->e->size - f->pos : 0;
    if (n > left) n = left;
    if (!n) return 0;
    if (f->buf) memcpy(buf, f->buf + f->pos, n);
    else if (f->pk->in_memory) memcpy(buf, f->pk->mem + f->e->off + f->pos, n);
    else if ((rl_name = f->e->name, rd_end = f->e->off + f->e->size, !read_at(r, f->pk, f->e->off + f->pos, buf, n))) { r->_errno = EIO; return -1; }
    f->pos += (uint32_t)n;
    return (ssize_t)n;
}
static off_t pk_seek(struct _reent *r, void *fd, off_t off, int whence) {
    pfile *f = fd;
    off_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (off_t)f->pos : (off_t)f->e->size;
    if (base + off < 0) { r->_errno = EINVAL; return -1; }
    f->pos = (uint32_t)(base + off);
    return base + off;
}
static int pk_fstat(struct _reent *r, void *fd, struct stat *st) {
    (void)r;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG | 0444;
    st->st_size = ((pfile *)fd)->e->size;
    st->st_nlink = 1;
    return 0;
}
static const devoptab_t dev = {
    .name = "wnpk", .structSize = sizeof(pfile), .open_r = pk_open, .close_r = pk_close, .read_r = pk_read,
    .seek_r = pk_seek, .fstat_r = pk_fstat,
};

/* 1: a pack holds this file - open <out> instead */
int wnx_pack_path(const char *path, char *out, size_t n) {
    size_t l = strlen(path);
    const char *mod = strcasestr(path, "Modules/");
    int in_mod = mod && (mod == path || mod[-1] == '/') && strchr(mod + 8, '/') && strncasecmp(mod + 8, "Native/", 7);
    for (int i = 0; i < NPACKS; i++) {
        pack_t *pk = &packs[i];
        int ours = 0;
        if ((i == MODPACK) != in_mod && !pk->in_memory) continue;      /* a mod's file: in its own pack only */
        for (int x = 0; x < 7 && pk->exts[x]; x++) {
            size_t xl = strlen(pk->exts[x]);
            if (l > xl && !strcasecmp(path + l - xl, pk->exts[x])) ours = 1;
        }
        if (!ours) continue;
        static int ready[NPACKS];      /* its table is read (or there is none): asked without mu, which is held while the card is read */
        if (!__atomic_load_n(&ready[i], __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&mu);
        if (i == MODPACK && !pk->state) {
            static char file[128];
            snprintf(file, sizeof file, "%.*smod.pack", (int)(strchr(mod + 8, '/') + 1 - mod), mod);
            pk->file = file;
        }
        if (!pk->state) load(pk);
        if (pk->state == 1 && !dev_added) dev_added = AddDevice(&dev) >= 0 ? 1 : -1;
        __atomic_store_n(&ready[i], 1, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&mu);
        }
        char k[200];
        if (pk->state != 1 || dev_added != 1 || !key_of(path, k, sizeof k)) return 0;
        if (!find(pk, k)) {
            /* recording the order (packorder): the HD textures too while they are files of their own, so that a
             * pack with them can be laid out in the order the game opens them (12-17) */
            if (!pk->in_memory && !strncmp(k, "textureshd/", 11) && __atomic_load_n(&order_state, __ATOMIC_RELAXED) >= 0) order_note(k);
            return 0;
        }
        snprintf(out, n, "wnpk:/%d/%s", i, k);
        return 1;
    }
    return 0;
}
