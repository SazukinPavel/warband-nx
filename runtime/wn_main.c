/* Host runtime for the lifted game: data image, relocation, TLS, guest stacks, dispatch fallback, traps.
 * Portable part + the Linux main(); the Switch main() is in nx/wn_nx_main.c. */
#define _GNU_SOURCE
#include "wn_decls.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <malloc.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#ifndef __SWITCH__
#include <sys/mman.h>
#endif
#include "wn_host.h"
#define WN_STR2(x) #x
#define WN_STR(x) WN_STR2(x)
#ifdef WN_DIFF
#include "wn_diff.h"
#endif
#ifndef __SWITCH__
#include <signal.h>
#include <execinfo.h>
#include <dlfcn.h>
#include <ucontext.h>
#endif

__thread v4f wn_xr[2];
__thread uint8_t wn_tls_block[2 * WN_TP_OFF] __attribute__((aligned(64)));
__thread uint64_t wn_native_tgt;
__thread uint64_t wn_native_ticks;
__thread uint32_t wn_rand_seed = 1;     /* the game's vc_rand_seed, per thread (initial value of the original) */     /* counter ticks spent in native (GL) calls: wnx_prof */
__thread uint8_t wn_guest_tls[256] __attribute__((aligned(64)));
#if defined(WN_DYNIMG)
/* storage with 64 KB of slack: wn_imgp is placed at startup so that it keeps the original addresses
 * modulo 64 KB whatever the load address (see below) */
__asm__(".bss\n.balign 4096\nwn_img_storage: .zero " WN_STR(WN_IMG_HI - WN_IMG_LO) " + 0x10000\n"
        ".globl wn_img_link\n.set wn_img_link, wn_img_storage + (" WN_STR(WN_IMG_LO) " & 0xffff)\n.text\n");
extern char wn_img_storage[];
char *wn_imgp __attribute__((visibility("hidden")));
#elif !defined(WN_FIXED)
/* the image keeps the original addresses modulo 64 KB: with only page alignment the reloc build crashed
 * in rglRenderer::fill_buffers (some code depends on address bits above 12) */
__asm__(".bss\n.balign 65536\nwn_img_storage: .zero " WN_STR(WN_IMG_HI - WN_IMG_LO) " + (" WN_STR(WN_IMG_LO) " & 0xffff)\n"
        ".globl wn_img\n.set wn_img, wn_img_storage + (" WN_STR(WN_IMG_LO) " & 0xffff)\n.text\n");
#endif

extern const wn_fentry wn_functab[];
extern const unsigned wn_nfunc;
extern const uint32_t wn_rel_data[];
extern const unsigned wn_nrel_data;
extern const wn_relptr wn_rel_ptr[];
extern const unsigned wn_nrel_ptr;
extern const wn_relptr wn_rel_code[];
extern const unsigned wn_nrel_code;
extern const wn_pltent wn_plttab[];
extern const wn_reltls wn_rel_tls[];
extern const unsigned wn_nrel_tls;
extern const wn_imgseg wn_segs[];
extern const unsigned wn_nsegs;
extern const uint64_t wn_tls_image_size;
extern const wn_ufn wn_guest_main, wn_guest_init, wn_guest_fini;

int wn_verbose;

char *wn_image_base(void) {
#ifdef WN_FIXED
    return (char *)(uintptr_t)WN_IMG_LO;
#elif defined(WN_DYNIMG)
    if (!wn_imgp) wn_imgp = wn_img_storage + ((WN_IMG_LO - (uint64_t)(uintptr_t)wn_img_storage) & 0xffff);
    return wn_imgp;
#else
    return wn_img;
#endif
}

/* ---------------------------------------------------------------- diagnostics */
const wn_fentry *wn_func_of(uint64_t guest) {
    unsigned lo = 0, hi = wn_nfunc;
    while (lo < hi) {
        unsigned m = (lo + hi) / 2;
        if (wn_functab[m].guest <= guest) lo = m + 1; else hi = m;
    }
    return lo ? &wn_functab[lo - 1] : NULL;
}

static void die(const char *what, uint64_t addr) {
    const wn_fentry *f = wn_func_of(addr);
    fprintf(stderr, "[wn] %s at guest %#llx (function %#llx + %#llx)\n", what, (unsigned long long)addr,
            f ? (unsigned long long)f->guest : 0ull, f ? (unsigned long long)(addr - f->guest) : 0ull);
    fflush(stderr);
    abort();
}
void wn_trap(uint64_t a) { die("trap", a); }
void wn_unreachable(uint64_t a) { die("returned from noreturn call", a); }
void wn_bad_switch(uint64_t a) { die("switch index out of range", a); }
void wn_unsupported(uint64_t a) { die("unsupported function", a); }
void wn_fatal(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[wn] fatal: "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
    va_end(ap); fflush(stderr); abort();
}

/* ---------------------------------------------------------------- dispatch fallback */
WN_UFN wn_uret wn_noop_ufn(WN_UPARAMS) { wn_uret r = {0, 0}; return r; }
wn_uret wn_native_thunk(WN_UPARAMS);
wn_ufn wn_ucall_slow(uint64_t t) {
    if (t >= WN_CODE_LO && t < WN_CODE_HI) {
        for (const wn_pltent *p = wn_plttab; p->stub; p++)
            if (p->stub == t) { wn_native_tgt = (uint64_t)(uintptr_t)p->fn; return wn_native_thunk; }
        const wn_fentry *f = wn_func_of(t);
        if (f && f->guest == t) {
            if (wn_verbose > 1) fprintf(stderr, "[wn] indirect call through unrelocated guest address %#llx\n", (unsigned long long)t);
            return f->fn;
        }
        die("indirect call into the middle of a function", t);
    }
    if (t < 0x10000) die("indirect call through null pointer", t);
    wn_native_tgt = t;          /* host function (GL via GLEW, libstdc++ vtables, ...) */
    return wn_native_thunk;
}

/* ---------------------------------------------------------------- TLS (fs:) */
void wn_tls_init_thread(void) {
#ifdef WN_DIFF
    return;
#endif
    uint64_t tp = wn_tp();
    memset(wn_tls_block, 0, sizeof wn_tls_block);
    *(uint64_t *)(uintptr_t)tp = tp;                /* fs:0 = TCB self pointer */
    *(uint64_t *)(uintptr_t)(tp + 0x28) = WN_CANARY;
}

/* ---------------------------------------------------------------- image */
static void load_image(const char *elf) {
    char *base = wn_image_base();
    size_t size = WN_IMG_HI - WN_IMG_LO;
#ifdef WN_FIXED
    void *p = mmap(base, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != base) wn_fatal("cannot map the data image at %p: %s", base, strerror(errno));
#endif
    FILE *fp = fopen(elf, "rb");
    if (!fp) wn_fatal("cannot open %s: %s", elf, strerror(errno));
    for (unsigned i = 0; i < wn_nsegs; i++) {
        const wn_imgseg *s = &wn_segs[i];
        if (fseek(fp, (long)s->fileoff, SEEK_SET) || fread(base + s->off, 1, s->size, fp) != s->size)
            wn_fatal("short read of %s", elf);
    }
    fclose(fp);
#ifndef WN_FIXED
#ifndef __SWITCH__
    /* guard: any access through an unrelocated static address faults with a recognisable address */
    if (!getenv("WN_NOGUARD"))
        mmap((void *)(uintptr_t)WN_IMG_LO, WN_IMG_HI - WN_IMG_LO, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
#endif
    uint64_t delta = (uint64_t)(uintptr_t)base - WN_IMG_LO;
    for (unsigned i = 0; i < wn_nrel_data; i++) *(uint64_t *)(base + wn_rel_data[i]) += delta;
#endif
#ifdef WN_DYNIMG
    /* WN_SC() values point into the link-time image */
    for (unsigned i = 0; i < wn_nrel_ptr; i++) {
        char *p = (char *)wn_rel_ptr[i].p;
        if (p >= wn_img_link && p < wn_img_link + size) p = base + (p - wn_img_link);
        *(uint64_t *)(base + wn_rel_ptr[i].off) = (uint64_t)(uintptr_t)p;
    }
#else
    for (unsigned i = 0; i < wn_nrel_ptr; i++) *(uint64_t *)(base + wn_rel_ptr[i].off) = (uint64_t)(uintptr_t)wn_rel_ptr[i].p;
#endif
    for (unsigned i = 0; i < wn_nrel_code; i++) *(uint64_t *)(base + wn_rel_code[i].off) = (uint64_t)(uintptr_t)wn_rel_code[i].p;
#ifdef WN_DIFF
    /* tpoff relative to the real fs base, pointing into wn_guest_tls */
    int64_t gt = (int64_t)((uint64_t)(uintptr_t)wn_guest_tls - wn_tp());
    for (unsigned i = 0; i < wn_nrel_tls; i++) *(int64_t *)(base + wn_rel_tls[i].off) = gt + wn_rel_tls[i].v + (int64_t)wn_tls_image_size;
#else
    for (unsigned i = 0; i < wn_nrel_tls; i++) *(int64_t *)(base + wn_rel_tls[i].off) = wn_rel_tls[i].v;
#endif
    if (wn_verbose)
        fprintf(stderr, "[wn] image %p..%p: %u data, %u host/code pointers relocated\n", base, base + size, wn_nrel_data, wn_nrel_ptr);
}

/* ---------------------------------------------------------------- guest stacks */
uint64_t wn_new_stack(size_t size) {
#ifdef __SWITCH__
    void *p = memalign(4096, size);
    if (!p) wn_fatal("guest stack: out of memory");
#else
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (p == MAP_FAILED) wn_fatal("guest stack: %s", strerror(errno));
#endif
    return ((uint64_t)(uintptr_t)p + size - 256) & ~15ull;
}

/* common start: image, TLS, guest stack, then the guest's __libc_start_main(main, ...) */
int wn_runtime_start(int argc, char **argv, const char *elf, size_t stack) {
    wn_tls_init_thread();
    extern int wnx_prof_thread(const char *) __attribute__((weak));
    extern void wnx_prof_set_logic(int) __attribute__((weak));
    if (wnx_prof_thread) wnx_prof_set_logic(wnx_prof_thread("logic"));
    load_image(elf);
    { extern void wn_fixes_init(void) __attribute__((weak)); if (wn_fixes_init) wn_fixes_init(); }     /* wn_native_fixes.c */
#ifdef WN_DIFF
    wn_diff_init(elf);
#endif
    uint64_t top = wn_new_stack(stack);
    return (int)wns___libc_start_main((uint64_t)(uintptr_t)wn_guest_main, (uint64_t)argc, (uint64_t)(uintptr_t)argv,
                                      (uint64_t)(uintptr_t)wn_guest_init, (uint64_t)(uintptr_t)wn_guest_fini, 0, top, top - 8);
}

#ifndef __SWITCH__
int main(int, char **, char **);
static void on_fault(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *uc = ctx;
    Dl_info di; dladdr((void *)&main, &di);
    uint64_t base = (uint64_t)(uintptr_t)di.dli_fbase;
#if defined(__x86_64__)
    uint64_t pc = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];
#else
    uint64_t pc = (uint64_t)uc->uc_mcontext.pc;
#endif
    fprintf(stderr, "[wn] signal %d at pc %#llx (exe+%#llx), fault addr %p\n", sig, (unsigned long long)pc,
            (unsigned long long)(pc - base), si->si_addr);
    void *bt[64]; int n = backtrace(bt, 64);
    for (int i = 0; i < n; i++) {
        Dl_info d;
        if (dladdr(bt[i], &d) && d.dli_fbase != di.dli_fbase)    /* shared library frame */
            fprintf(stderr, "  bt %s+%#llx (%s)\n", d.dli_fname, (unsigned long long)((uintptr_t)bt[i] - (uintptr_t)d.dli_fbase), d.dli_sname ? d.dli_sname : "?");
        else
            fprintf(stderr, "  bt exe+%#llx\n", (unsigned long long)((uint64_t)(uintptr_t)bt[i] - base));
    }
    fflush(stderr);
    _exit(128 + sig);
}

/* SIGUSR1: every thread prints its backtrace (debugging hangs) */
#include <dirent.h>
static void on_usr2(int sig) {
    (void)sig;
    Dl_info di; dladdr((void *)&main, &di);
    uint64_t base = (uint64_t)(uintptr_t)di.dli_fbase;
    void *bt[48]; int n = backtrace(bt, 48);
    char line[4096]; int k = snprintf(line, sizeof line, "[wn] thread %d:", (int)gettid());
    for (int i = 2; i < n && k < 4000; i++) k += snprintf(line + k, sizeof line - (size_t)k, " exe+%#llx", (unsigned long long)((uint64_t)(uintptr_t)bt[i] - base));
    fprintf(stderr, "%s\n", line);
}
static void on_usr1(int sig) {
    (void)sig;
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    while (d && (e = readdir(d))) if (e->d_name[0] != '.') tgkill(getpid(), atoi(e->d_name), SIGUSR2);
    if (d) closedir(d);
}

/* SIGRTMIN+5: dump the data image (debugging relocation: compare fixed vs reloc builds) */
static void on_dump(int sig) {
    (void)sig;
    const char *p = getenv("WN_DUMP"); if (!p) p = "/tmp/wn_image.bin";
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    uint64_t hdr[2] = {(uint64_t)(uintptr_t)wn_image_base(), WN_IMG_HI - WN_IMG_LO};
    if (write(fd, hdr, sizeof hdr) < 0 || write(fd, wn_image_base(), WN_IMG_HI - WN_IMG_LO) < 0) {}
    close(fd);
}

/* WN_SAMPLE=<file> (host test builds): a sampling profiler without perf - every 1 ms of CPU time (ITIMER_PROF)
 * the interrupted pc (as exe offset) and the thread id are appended to the file; tools/prof/samples.py names them */
#include <sys/time.h>
#include <sys/syscall.h>
static int sample_fd = -1, sample_frames, sample_bt;
static uint64_t sample_base;
volatile int wn_sample_gate = 1;     /* WN_SAMPLE_BENCH: 0 outside the benchmark's measured seconds (wn_nx_bench.c) */
static void on_sample(int sig, siginfo_t *si, void *ctx) {
    (void)sig; (void)si;
    if (!wn_sample_gate) return;
    ucontext_t *uc = ctx;
    uint64_t r[3] = {(uint64_t)uc->uc_mcontext.gregs[REG_RIP] - sample_base, (uint64_t)syscall(SYS_gettid), 0};
    if (sample_bt) {      /* WN_SAMPLE_BT: the main thread's call stacks: records of 32 words, pc then return addresses, 0 */
        if ((pid_t)syscall(SYS_gettid) != getpid()) return;
        void *b[40]; uint64_t o[32] = {(uint64_t)uc->uc_mcontext.gregs[REG_RIP] - sample_base};
        int n = backtrace(b, 40), k = 1;
        for (int i = 3; i < n && k < 32; i++) o[k++] = (uint64_t)(uintptr_t)b[i] - sample_base;
        if (write(sample_fd, o, sizeof o) < 0) {}
        return;
    }
    if (sample_frames) {      /* WN_SAMPLE_FRAMES: the frame number too (24-byte records): long frames apart */
        extern uint64_t wn_sample_frame __attribute__((weak));
        r[2] = &wn_sample_frame ? wn_sample_frame : 0;
    }
    if (write(sample_fd, r, sample_frames ? sizeof r : 2 * sizeof r[0]) < 0) {}
}
static void sample_maps(void) {
    char p[600], buf[4096];
    snprintf(p, sizeof p, "%s.maps", getenv("WN_SAMPLE"));
    int in = open("/proc/self/maps", O_RDONLY), out = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ssize_t k;
    while (in >= 0 && out >= 0 && (k = read(in, buf, sizeof buf)) > 0) if (write(out, buf, (size_t)k) < 0) break;
    char b[32]; int n = snprintf(b, sizeof b, "base %llx\n", (unsigned long long)sample_base);
    if (out >= 0 && write(out, b, (size_t)n) < 0) {}
    if (in >= 0) close(in);
    if (out >= 0) close(out);
}
static void sampler_start(void) {
    const char *p = getenv("WN_SAMPLE");
    if (!p) return;
    sample_fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
    if (sample_fd < 0) return;
    if (getenv("WN_SAMPLE_BENCH")) wn_sample_gate = 0;
    sample_frames = getenv("WN_SAMPLE_FRAMES") != NULL;
    sample_bt = getenv("WN_SAMPLE_BT") != NULL;
    if (sample_bt) { void *b[4]; backtrace(b, 4); }      /* loads the unwinder now, not in the handler */
    Dl_info di; dladdr((void *)&main, &di);
    sample_base = (uint64_t)(uintptr_t)di.dli_fbase;
    atexit(sample_maps);      /* <file>.maps: the libraries' places, for the samples outside the exe (tools/prof) */
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_sample; sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, NULL);
    struct itimerval it = {{0, 1000}, {0, 1000}};
    setitimer(ITIMER_PROF, &it, NULL);
}

int main(int argc, char **argv, char **envp) {
    signal(SIGUSR1, on_usr1); signal(SIGUSR2, on_usr2); signal(SIGRTMIN + 5, on_dump);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    static char altstk[1 << 16]; stack_t ss = {.ss_sp = altstk, .ss_size = sizeof altstk};
    sigaltstack(&ss, NULL);
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGILL, &sa, NULL); sigaction(SIGFPE, &sa, NULL);
    sampler_start();
    if (getenv("WN_ABRT_BT")) sigaction(SIGABRT, &sa, NULL);     /* a backtrace for glibc's heap checks too */
    wn_verbose = getenv("WN_VERBOSE") ? atoi(getenv("WN_VERBOSE")) : 0;
    const char *elf = getenv("WN_ELF");
    if (!elf) elf = "mb_warband_linux";
    (void)envp;
    return wn_runtime_start(argc, argv, elf, 64 << 20);
}
#endif

int wn_block_prefix_off;     /* 1: the lifter's BLOCK_PREFIX code is skipped (the diff tester's WN_DIFF_SELF, runtime/wn_diff.c) */
