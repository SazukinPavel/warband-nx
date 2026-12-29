/* File reading on the card, timed: newlib's _read_r and _open_r are wrapped (-Wl,--wrap, build/Makefile.nx), so
 * every read of the game, libstdc++ streams and stdio is counted. The Switch has no file cache: what the game
 * loads comes from the SD card each time. wn_nx_prof.c prints the totals since its last line. Also the hooks of
 * the file cache (textures and models in memory, wn_nx_filecache.c): _lseek_r and _close_r are wrapped too. */
#include <switch.h>
#include <reent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>

#include <sys/stat.h>
#include "wn_nx_filecache.h"

/* memory above the heap's top, never used so far (mallinfo would walk the whole heap, ~100 ms) */
#include <unistd.h>
extern char *fake_heap_end;
size_t wnx_mem_free(void) { char *top = sbrk(0); return top == (char *)-1 || top > fake_heap_end ? 0 : (size_t)(fake_heap_end - top); }

_ssize_t __real__read_r(struct _reent *r, int fd, void *buf, size_t n);
int __real__open_r(struct _reent *r, const char *path, int flags, int mode);
_off_t __real__lseek_r(struct _reent *r, int fd, _off_t off, int whence);
int __real__close_r(struct _reent *r, int fd);
int _fstat_r(struct _reent *r, int fd, struct stat *st);

/* textures and models in memory between loads (wn_nx_filecache.c) */
static ssize_t fc_rread(void *c, int fd, void *b, size_t n);
static off_t fc_rlseek(void *c, int fd, off_t o, int w) { return __real__lseek_r(c, fd, o, w); }
static int fc_rfstat(void *c, int fd, struct stat *st) { return _fstat_r(c, fd, st); }
static int fc_ready;
static void fc_setup(void) {
    if (fc_ready) return;
    fc_ready = 1;
    fc_real r = {fc_rread, fc_rlseek, fc_rfstat};
    fc_init(&r);
}
_off_t __wrap__lseek_r(struct _reent *r, int fd, _off_t off, int whence) {
    off_t res;
    if (fc_lseek(fd, off, whence, &res)) { if (res < 0) r->_errno = EINVAL; return res; }
    return __real__lseek_r(r, fd, off, whence);
}
int __wrap__close_r(struct _reent *r, int fd) {
    fc_closed(fd);
    return __real__close_r(r, fd);
}
static uint64_t io_ticks, io_bytes, io_reads, io_opens;

uint64_t wnx_io_opens(void);
static uint64_t io_mem_bytes, io_pack_opens;      /* io_pack_opens: of io_opens, files from glsl.pack / data.pack (wn_nx_pack.c) */
_ssize_t __wrap__read_r(struct _reent *r, int fd, void *buf, size_t n) {
    ssize_t res;
    if (fc_read(fd, buf, n, &res)) { if (res > 0) __atomic_add_fetch(&io_mem_bytes, (uint64_t)res, __ATOMIC_RELAXED); return res; }
    uint64_t t = armGetSystemTick();
    _ssize_t k = __real__read_r(r, fd, buf, n);
    __atomic_add_fetch(&io_ticks, armGetSystemTick() - t, __ATOMIC_RELAXED);
    if (k > 0) __atomic_add_fetch(&io_bytes, (uint64_t)k, __ATOMIC_RELAXED);
    __atomic_add_fetch(&io_reads, 1, __ATOMIC_RELAXED);
    return k;
}
static void open_kind(const char *path, uint64_t ticks);
int wnx_dc_missing(const char *path);       /* wn_nx_libc.c: the folder listing in memory says it is not there */
void wnx_dc_forget(const char *path);
int wnx_pack_path(const char *path, char *out, size_t n);      /* wn_nx_pack.c */
int wnx_dc_there(const char *path);
int wnx_lazy_open(struct _reent *r, const char *path);         /* wn_nx_lazyopen.c */
/* the open itself. quiet: a file whose open was counted already (wn_nx_lazyopen.c) */
int wnx_open_now(struct _reent *r, const char *path, int flags, int mode, int quiet) {
    uint64_t t = armGetSystemTick();
    char packed[224];
    int fd = -1, in_pack = 0;
    if (!(flags & (O_WRONLY | O_RDWR | O_CREAT))) in_pack = wnx_pack_path(path, packed, sizeof packed);     /* in glsl.pack / data.pack / dksh.pack */
    if (flags & O_CREAT) wnx_dc_forget(path);      /* a new file: its folder's listing in memory is out of date */
    /* the packs first: a file that is only in a pack (build.sh puts the shaders on the card only in dksh.pack) is not in its folder's listing */
    else if (!in_pack && !(flags & (O_WRONLY | O_RDWR))) {
        int there = wnx_dc_there(path);
        if (!there) { r->_errno = ENOENT; return -1; }
        if (there < 0) quiet |= 2;      /* not known: opened now */
    }
    size_t l = strlen(path);
    if (!quiet && !(flags & (O_WRONLY | O_RDWR | O_CREAT)) && l > 4 && !strcasecmp(path + l - 4, ".dds") && (fd = wnx_lazy_open(r, path)) >= 0) {
        __atomic_add_fetch(&io_opens, 1, __ATOMIC_RELAXED);
        open_kind(path, armGetSystemTick() - t);
        return fd;
    }
    if (in_pack)
        if ((fd = __real__open_r(r, packed, flags, mode)) >= 0) __atomic_add_fetch(&io_pack_opens, 1, __ATOMIC_RELAXED);
    if (fd < 0) fd = __real__open_r(r, path, flags, mode);
    if (!(quiet & 1)) { __atomic_add_fetch(&io_opens, 1, __ATOMIC_RELAXED); open_kind(path, armGetSystemTick() - t); }
    fc_setup();
    fc_opened(r, path, flags, fd);      /* a texture or model: read whole now (counted below) or found in memory */
    __atomic_add_fetch(&io_ticks, armGetSystemTick() - t, __ATOMIC_RELAXED);
    return fd;
}
int __wrap__open_r(struct _reent *r, const char *path, int flags, int mode) { return wnx_open_now(r, path, flags, mode, 0); }
/* opens per kind of file (extension or folder), for the log: how many and how long */
#define OK_N 24
static struct { char ext[12]; unsigned long n; uint64_t ticks; } okind[OK_N];
static void open_kind(const char *path, uint64_t ticks) {
    const char *sl = strrchr(path, '/'), *dot = strrchr(path, '.');
    char k[12];
    if (dot && (!sl || dot > sl)) snprintf(k, sizeof k, "%s", dot);
    else snprintf(k, sizeof k, "(none)");
    for (int i = 0; i < OK_N; i++) {
        if (okind[i].n && strcasecmp(okind[i].ext, k)) continue;
        if (!okind[i].n) snprintf(okind[i].ext, sizeof okind[i].ext, "%s", k);
        okind[i].n++; okind[i].ticks += ticks;
        return;
    }
}
static ssize_t fc_rread(void *c, int fd, void *b, size_t n) {
    _ssize_t k = __real__read_r(c, fd, b, n);
    if (k > 0) __atomic_add_fetch(&io_bytes, (uint64_t)k, __ATOMIC_RELAXED);
    __atomic_add_fetch(&io_reads, 1, __ATOMIC_RELAXED);
    return k;
}

/* one line with what was read since the last call, if anything */
void wnx_io_report(void) {
    static uint64_t lt, lb, lr, lo, lm, lp;
    uint64_t t = io_ticks, b = io_bytes, rd = io_reads, o = io_opens, m = io_mem_bytes, pk = io_pack_opens;
    if (rd == lr && o == lo && m == lm) return;
    unsigned long h, mi; size_t kept;
    fc_stats(&h, &mi, &kept);
    fprintf(stderr, "[wn]     files: %llu opens (%llu from packs), %llu reads, %.1f MB in %.0f ms; %.1f MB from memory (%zu MB kept)\n",
            (unsigned long long)(o - lo), (unsigned long long)(pk - lp), (unsigned long long)(rd - lr), (double)(b - lb) / 1048576.0,
            armTicksToNs(t - lt) / 1e6, (double)(m - lm) / 1048576.0, kept >> 20);
    lt = t; lb = b; lr = rd; lo = o; lm = m; lp = pk;
    {   /* the kinds of files opened since the last line, the costliest first */
        static unsigned long pn[OK_N];
        static uint64_t pt[OK_N];
        char line[512];
        int len = 0;
        for (int round = 0; round < 6; round++) {
            int best = -1;
            uint64_t bt = 0;
            for (int i = 0; i < OK_N; i++)
                if (okind[i].n > pn[i] && okind[i].ticks - pt[i] > bt) { bt = okind[i].ticks - pt[i]; best = i; }
            if (best < 0) break;
            len += snprintf(line + len, sizeof line - (size_t)len, " %s %lu (%.0f ms)", okind[best].ext, okind[best].n - pn[best], armTicksToNs(bt) / 1e6);
            pn[best] = okind[best].n; pt[best] = okind[best].ticks;
        }
        for (int i = 0; i < OK_N; i++) { pn[i] = okind[i].n; pt[i] = okind[i].ticks; }
        if (len) fprintf(stderr, "[wn]     opens:%s\n", line);
    }
}

/* the opens so far (dkgl: load_novsync tells loading frames by them) */
uint64_t wnx_io_opens(void) { return __atomic_load_n(&io_opens, __ATOMIC_RELAXED); }
