/* The machine side for tests on a computer. Not used on the console. */
#ifndef __3DS__
#define _DARWIN_C_SOURCE 1
#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/ucontext.h>
#include "diag_int.h"

uint64_t port_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 10000000u + (uint64_t)t.tv_nsec / 100;
}

void port_sleep_ms(uint32_t ms)
{
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000 };
    nanosleep(&t, 0);
}

uint32_t port_disk_calls_elsewhere;     /* file operations on other threads than the library's own */
static __thread int is_ours;
void port_disk(void)
{
    static int ms = -1;
    if (ms < 0) { const char *e = getenv("DIAG_TEST_DISK_MS"); ms = e ? atoi(e) : 0; }
    if (!is_ours) AADD(&port_disk_calls_elsewhere, 1);
    if (ms) port_sleep_ms((uint32_t)ms);
}

int port_list(const char *dir, void (*fn)(void *, const char *, uint32_t), void *user)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    int n = 0;
    port_disk();
    if (!d) return -1;
    while ((de = readdir(d))) {
        struct stat st;
        if (++n % 16 == 0) port_disk();
        if (!fstatat(dirfd(d), de->d_name, &st, 0) && S_ISREG(st.st_mode)) fn(user, de->d_name, (uint32_t)st.st_size);
    }
    closedir(d);
    return 0;
}

static pthread_t threads[2];
static void (*entry[2])(void);
static uint32_t ended[2];
static __thread int is_writer;
static void *run(void *p) { is_ours = 1; is_writer = p == &entry[0]; (*(void (**)(void))p)(); ASTORE(&ended[!is_writer], 1); return 0; }

int port_start_thread(int which, void (*fn)(void), int core)
{
    (void)core;
    entry[which] = fn;
    ended[which] = 0;
    return pthread_create(&threads[which], 0, run, &entry[which]);
}
int port_join_thread(int which, int ms)
{
    for (int i = 0; ms >= 0 && !ALOAD(&ended[which]); i++) {
        if (i >= ms) return 0;
        port_sleep_ms(1);
    }
    pthread_join(threads[which], 0);
    return 1;
}

/* Reads across stack frames on purpose, which the address sanitizer would report. */
__attribute__((no_sanitize("address", "thread"), noinline))
static void copy_raw(uint8_t *dst, uintptr_t from, uint32_t n)
{ for (uint32_t i = 0; i < n; i++) dst[i] = ((const volatile uint8_t *)from)[i]; }

static __thread struct thread_slot *here;
void port_thread_enter(struct thread_slot *s) { here = s; }

uint32_t port_copy_stack(struct thread_slot *s, void *dst, uint32_t cap, uint64_t *addr)
{
    uintptr_t sp = RLOAD(&s->stack_hint);
    if (!sp) return 0;
    uintptr_t from = (sp - cap * 3 / 4) & ~(uintptr_t)7;
    *addr = from;
    copy_raw(dst, from, cap);
    return cap;
}

void port_copy_raw(void *dst, uintptr_t from, uint32_t len) { copy_raw(dst, from, len); }

static void on_signal(int sig, siginfo_t *si, void *uc_)
{
    ucontext_t *uc = uc_;
    while (!acas(&G.crash_claim, 0, 1)) {       /* a hang or another crash is being saved */
        if (is_writer) { ASTORE(&G.on, 0); writer_emergency(); _exit(99); }
        port_sleep_ms(10);
    }
    struct crash_info *c = &G.crash;
    memset(c, 0, offsetof(struct crash_info, stack));
    c->kind = 1;
    c->thread = here ? (uint32_t)(here - G.slot) : 255;
    c->type = (uint32_t)sig;
    c->far = (uint32_t)(uintptr_t)si->si_addr;
    c->frame = RLOAD(&G.frame);
    c->active = here ? RLOAD(&here->active) : 0;
#if defined(__APPLE__) && defined(__arm64__)
    for (int i = 0; i < 29; i++) c->regs[i] = uc->uc_mcontext->__ss.__x[i];
    c->regs[29] = uc->uc_mcontext->__ss.__fp;
    c->regs[30] = uc->uc_mcontext->__ss.__lr;
    c->regs[31] = uc->uc_mcontext->__ss.__sp;
    c->regs[32] = uc->uc_mcontext->__ss.__pc;
    c->reg_count = 33;
    c->stack_addr = c->regs[31];
    c->stack_len = 1024;
    copy_raw(c->stack, (uintptr_t)c->regs[31], 1024);
#else
    (void)uc;
#endif
    if (is_writer) writer_emergency();
    else {
        ASTORE(&G.crash_state, 1);
        for (int i = 0; i < (ALOAD(&G.ready) ? 800 : 3000) && ALOAD(&G.crash_state) != 2; i++) port_sleep_ms(10);
    }
    _exit(99);
}

int port_init(void)
{
    static uint8_t alt[65536];
    static const int sig[] = { SIGSEGV, SIGBUS, SIGILL, SIGTRAP };
    stack_t st = { .ss_sp = alt, .ss_size = sizeof alt };
    struct sigaction sa;
    if (!getenv("DIAG_TEST_CRASH")) return 0;
    memset(&sa, 0, sizeof sa);
    sigaltstack(&st, 0);
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int i = 0; i < 4; i++) sigaction(sig[i], &sa, 0);
    return 0;
}
void port_exit(void) {}

int port_random(void *dst, size_t len) { arc4random_buf(dst, len); return 0; }
void port_describe(char *out, size_t cap) { snprintf(out, cap, "console=host\npointer_bits=%d\n", (int)sizeof(void *) * 8); }
void port_sample(int32_t *wifi, int32_t *battery, uint32_t *free_kb) { *wifi = -1; *battery = -1; *free_kb = 0; }
int port_default_screen(int which, uint16_t *dst) { (void)which; (void)dst; return 0; }
int port_net_allowed(uint32_t ip) { return ip >> 24 == 127; }
const char *port_default_dir(void) { return "diag"; }

int port_free_bytes(uint64_t *bytes)
{
    struct statvfs s;
    if (statvfs(G.dir, &s)) return -1;
    *bytes = (uint64_t)s.f_bavail * s.f_frsize;
    return 0;
}

int port_places(struct port_place *out, int cap, uint16_t port)     /* DIAG_TEST_PORTS: "1234,1235" */
{
    const char *e = getenv("DIAG_TEST_PORTS"), *stuck = getenv("DIAG_TEST_STUCK_MS");
    int n = 0;
    if (stuck) port_sleep_ms((uint32_t)atoi(stuck));        /* as a socket call that does not return */
    if (!e && cap) out[n++] = (struct port_place){ 0x7F000001, port };
    while (e && *e && n < cap) {
        out[n++] = (struct port_place){ 0x7F000001, (uint16_t)strtoul(e, (char **)&e, 10) };
        if (*e) e++;
    }
    return n;
}
#endif
