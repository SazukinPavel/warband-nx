/* host test of runtime/nx/wn_nx_pack.c: every file of glsl.pack and data.pack (tools/nxpack.py), opened the ways the
 * game spells its paths, must read back through the "wnpk:" device byte for byte as the file in the game folder;
 * other files are not taken. The console's game folder (sdmc:/switch/warband/) is mapped to the folder of the packs.
 * cc -U_FORTIFY_SOURCE -I stub -c -DWN_NX_GAMEDIR='"sdmc:/switch/warband/"' -Dopen=test_open ../../runtime/nx/wn_nx_pack.c && cc pack_test.c wn_nx_pack.o -lpthread
 * usage: pack_test <game dir> <folder with the packs> [threads]: with threads, that many walk the files at once
 * (compressed packs: openers meet at the unpack helpers; build with -fsanitize=thread to check the locking) */
#include <pthread.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/iosupport.h>

int wnx_pack_path(const char *path, char *out, size_t n);
static const devoptab_t *dev;
int wnx_prof_my_index(void) { return 0; }
int AddDevice(const devoptab_t *d) { dev = d; return 0; }
_ssize_t __real__read_r(struct _reent *r, int fd, void *buf, size_t n) { (void)r; return read(fd, buf, n); }
_off_t __real__lseek_r(struct _reent *r, int fd, _off_t off, int whence) { (void)r; return lseek(fd, off, whence); }
static const char *packdir;
int test_open(const char *path, int flags, ...) {
    char p[512];
    if (!strncmp(path, "sdmc:/switch/warband/", 21)) { snprintf(p, sizeof p, "%s/%s", packdir, path + 21); path = p; }
    return open(path, flags);
}

static int check(const char *game, const char *folder, const char *name, const char *spelling) {
    char disk[512], path[512], packed[224];
    snprintf(disk, sizeof disk, "%s/%s/%s", game, folder, name);
    snprintf(path, sizeof path, spelling, folder, name);
    if (!wnx_pack_path(path, packed, sizeof packed)) { printf("FAIL not in a pack: %s\n", path); return 1; }
    FILE *f = fopen(disk, "rb");
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *want = malloc((size_t)n + 1), *got = malloc((size_t)n + 16);
    if (fread(want, 1, (size_t)n, f) != (size_t)n) return 1;
    fclose(f);
    struct _reent r = {0};
    char fs[64];
    if (dev->open_r(&r, fs, packed, O_RDONLY, 0)) { printf("FAIL open %s\n", packed); return 1; }
    struct stat st;
    dev->fstat_r(&r, fs, &st);
    /* as std::ifstream / fread / the texture cache do it: size from the end, back to the start, read in pieces */
    long end = (long)dev->seek_r(&r, fs, 0, SEEK_END);
    dev->seek_r(&r, fs, 0, SEEK_SET);
    long got_n = 0, k;
    size_t piece = n > 65536 ? 65521 : 7;
    while ((k = (long)dev->read_r(&r, fs, got + got_n, piece)) > 0) got_n += k;
    dev->close_r(&r, fs);
    int bad = st.st_size != n || end != n || got_n != n || memcmp(want, got, (size_t)n);
    if (bad) printf("FAIL %s: size %ld, stat %ld, end %ld, read %ld\n", path, n, (long)st.st_size, end, got_n);
    free(want); free(got);
    return bad;
}

static const char *game_dir;
static int walk(void);
static void *walker(void *p) { (void)p; return (void *)(intptr_t)walk(); }
int main(int argc, char **argv) {
    game_dir = argc > 1 ? argv[1] : ".";
    packdir = argc > 2 ? argv[2] : ".";
    int nt = argc > 3 ? atoi(argv[3]) : 0, bad = 0;
    if (nt < 2) return walk() != 0;
    pthread_t t[16];
    for (int i = 0; i < nt && i < 16; i++) pthread_create(&t[i], NULL, walker, NULL);
    for (int i = 0; i < nt && i < 16; i++) { void *r; pthread_join(t[i], &r); bad += (int)(intptr_t)r; }
    printf("%d threads: %d failures\n", nt, bad);
    return bad != 0;
}
/* PACK_MOD=<folder>: that mod's files from its mod.pack (built with WN_NX_GAMEDIR = the game folder itself), each
 * texture opened twice as the game does; then back and forth between the mod's and the game's files */
static int walk_mod(const char *mod) {
    static const char *const sub[][4] = {{"Resource", ".brf"}, {"Textures", ".dds"}, {"Sounds", ".flac", ".ogg", ".wav"}};
    int files = 0, bad = 0;
    for (int d = 0; d < 3; d++) {
        char folder[200], p[512];
        snprintf(folder, sizeof folder, "Modules/%s/%s", mod, sub[d][0]);
        snprintf(p, sizeof p, "%s/%s", game_dir, folder);
        struct dirent **l;
        int n = scandir(p, &l, NULL, alphasort);
        for (int i = 0; i < n; i++) {
            size_t k = strlen(l[i]->d_name);
            for (int x = 1; x < 4 && sub[d][x]; x++) {
                size_t xl = strlen(sub[d][x]);
                if (k <= xl || strcasecmp(l[i]->d_name + k - xl, sub[d][x])) continue;
                files++;
                bad += check(game_dir, folder, l[i]->d_name, "%s/%s");
                bad += check(game_dir, folder, l[i]->d_name, "./%s/%s");
                if (files % 37 == 0) bad += check(game_dir, "Textures", files % 2 ? "stone_wall_2.dds" : "stone_wall_5.dds", "%s/%s");
            }
        }
    }
    char out[224];
    if (wnx_pack_path("Modules/Native/Textures/x.dds", out, sizeof out)) bad++;
    printf("%s: %d files, %d failures\n", mod, files, bad);
    return bad != 0;
}
static int walk(void) {
    if (getenv("PACK_MOD")) return walk_mod(getenv("PACK_MOD"));
    const char *game = game_dir;
    const char *spellings[] = {"%s/%s", "./%s/%s", "sdmc:/switch/warband/%s/%s"};
    const char *folders[][2] = {{"GLShaders", ".glsl"}, {"GLShadersOptimized", ".glsl"}, {"Textures", ".dds"}, {"CommonRes", ".brf"},
                                {"Sounds", ".ogg"}, {"Sounds", ".wav"}, {"TexturesHD", ".dds"}};
    int files = 0, bad = 0, nf = getenv("PACK_HD") ? 7 : 6;     /* PACK_HD=1: a pack made with WN_PACK_HD=1 */
    for (int d = 0; d < nf; d++) {
        char p[512];
        snprintf(p, sizeof p, "%s/%s", game, folders[d][0]);
        DIR *dir = opendir(p);
        struct dirent *e;
        while (dir && (e = readdir(dir))) {
            size_t l = strlen(e->d_name), xl = strlen(folders[d][1]);
            if (l > xl && !strcasecmp(e->d_name + l - xl, folders[d][1])) {
                files++;
                for (int s = 0; s < 3; s++) bad += check(game, folders[d][0], e->d_name, spellings[s]);
            }
        }
        if (dir) closedir(dir);
    }
    char out[224];
    const char *not_ours[] = {"Data/font_data.xml", "GLShaders/no_such_shader.glsl", "nofolder.glsl", "Textures/no_such.dds",
                              "Modules/Native/Textures/x.dds", "Textures/languages/cns/font.dds"};
    for (int i = 0; i < 6; i++) if (wnx_pack_path(not_ours[i], out, sizeof out)) { printf("FAIL taken: %s\n", not_ours[i]); bad++; }
    printf("%d files x 3 spellings, %d failures\n", files, bad);
    return bad != 0;
}
