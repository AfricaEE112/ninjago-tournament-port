/* Bionic (Android libc) compatibility layer on top of glibc.
 * Only what libLEGO_M1.so actually imports is implemented. */
#define _GNU_SOURCE
#define _LARGEFILE64_SOURCE
#include "port.h"
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* ---------------------------------------------------------------- stdio */
/* bionic exports __sF[3] (stdin/stdout/stderr) as FILE structs of 84 bytes, and
 * game code reads fp->_file (offset 14) directly instead of calling fileno().
 * So every FILE* we hand out is a fake bionic FILE that points to the real one. */
typedef struct {
    uint8_t *p;        /* 0  _p */
    int r, w;          /* 4  _r, 8 _w */
    int16_t flags;     /* 12 _flags */
    int16_t file;      /* 14 _file */
    uint8_t rest[84 - 16];
    FILE *real;        /* beyond the bionic struct */
    uint32_t magic;
} bfile;
#define BFILE_MAGIC 0xb10f11e5
static bfile fake_sF[3];

static FILE *real_fp(void *fp) {
    bfile *b = fp;
    if (b == &fake_sF[0]) return stdin;
    if (b == &fake_sF[1]) return stdout;
    if (b == &fake_sF[2]) return stderr;
    if (b && b->magic == BFILE_MAGIC) return b->real;
    return fp;
}

static void *b_fopen(const char *path, const char *mode) {
    char buf[1024];
    const char *p = port_map_path(path, buf, sizeof(buf));
    FILE *f = fopen(p, mode);
    if (port_cfg.log_files) LOG("fopen(%s, %s) -> %p", p, mode, (void *)f);
    if (!f) return NULL;
    bfile *b = calloc(1, sizeof(bfile));
    b->real = f;
    b->file = (int16_t)fileno(f);
    b->flags = 0x0004; /* __SRD, harmless */
    b->magic = BFILE_MAGIC;
    return b;
}
static int b_fclose(void *fp) {
    bfile *b = fp;
    FILE *f = real_fp(fp);
    int r = fclose(f);
    if (b && b->magic == BFILE_MAGIC) { b->magic = 0; free(b); }
    return r;
}
static int b_fflush(void *fp) { return fflush(fp ? real_fp(fp) : NULL); }
static int b_fgetc(void *fp) { return fgetc(real_fp(fp)); }
static int b_fputc(int c, void *fp) { return fputc(c, real_fp(fp)); }
static int b_fputs(const char *s, void *fp) { return fputs(s, real_fp(fp)); }
static size_t b_fread(void *p, size_t s, size_t n, void *fp) { return fread(p, s, n, real_fp(fp)); }
static size_t b_fwrite(const void *p, size_t s, size_t n, void *fp) { return fwrite(p, s, n, real_fp(fp)); }
static int b_fseek(void *fp, long off, int wh) { return fseek(real_fp(fp), off, wh); }
static long b_ftell(void *fp) { return ftell(real_fp(fp)); }
static void b_rewind(void *fp) { rewind(real_fp(fp)); }
static int b_ungetc(int c, void *fp) { return ungetc(c, real_fp(fp)); }
static int b_fprintf(void *fp, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(real_fp(fp), fmt, ap);
    va_end(ap);
    return r;
}

static int b_open(const char *path, int flags, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    const char *p = port_map_path(path, buf, sizeof(buf));
    int fd = open(p, flags, mode);
    if (port_cfg.log_files) LOG("open(%s, 0x%x) -> %d", p, flags, fd);
    return fd;
}
/* bionic's struct stat on 32-bit ARM/x86 has the kernel stat64 layout = glibc stat64 */
static int b_stat(const char *path, struct stat64 *st) {
    char buf[1024];
    const char *p = port_map_path(path, buf, sizeof(buf));
    int r = stat64(p, st);
    if (port_cfg.log_files) LOG("stat(%s) -> %d", p, r);
    return r;
}
static int b_mkdir(const char *path, mode_t mode) {
    char buf[1024];
    return mkdir(port_map_path(path, buf, sizeof(buf)), mode);
}
static int b_remove(const char *path) {
    char buf[1024];
    return remove(port_map_path(path, buf, sizeof(buf)));
}

/* ---------------------------------------------------------------- ctype */
/* bionic (OpenBSD) style tables; the exported symbols are pointers. */
#define B_U 0x01
#define B_L 0x02
#define B_N 0x04
#define B_S 0x08
#define B_P 0x10
#define B_C 0x20
#define B_X 0x40
#define B_B 0x80
static char ctype_table[257];
static short tolower_table[257], toupper_table[257];
const char *b_ctype_ = ctype_table;
const short *b_tolower_tab_ = tolower_table;
const short *b_toupper_tab_ = toupper_table;

static void init_ctype(void) {
    ctype_table[0] = 0;
    tolower_table[0] = toupper_table[0] = -1;
    for (int c = 0; c < 256; c++) {
        char fl = 0;
        if (c < 128) {
            if (isupper(c)) fl |= B_U;
            if (islower(c)) fl |= B_L;
            if (isdigit(c)) fl |= B_N;
            if (isspace(c)) fl |= B_S;
            if (ispunct(c)) fl |= B_P;
            if (iscntrl(c)) fl |= B_C;
            if (isxdigit(c) && !isdigit(c)) fl |= B_X;
            if (c == ' ') fl |= B_B;
        }
        ctype_table[c + 1] = fl;
        tolower_table[c + 1] = (c < 128) ? tolower(c) : c;
        toupper_table[c + 1] = (c < 128) ? toupper(c) : c;
    }
}

/* ---------------------------------------------------------------- misc libc */
uint32_t b_stack_chk_guard = 0x2a2b3c4d;
static void b_stack_chk_fail(void) { LOG("FATAL: stack corruption detected"); abort(); }
static void b_assert2(const char *file, int line, const char *func, const char *msg) {
    LOG("FATAL: assert %s:%d %s: %s", file, line, func, msg);
    abort();
}
static int *b_errno(void) { return &errno; }
static int b_cxa_atexit(void *f, void *a, void *d) { (void)f; (void)a; (void)d; return 0; }
static void b_cxa_finalize(void *d) { (void)d; }
static int b_aeabi_atexit(void *a, void *f, void *d) { (void)f; (void)a; (void)d; return 0; }
static void *b_unwind_find_exidx(uintptr_t pc, int *count) {
    (void)pc;
    *count = (int)port_game.exidx_count;
    return port_game.exidx;
}

/* x86 C++ unwinder finds .eh_frame through dl_iterate_phdr */
#include <link.h>
static int b_dl_iterate_phdr(int (*cb)(struct dl_phdr_info *, size_t, void *), void *data) {
    struct dl_phdr_info info;
    memset(&info, 0, sizeof(info));
    info.dlpi_addr = (ElfW(Addr))port_game.base;
    info.dlpi_name = "libLEGO_M1.so";
    info.dlpi_phdr = port_game.phdr;
    info.dlpi_phnum = port_game.phnum;
    return cb(&info, sizeof(info), data);
}

/* dlopen/dlsym: the game only uses these for optional GL/EGL extensions */
static void *b_dlopen(const char *name, int flags) {
    (void)flags;
    LOG("dlopen(%s)", name ? name : "NULL");
    return (void *)0x1;
}
static int b_dlclose(void *h) { (void)h; return 0; }
static void *b_dlsym(void *h, const char *name) {
    (void)h;
    void *p = port_lookup_import(name);
    if (!p) p = port_gl_proc(name);
    LOG("dlsym(%s) -> %p", name, p);
    return p;
}

/* ---------------------------------------------------------------- pthread */
/* bionic 32-bit: pthread_mutex_t / pthread_cond_t / sem_t are 4 bytes, so we
 * keep a pointer to a heap-allocated glibc object in that word. */
static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;
#define BIONIC_MUTEX_RECURSIVE_INIT 0x4000
#define BIONIC_MUTEX_ERRORCHECK_INIT 0x8000

static pthread_mutex_t *mutex_get(uint32_t *m) {
    uint32_t v = __atomic_load_n(m, __ATOMIC_ACQUIRE);
    if (v && v != BIONIC_MUTEX_RECURSIVE_INIT && v != BIONIC_MUTEX_ERRORCHECK_INIT)
        return (pthread_mutex_t *)(uintptr_t)v;
    pthread_mutex_lock(&init_lock);
    v = *m;
    if (!v || v == BIONIC_MUTEX_RECURSIVE_INIT || v == BIONIC_MUTEX_ERRORCHECK_INIT) {
        pthread_mutex_t *nm = malloc(sizeof(*nm));
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, v == BIONIC_MUTEX_RECURSIVE_INIT ? PTHREAD_MUTEX_RECURSIVE
                                       : v == BIONIC_MUTEX_ERRORCHECK_INIT ? PTHREAD_MUTEX_ERRORCHECK
                                                                           : PTHREAD_MUTEX_NORMAL);
        pthread_mutex_init(nm, &a);
        pthread_mutexattr_destroy(&a);
        __atomic_store_n(m, (uint32_t)(uintptr_t)nm, __ATOMIC_RELEASE);
        v = (uint32_t)(uintptr_t)nm;
    }
    pthread_mutex_unlock(&init_lock);
    return (pthread_mutex_t *)(uintptr_t)v;
}
static int b_mutexattr_init(int32_t *a) { *a = 0; return 0; }
static int b_mutexattr_settype(int32_t *a, int t) { *a = t; return 0; }
static int b_mutex_init(uint32_t *m, const int32_t *attr) {
    int type = attr ? *attr : 0;
    *m = type == 1 ? BIONIC_MUTEX_RECURSIVE_INIT : type == 2 ? BIONIC_MUTEX_ERRORCHECK_INIT : 0;
    mutex_get(m);
    return 0;
}
static int b_mutex_destroy(uint32_t *m) {
    uint32_t v = *m;
    if (v && v != BIONIC_MUTEX_RECURSIVE_INIT && v != BIONIC_MUTEX_ERRORCHECK_INIT) {
        pthread_mutex_destroy((pthread_mutex_t *)(uintptr_t)v);
        free((void *)(uintptr_t)v);
    }
    *m = 0;
    return 0;
}
static int b_mutex_lock(uint32_t *m) { return pthread_mutex_lock(mutex_get(m)); }
static int b_mutex_trylock(uint32_t *m) { return pthread_mutex_trylock(mutex_get(m)); }
static int b_mutex_unlock(uint32_t *m) { return pthread_mutex_unlock(mutex_get(m)); }

static pthread_cond_t *cond_get(uint32_t *c) {
    uint32_t v = __atomic_load_n(c, __ATOMIC_ACQUIRE);
    if (v) return (pthread_cond_t *)(uintptr_t)v;
    pthread_mutex_lock(&init_lock);
    if (!*c) {
        pthread_cond_t *nc = malloc(sizeof(*nc));
        pthread_cond_init(nc, NULL);
        __atomic_store_n(c, (uint32_t)(uintptr_t)nc, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&init_lock);
    return (pthread_cond_t *)(uintptr_t)*c;
}
static int b_cond_init(uint32_t *c, const void *a) { (void)a; *c = 0; cond_get(c); return 0; }
static int b_cond_destroy(uint32_t *c) {
    if (*c) { pthread_cond_destroy((pthread_cond_t *)(uintptr_t)*c); free((void *)(uintptr_t)*c); }
    *c = 0;
    return 0;
}
static int b_cond_wait(uint32_t *c, uint32_t *m) { return pthread_cond_wait(cond_get(c), mutex_get(m)); }
static int b_cond_signal(uint32_t *c) { return pthread_cond_signal(cond_get(c)); }
static int b_cond_broadcast(uint32_t *c) { return pthread_cond_broadcast(cond_get(c)); }

/* bionic pthread_attr_t: flags, stack_base, stack_size, guard_size, sched_policy, sched_priority */
typedef struct { uint32_t flags; void *stack_base; size_t stack_size; size_t guard_size; int32_t policy; int32_t prio; } b_attr;
static int b_attr_init(b_attr *a) { memset(a, 0, sizeof(*a)); a->stack_size = 1024 * 1024; return 0; }
static int b_attr_destroy(b_attr *a) { (void)a; return 0; }
static int b_attr_setdetachstate(b_attr *a, int st) { if (st) a->flags |= 1; else a->flags &= ~1u; return 0; }
static int b_pthread_create(pthread_t *t, const b_attr *a, void *(*fn)(void *), void *arg) {
    pthread_attr_t ga;
    pthread_attr_init(&ga);
    size_t ss = (a && a->stack_size) ? a->stack_size : 1024 * 1024;
    if (ss < 256 * 1024) ss = 256 * 1024;
    pthread_attr_setstacksize(&ga, ss);
    if (a && (a->flags & 1)) pthread_attr_setdetachstate(&ga, PTHREAD_CREATE_DETACHED);
    int r = pthread_create(t, &ga, fn, arg);
    pthread_attr_destroy(&ga);
    return r;
}
static int b_setschedparam(pthread_t t, int pol, const struct sched_param *p) {
    pthread_setschedparam(t, pol, p); /* usually EPERM on Linux; ignore */
    return 0;
}

static int b_sem_init(uint32_t *s, int pshared, unsigned v) {
    sem_t *ns = malloc(sizeof(sem_t));
    int r = sem_init(ns, pshared, v);
    *s = (uint32_t)(uintptr_t)ns;
    return r;
}
static int b_sem_destroy(uint32_t *s) { sem_t *p = (sem_t *)(uintptr_t)*s; int r = sem_destroy(p); free(p); return r; }
static int b_sem_post(uint32_t *s) { return sem_post((sem_t *)(uintptr_t)*s); }
static int b_sem_wait(uint32_t *s) {
    int r;
    while ((r = sem_wait((sem_t *)(uintptr_t)*s)) == -1 && errno == EINTR) {}
    return r;
}

/* ---------------------------------------------------------------- math (softfp on ARM) */
#define F1(n) static SOFTFP float b_##n(float x) { return n(x); }
#define D1(n) static SOFTFP double b_##n(double x) { return n(x); }
F1(acosf) F1(atanf) F1(ceilf) F1(cosf) F1(floorf) F1(log10f) F1(sinf) F1(sqrtf)
D1(asin) D1(ceil) D1(cos) D1(floor) D1(log10) D1(sin) D1(sqrt)
static SOFTFP float b_atan2f(float y, float x) { return atan2f(y, x); }
static SOFTFP float b_powf(float x, float y) { return powf(x, y); }
static SOFTFP double b_pow(double x, double y) { return pow(x, y); }
static SOFTFP double b_fmod(double x, double y) { return fmod(x, y); }
static SOFTFP int b_isfinitef(float x) { return isfinite(x); }
static SOFTFP double b_strtod(const char *s, char **e) { return strtod(s, e); }

/* ---------------------------------------------------------------- import table */
#define I(n) { #n, (void *)n }
#define B(n, f) { n, (void *)f }

static const so_import libc_imports[] = {
    B("__sF", fake_sF), B("_ctype_", &b_ctype_), B("_tolower_tab_", &b_tolower_tab_),
    B("_toupper_tab_", &b_toupper_tab_), B("__stack_chk_guard", &b_stack_chk_guard),
    B("__stack_chk_fail", b_stack_chk_fail), B("__assert2", b_assert2), B("__errno", b_errno),
    B("__cxa_atexit", b_cxa_atexit), B("__cxa_finalize", b_cxa_finalize),
    B("__aeabi_atexit", b_aeabi_atexit), B("__gnu_Unwind_Find_exidx", b_unwind_find_exidx),
    B("dlopen", b_dlopen), B("dl_iterate_phdr", b_dl_iterate_phdr), I(pthread_once), B("dlsym", b_dlsym), B("dlclose", b_dlclose),
    /* stdio / files */
    B("fopen", b_fopen), B("fclose", b_fclose), B("fflush", b_fflush), B("fgetc", b_fgetc),
    B("fputc", b_fputc), B("fputs", b_fputs), B("fread", b_fread), B("fwrite", b_fwrite),
    B("fseek", b_fseek), B("ftell", b_ftell), B("rewind", b_rewind), B("ungetc", b_ungetc),
    B("fprintf", b_fprintf), B("open", b_open), B("stat", b_stat), B("mkdir", b_mkdir),
    B("remove", b_remove), I(close), I(mmap), I(munmap),
    I(snprintf), I(sprintf), I(vsnprintf), I(vsprintf), I(sscanf),
    /* strings / memory */
    I(malloc), I(free), I(realloc), I(memcmp), I(memcpy), I(memmove), I(memset),
    I(strcasecmp), I(strcat), I(strchr), I(strcmp), I(strcpy), I(strerror), I(strftime), I(strlen),
    I(strncasecmp), I(strncat), I(strncmp), I(strncpy), I(strrchr), I(strstr), I(strtok),
    I(strtol), I(strtoul), B("strtod", b_strtod), I(atoi), I(atol), I(qsort), I(bsearch), I(lrand48),
    /* process / time */
    I(abort), I(raise), I(sleep), I(usleep), I(time), I(localtime), I(gettimeofday),
    I(sched_get_priority_max), I(sched_get_priority_min),
    /* pthread */
    B("pthread_attr_init", b_attr_init), B("pthread_attr_destroy", b_attr_destroy),
    B("pthread_attr_setdetachstate", b_attr_setdetachstate), B("pthread_create", b_pthread_create),
    I(pthread_join), I(pthread_self), I(pthread_equal), I(pthread_getschedparam),
    B("pthread_setschedparam", b_setschedparam), I(pthread_setname_np),
    I(pthread_key_create), I(pthread_key_delete), I(pthread_getspecific), I(pthread_setspecific),
    B("pthread_mutexattr_init", b_mutexattr_init), B("pthread_mutexattr_settype", b_mutexattr_settype),
    B("pthread_mutex_init", b_mutex_init), B("pthread_mutex_destroy", b_mutex_destroy),
    B("pthread_mutex_lock", b_mutex_lock), B("pthread_mutex_trylock", b_mutex_trylock),
    B("pthread_mutex_unlock", b_mutex_unlock),
    B("pthread_cond_init", b_cond_init), B("pthread_cond_destroy", b_cond_destroy),
    B("pthread_cond_wait", b_cond_wait), B("pthread_cond_signal", b_cond_signal),
    B("pthread_cond_broadcast", b_cond_broadcast),
    B("sem_init", b_sem_init), B("sem_destroy", b_sem_destroy), B("sem_post", b_sem_post),
    B("sem_wait", b_sem_wait),
    /* math */
    B("acosf", b_acosf), B("atanf", b_atanf), B("ceilf", b_ceilf), B("cosf", b_cosf),
    B("floorf", b_floorf), B("log10f", b_log10f), B("sinf", b_sinf), B("sqrtf", b_sqrtf),
    B("asin", b_asin), B("ceil", b_ceil), B("cos", b_cos), B("floor", b_floor), B("log10", b_log10),
    B("sin", b_sin), B("sqrt", b_sqrt), B("atan2f", b_atan2f), B("powf", b_powf), B("pow", b_pow),
    B("fmod", b_fmod), B("__isfinitef", b_isfinitef),
};

const so_import *bionic_imports(size_t *count) {
    init_ctype();
    for (int i = 0; i < 3; i++) { fake_sF[i].file = i; fake_sF[i].magic = BFILE_MAGIC; }
    fake_sF[0].real = stdin; fake_sF[1].real = stdout; fake_sF[2].real = stderr;
    *count = sizeof(libc_imports) / sizeof(libc_imports[0]);
    return libc_imports;
}
