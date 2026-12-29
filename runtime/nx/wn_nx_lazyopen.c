/* A texture's file opened for reading is opened on the card at the first read, seek or stat, not at the open. The game asks
 * "is this file there" by opening and closing it (rglTexture::add_to_load_queue: once for the mod's folder, then for the
 * common one), on the logic and the render thread, and with the packs and the file cache each such open read and unpacked
 * the whole texture: 1 to 2.5 s without a picture in the first seconds of a battle (journal's stacks, 2026-12-29). The
 * folder listings in memory (wn_nx_libc.c) and the packs' tables answer the question; the file is read once, by the thread
 * that loads it.
 * wn_nx_iotime.c opens "wnlz:<path>" here for a .dds that is known to be there. The file behind it goes through the same
 * packs and file cache as before (wnx_open_now, _read_r ...). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <reent.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <sys/types.h>

int wnx_open_now(struct _reent *r, const char *path, int flags, int mode, int quiet);
int __real__open_r(struct _reent *r, const char *path, int flags, int mode);

#define LZ_PATH 400
typedef struct { int fd; char path[LZ_PATH]; } lfile;      /* fd: the real file, -1: not opened yet */
unsigned long wnx_lazy_opens, wnx_lazy_used;               /* opens answered so; those whose file was wanted after all */

static int real_fd(struct _reent *r, lfile *f) {
    if (f->fd < 0) {
        f->fd = wnx_open_now(r, f->path, O_RDONLY, 0, 1);
        __atomic_add_fetch(&wnx_lazy_used, 1, __ATOMIC_RELAXED);
        if (f->fd < 0) fprintf(stderr, "[wn] %s: listed, but did not open (error %d)\n", f->path, r->_errno);
    }
    return f->fd;
}
static int lz_open(struct _reent *r, void *fs, const char *path, int flags, int mode) {
    (void)flags; (void)mode;
    lfile *f = fs;
    f->fd = -1;
    if (strlen(path + 5) >= LZ_PATH) { r->_errno = ENAMETOOLONG; return -1; }
    strcpy(f->path, path + 5);
    return 0;
}
static int lz_close(struct _reent *r, void *fs) {
    lfile *f = fs;
    int k = f->fd >= 0 ? _close_r(r, f->fd) : 0;
    f->fd = -1;
    return k;
}
static ssize_t lz_read(struct _reent *r, void *fs, char *buf, size_t n) { int fd = real_fd(r, fs); return fd < 0 ? -1 : _read_r(r, fd, buf, n); }
static off_t lz_seek(struct _reent *r, void *fs, off_t off, int whence) { int fd = real_fd(r, fs); return fd < 0 ? -1 : _lseek_r(r, fd, off, whence); }
static int lz_fstat(struct _reent *r, void *fs, struct stat *st) { int fd = real_fd(r, fs); return fd < 0 ? -1 : _fstat_r(r, fd, st); }
static const devoptab_t dev = {
    .name = "wnlz", .structSize = sizeof(lfile), .open_r = lz_open, .close_r = lz_close, .read_r = lz_read,
    .seek_r = lz_seek, .fstat_r = lz_fstat,
};
static int added;
static void add(void) { added = AddDevice(&dev) >= 0; }

/* a descriptor for a file that is there; -1: open it the usual way */
int wnx_lazy_open(struct _reent *r, const char *path) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, add);
    char p[LZ_PATH + 8];
    if (!added || strlen(path) >= LZ_PATH) return -1;
    snprintf(p, sizeof p, "wnlz:%s", path);
    int e = r->_errno, fd = __real__open_r(r, p, O_RDONLY, 0);
    if (fd < 0) r->_errno = e; else __atomic_add_fetch(&wnx_lazy_opens, 1, __ATOMIC_RELAXED);
    return fd;
}
