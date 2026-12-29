/* textures and models in memory between loads (wn_nx_filecache.c) */
#pragma once
#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>
typedef struct {
    ssize_t (*read)(void *ctx, int fd, void *buf, size_t n);
    off_t (*lseek)(void *ctx, int fd, off_t off, int whence);
    int (*fstat)(void *ctx, int fd, struct stat *st);
} fc_real;
void fc_init(const fc_real *real);
void fc_opened(void *ctx, const char *path, int flags, int fd);
int fc_read(int fd, void *buf, size_t n, ssize_t *res);
int fc_lseek(int fd, off_t off, int whence, off_t *res);
void fc_closed(int fd);
void fc_stats(unsigned long *hits, unsigned long *misses, size_t *bytes);
size_t fc_drop(void);     /* memory has run out: every file not open goes, the cache stays small from now on; bytes given back */
