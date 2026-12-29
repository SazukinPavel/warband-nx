/* Textures and models kept in memory between loads. The Switch has no file cache, and the game reads the same
 * textures again at every battle (~115 MB from the card, 2026-12-03 log). A .dds or .brf file opened for reading is
 * read whole once (one big read) and its later reads, seeks and re-opens are served from memory; at most
 * FC_BUDGET bytes are kept, the least recently used files go first (not while open). A file is taken in at its
 * second open: the start reads ~600 MB once (more than the budget), which would push out the textures that every
 * battle reads again (console log of 2026-12-03: the battle load still read 116 MB from the card).
 * The calls come from newlib's _open_r/_read_r/_lseek_r/_close_r (wn_nx_iotime.c on the Switch, through -Wl,--wrap)
 * with the real ones passed in; tools/fcache_test.c checks the same code on Linux against plain reads. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "wn_nx_filecache.h"

#define FC_BUDGET ((size_t)384 << 20)
#define FC_MAXFILE ((size_t)48 << 20)
#define FC_FDS 1024
typedef struct ent { char *path; uint8_t *data; size_t size; uint64_t used; int refs; struct ent *next; } ent;
static ent *ents;
static size_t total;
/* big mods (1429: 2.9 of 3.2 GB used, 12-22): the cache gives way so that FC_RESERVE stays free besides it */
#define FC_RESERVE ((size_t)600 << 20)
#define FC_MIN ((size_t)64 << 20)
size_t wnx_mem_free(void) __attribute__((weak));       /* wn_nx_iotime.c; not in the host test */
static size_t budget = FC_BUDGET;
static int low;          /* memory ran out once (fc_drop) */
static void set_budget(void) {
    static unsigned n;
    if (low) { budget = FC_MIN / 4; return; }      /* memory ran out once: 16 MB */
    if (!wnx_mem_free || n++ % 64) return;
    /* what the cache gave back stays in malloc's free lists (the heap's top does not come down): count its peak */
    static size_t peak;
    if (total > peak) peak = total;
    size_t room = wnx_mem_free() + peak, b = room > FC_RESERVE + FC_MIN ? room - FC_RESERVE : FC_MIN;
    if (b > FC_BUDGET) b = FC_BUDGET;
    if (b + (16 << 20) < budget || (b == FC_BUDGET && budget != b))
        fprintf(stderr, "[wn] file cache: at most %zu MB (%zu MB free with it)\n", b >> 20, room >> 20);
    budget = b;
}
static uint64_t clock_;
static struct { ent *e; off_t pos; } fds[FC_FDS];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static fc_real real;
#define SEEN_N 16384
static uint64_t seen[SEEN_N];       /* hashes of the paths opened once (open addressing, 0 = empty) */
static int seen_before(const char *p) {
    uint64_t h = 1469598103934665603ull;
    for (; *p; p++) { h ^= (uint8_t)*p; h *= 1099511628211ull; }
    if (!h) h = 1;
    for (unsigned k = 0; k < SEEN_N; k++) {
        uint64_t *e = &seen[(h + k) % SEEN_N];
        if (*e == h) return 1;
        if (!*e) { *e = h; return 0; }
    }
    return 1;       /* full: take everything */
}
static unsigned long hits, misses, served_mb_x;

void fc_init(const fc_real *r) { real = *r; }

static int eligible(const char *p) {
    size_t n = strlen(p);
    return n > 4 && (!strcasecmp(p + n - 4, ".dds") || !strcasecmp(p + n - 4, ".brf"));
}
static void evict(size_t need) {
    while (total + need > budget) {
        ent **victim = NULL;
        for (ent **e = &ents; *e; e = &(*e)->next)
            if (!(*e)->refs && (!victim || (*e)->used < (*victim)->used)) victim = e;
        if (!victim) return;
        ent *v = *victim;
        *victim = v->next;
        total -= v->size;
        free(v->data); free(v->path); free(v);
    }
}

/* Called by the allocator when an allocation fails (wn_nx_diag.c), maybe from inside fc_opened: only if the lock is free. */
size_t fc_drop(void) {
    if (pthread_mutex_trylock(&mu)) return 0;
    size_t had = total;
    low = 1; budget = 0;
    evict(0);
    size_t gave = had - total;
    pthread_mutex_unlock(&mu);
    return gave;
}

/* after the real open succeeded: attach the cached copy to fd (reading it whole the first time) */
void fc_opened(void *ctx, const char *path, int flags, int fd) {
    if (fd < 0 || fd >= FC_FDS || (flags & 3) != 0 || !eligible(path)) return;     /* O_RDONLY only */
    pthread_mutex_lock(&mu);
    fds[fd].e = NULL;
    ent *e = ents;
    while (e && strcmp(e->path, path)) e = e->next;
    if (e) hits++;
    else if (seen_before(path)) {
        struct stat st;
        if (real.fstat(ctx, fd, &st) == 0 && st.st_size > 0 && (size_t)st.st_size <= FC_MAXFILE) {
            size_t sz = (size_t)st.st_size;
            set_budget();
            evict(sz);
            uint8_t *d = total + sz <= budget ? malloc(sz) : NULL;
            size_t got = 0;
            while (d && got < sz) {
                ssize_t k = real.read(ctx, fd, d + got, sz - got);
                if (k <= 0) break;
                got += (size_t)k;
            }
            if (d && got == sz && real.lseek(ctx, fd, 0, SEEK_SET) == 0) {
                e = calloc(1, sizeof *e);
                e->path = strdup(path); e->data = d; e->size = sz;
                e->next = ents; ents = e;
                total += sz;
                misses++;
            } else {
                free(d);
                if (got) real.lseek(ctx, fd, 0, SEEK_SET);
            }
        }
    }
    if (e) { e->used = ++clock_; e->refs++; fds[fd].e = e; fds[fd].pos = 0; }
    pthread_mutex_unlock(&mu);
}

/* reads, seeks and closes of a cached fd; return 1 when handled (result in *res) */
int fc_read(int fd, void *buf, size_t n, ssize_t *res) {
    if (fd < 0 || fd >= FC_FDS || !fds[fd].e) return 0;
    ent *e = fds[fd].e;
    off_t pos = fds[fd].pos;
    size_t k = pos >= (off_t)e->size ? 0 : e->size - (size_t)pos;
    if (k > n) k = n;
    memcpy(buf, e->data + pos, k);
    fds[fd].pos = pos + (off_t)k;
    *res = (ssize_t)k;
    return 1;
}
int fc_lseek(int fd, off_t off, int whence, off_t *res) {
    if (fd < 0 || fd >= FC_FDS || !fds[fd].e) return 0;
    off_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? fds[fd].pos : (off_t)fds[fd].e->size;
    if (base + off < 0) { *res = -1; return 1; }
    fds[fd].pos = base + off;
    *res = fds[fd].pos;
    return 1;
}
void fc_closed(int fd) {
    if (fd < 0 || fd >= FC_FDS || !fds[fd].e) return;
    pthread_mutex_lock(&mu);
    fds[fd].e->refs--;
    fds[fd].e = NULL;
    pthread_mutex_unlock(&mu);
}
void fc_stats(unsigned long *h, unsigned long *m, size_t *bytes) { *h = hits; *m = misses; *bytes = total; (void)served_mb_x; }
