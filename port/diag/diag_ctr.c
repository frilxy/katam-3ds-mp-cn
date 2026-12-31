/* The machine side for the 3DS, old and new. */
#ifdef __3DS__
#include <3ds.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "diag_int.h"

_Static_assert(port_tick_hz == SYSCLOCK_ARM11, "tick rate");

uint64_t port_time(void) { return svcGetSystemTick(); }
void port_sleep_ms(uint32_t ms) { svcSleepThread((s64)ms * 1000000); }

/* ---- threads */

enum { STACK = 0x8000, HANDLER_STACK = 0x4000, HANDLERS = THREADS + 2 };
static Thread threads[2];
static uint32_t link_dead;
static void (*entry[2])(void);
static __thread int own_thread;     /* 1 writer, 2 link */
static void run(void *p) { int i = (int)(intptr_t)p; own_thread = i + 1; entry[i](); }

int port_start_thread(int which, void (*fn)(void), int core)
{
    static const int8_t order[] = { 2, 1, -2 };
    s32 prio = 0x30;
    bool is_new = true;
    if (R_FAILED(APT_CheckNew3DS(&is_new))) is_new = true;
    if (!is_new) core = 0;                          /* an Old 3DS has no core 2, and core 1 is the system's */
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio = prio + 8 > 0x3E ? 0x3E : prio + 8;       /* behind the game and its helpers */
    if (which == 1 && ALOAD(&link_dead)) return -1;     /* it crashed: off until the next start */
    entry[which] = fn;
    threads[which] = 0;
    if (core > 0) threads[which] = threadCreate(run, (void *)(intptr_t)which, STACK, prio, core, false);
    for (int i = is_new ? 0 : 2; i < 3 && !threads[which]; i++)
        threads[which] = threadCreate(run, (void *)(intptr_t)which, STACK, prio, order[i], false);
    return threads[which] ? 0 : -1;
}

/* In slices, because a thread that crashes meanwhile never ends. threadJoin returns 0 only if the thread has ended;
 * its result for a timeout is not negative either. */
int port_join_thread(int which, int ms)
{
    uint64_t t0 = svcGetSystemTick(), limit = (uint64_t)(ms < 0 ? 0 : ms) * (port_tick_hz / 1000);
    while (threads[which] && !(which == 1 && ALOAD(&link_dead))) {
        uint64_t gone = svcGetSystemTick() - t0;
        s64 slice = 50000000;
        if (ms >= 0) {
            int64_t left = gone < limit ? (int64_t)(limit - gone) * 1000 / (port_tick_hz / 1000000) : 0;
            if (left < slice) slice = left;
        }
        if (!threadJoin(threads[which], (u64)slice)) {
            threadFree(threads[which]);
            threads[which] = 0;
            break;
        }
        if (ms >= 0 && !slice) return 0;
    }
    return 1;
}

/* ---- crashes: the kernel starts on_exception on its own stack, in the thread that failed */

static uint8_t handler_stack[HANDLERS][HANDLER_STACK] __attribute__((aligned(8)));
static ERRF_ExceptionData handler_data[HANDLERS];
static __thread struct thread_slot *here;

static uint32_t copy_memory(void *dst, uint32_t from, uint32_t cap)
{
    MemInfo m;
    PageInfo p;
    if (R_FAILED(svcQueryMemory(&m, &p, from)) || !(m.perm & MEMPERM_READ) || from < m.base_addr) return 0;
    uint32_t left = m.size - (from - m.base_addr);
    if (left > cap) left = cap;
    memcpy(dst, (const void *)from, left);
    return left;
}

__attribute__((target("arm"), noreturn))
static void on_exception(ERRF_ExceptionInfo *e, CpuRegisters *r)
{
    while (!acas(&G.crash_claim, 0, 1)) {       /* a hang or another crash is being saved */
        if (own_thread == 1) {                  /* and saving it failed: keep what was collected */
            ASTORE(&G.on, 0);
            writer_emergency();
            ASTORE(&G.crash_state, 2);
            for (;;) svcSleepThread(1000000000LL);
        }
        svcSleepThread(10000000LL);
    }
    struct crash_info *c = &G.crash;
    memset(c, 0, offsetof(struct crash_info, stack));
    c->kind = 1;
    c->thread = here ? (uint32_t)(here - G.slot) : 252u + (uint32_t)own_thread;
    c->type = e->type;
    c->fsr = e->fsr;
    c->far = e->far;
    c->fpexc = e->fpexc;
    c->fpinst = e->fpinst;
    c->fpinst2 = e->fpinst2;
    c->frame = RLOAD(&G.frame);
    c->active = here ? RLOAD(&here->active) : 0;
    for (int i = 0; i < 13; i++) c->regs[i] = r->r[i];
    c->regs[13] = r->sp;
    c->regs[14] = r->lr;
    c->regs[15] = r->pc;
    c->regs[16] = r->cpsr;
    c->reg_count = 17;
    c->stack_addr = r->sp & ~3u;
    c->stack_len = copy_memory(c->stack, r->sp & ~3u, sizeof c->stack);
    if (own_thread) {       /* a fault in here must not take the game down */
        if (own_thread == 1) { ASTORE(&G.on, 0); writer_emergency(); }
        else {
            ASTORE(&link_dead, 1);
            ASTORE(&G.crash_state, 1);
            while (ALOAD(&G.crash_state) != 2) svcSleepThread(10000000LL);
            ASTORE(&G.crash_state, 0);
            ASTORE(&G.crash_claim, 0);
        }
        for (;;) svcSleepThread(1000000000LL);
    }
    ASTORE(&G.crash_state, 1);
    for (int i = 0; i < (ALOAD(&G.ready) ? 1000 : 3000) && ALOAD(&G.crash_state) != 2; i++) svcSleepThread(10000000LL);
    svcExitProcess();
    for (;;) svcSleepThread(1000000000LL);
}

void port_thread_enter(struct thread_slot *s)
{
    int i = s ? (int)(s - G.slot) : THREADS + (own_thread == 2);
    if (s) here = s;
    threadOnException(on_exception, handler_stack[i] + HANDLER_STACK, &handler_data[i]);
}

/* A hung thread's registers cannot be read, but its stack can: the calls it is in lie below the
 * position noted at the last diag_frame_begin. */
uint32_t port_copy_stack(struct thread_slot *s, void *dst, uint32_t cap, uint64_t *addr)
{
    uint32_t sp = (uint32_t)RLOAD(&s->stack_hint) & ~3u, from = sp - cap * 3 / 4;
    MemInfo m;
    PageInfo p;
    if (!sp || R_FAILED(svcQueryMemory(&m, &p, sp))) return 0;
    if (from < m.base_addr) from = m.base_addr;
    *addr = from;
    return copy_memory(dst, from, cap);
}

void port_copy_raw(void *dst, uintptr_t from, uint32_t len) { memcpy(dst, (const void *)from, len); }

/* ---- HOME and sleep: no frames are expected. The app logs the events. */

static aptHookCookie cookie;
static void on_apt(APT_HookType t, void *arg)
{
    (void)arg;
    int on = t == APTHOOK_ONSUSPEND || t == APTHOOK_ONSLEEP;
    if (t == APTHOOK_ONEXIT) return;
    set_paused(2, on);
}

static int have_battery;           /* 0 not tried, 1 yes, -1 no; writer thread */
int port_init(void)
{
    aptHook(&cookie, on_apt, 0);
    return 0;
}
void port_exit(void)
{
    aptUnhook(&cookie);
    if (have_battery > 0) ptmuExit();
    have_battery = 0;
}

/* ---- facts */

int port_random(void *dst, size_t len)
{
    Result r = -1;
    if (R_SUCCEEDED(psInit())) { r = PS_GenerateRandomBytes(dst, len); psExit(); }
    if (R_FAILED(r) && R_SUCCEEDED(sslcInit(0))) { r = sslcGenerateRandomData(dst, len); sslcExit(); }
    return R_FAILED(r) ? -1 : 0;
}

/* 66 cycles per round, by dependent additions; the best of a few tries was not interrupted. */
static uint32_t cpu_mhz(void)
{
    uint64_t best = ~0ull;
    for (int k = 0; k < 8; k++) {
        uint32_t n = 500, x = 0;
        uint64_t t = svcGetSystemTick();
        __asm__ volatile("1:\n.rept 64\nadd %1, %1, #1\n.endr\nsubs %0, %0, #1\nbne 1b" : "+r"(n), "+r"(x) : : "cc");
        t = svcGetSystemTick() - t;
        if (t && t < best) best = t;
    }
    return (uint32_t)(500ull * 66 * SYSCLOCK_ARM11 / best / 1000000);
}

void port_describe(char *out, size_t cap)
{
    static const char *const names[] = { "3DS", "3DS XL", "New 3DS", "2DS", "New 3DS XL", "New 2DS XL" };
    u8 model = 255;
    bool is_new = false;
    u32 fw = osGetFirmVersion();
    if (R_SUCCEEDED(cfguInit())) { CFGU_GetSystemModel(&model); cfguExit(); }
    APT_CheckNew3DS(&is_new);
    snprintf(out, cap, "console=%s\nnew3ds=%d\nfirm=%lu.%lu\ncpu_mhz=%lu\nis_3dsx=%d\n",
        model < 6 ? names[model] : "unknown console", is_new, GET_VERSION_MAJOR(fw), GET_VERSION_MINOR(fw),
        (unsigned long)cpu_mhz(), envIsHomebrew());
    s32 core = svcGetProcessorID();
    size_t n = strlen(out);
    if (core >= 0 && core < 4) snprintf(out + n, cap - n, "writer_core=%ld\n", (long)core);
}

void port_sample(int32_t *wifi, int32_t *battery, uint32_t *free_kb)
{
    u8 level;
    *wifi = osGetWifiStrength();
    if (!have_battery) have_battery = R_SUCCEEDED(ptmuInit()) ? 1 : -1;
    if (have_battery > 0 && R_SUCCEEDED(PTMU_GetBatteryLevel(&level))) *battery = level;
    *free_kb = (uint32_t)mallinfo().fordblks / 1024; /* linear memory comes from diag_free_memory */
}

int port_list(const char *dir, void (*fn)(void *, const char *, uint32_t), void *user)
{
    enum { AT_ONCE = 16 };
    static FS_DirectoryEntry found[2][AT_ONCE];     /* writer, link */
    FS_DirectoryEntry *e = found[own_thread == 2];
    FS_Archive sd;
    Handle h;
    const char *p = strchr(dir, ':');
    if (R_FAILED(FSUSER_OpenArchive(&sd, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) return -1;
    Result r = FSUSER_OpenDirectory(&h, sd, fsMakePath(PATH_ASCII, p ? p + 1 : dir));
    if (R_SUCCEEDED(r)) {
        u32 n = 0;
        while (R_SUCCEEDED(r = FSDIR_Read(h, &n, AT_ONCE, e)) && n)
            for (u32 i = 0; i < n; i++) {
                char name[48];
                u32 k = 0;
                if (e[i].attributes & FS_ATTRIBUTE_DIRECTORY) continue;
                while (k < sizeof name - 1 && e[i].name[k] && e[i].name[k] < 128) { name[k] = (char)e[i].name[k]; k++; }
                if (e[i].name[k]) continue;         /* too long or not ours */
                name[k] = 0;
                fn(user, name, (uint32_t)e[i].fileSize);
            }
        FSDIR_Close(h);
    }
    FSUSER_CloseArchive(sd);
    return R_FAILED(r) ? -1 : 0;
}

const char *port_default_dir(void) { return "sdmc:/3ds/katam/diag"; }

int port_free_bytes(uint64_t *bytes)
{
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetSdmcArchiveResource(&r)) || !r.clusterSize) return -1;
    *bytes = (uint64_t)r.freeClusters * r.clusterSize;
    return 0;
}

/* The framebuffers stand on their side: columns from the left, each from the bottom up. */
int port_default_screen(int which, uint16_t *dst)
{
    gfxScreen_t s = which ? GFX_BOTTOM : GFX_TOP;
    GSPGPU_FramebufferFormat f = gfxGetScreenFormat(s);
    int w = which ? 320 : 400;
    u32 bytes = (u32)gspGetBytesPerPixel(f);
    const u8 *fb = gfxGetFramebuffer(s, GFX_LEFT, 0, 0);
    if (!fb || bytes < 2 || bytes > 4) return 0;
    GSPGPU_FlushDataCache(fb, (u32)w * 240 * bytes);    /* cleans and drops lines, so nothing is lost */
    for (int x = 0; x < w; x++)
        for (int y = 0; y < 240; y++) {
            const u8 *p = fb + ((u32)x * 240 + (u32)(239 - y)) * bytes;
            uint32_t v;
            if (bytes == 2) {
                v = p[0] | (uint32_t)p[1] << 8;
                if (f == GSP_RGB5_A1_OES) v = (v >> 1 & 31) | (v >> 6 & 31) << 6 | (v >> 11 & 31) << 11;
                else if (f == GSP_RGBA4_OES) v = (v >> 4 & 15) << 1 | (v >> 8 & 15) << 7 | (v >> 12 & 15) << 12;
            } else {
                const u8 *c = p + (bytes == 4);         /* A B G R, or B G R */
                v = (uint32_t)(c[2] >> 3) << 11 | (uint32_t)(c[1] >> 2) << 5 | (uint32_t)(c[0] >> 3);
            }
            dst[y * w + x] = (uint16_t)v;
        }
    return 1;
}

/* ---- network: only an address in our own private subnet */

int port_places(struct port_place *out, int cap, uint16_t port)
{
    SOCU_IPInfo i;
    socklen_t n = sizeof i;
    if (cap < 2 || SOCU_GetNetworkOpt(SOL_CONFIG, NETOPT_IP_INFO, &i, &n)) return 0;
    uint32_t ip = ntohl(i.ip.s_addr), mask = ntohl(i.netmask.s_addr);
    if (!mask || !port_net_allowed(ip ^ 1)) return 0;
    out[0] = (struct port_place){ ip | ~mask, port };
    out[1] = (struct port_place){ 0xFFFFFFFFu, port };
    return 2;
}

int port_net_allowed(uint32_t ip)
{
    SOCU_IPInfo i;
    socklen_t n = sizeof i;
    int is_private = ip >> 24 == 10 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8 || ip >> 16 == 0xA9FE;
    if (!is_private || SOCU_GetNetworkOpt(SOL_CONFIG, NETOPT_IP_INFO, &i, &n)) return 0;
    uint32_t mask = ntohl(i.netmask.s_addr), own = ntohl(i.ip.s_addr);
    return own && mask && (ip & mask) == (own & mask) && ip != own;
}
#endif
