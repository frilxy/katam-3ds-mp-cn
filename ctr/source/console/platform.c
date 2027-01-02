#include "platform.h"
#include "romload.h"
#include "../files.h"
#include "../link_if.h"
#include "../nametag.h"
#include "../ui/ui_menu.h"
#include "../net_if.h"
#include "diag.h"
#include "input.h"
#include "sound.h"
#include "uds_link.h"
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

bool platform_is_new3ds(void) {
    static bool known, is_new; // first asked by main(), before there are other threads
    if (!known) known = true, is_new = R_SUCCEEDED(APT_CheckNew3DS(&is_new)) && is_new;
    return is_new;
}

u64 platform_ms(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000); }

// --- HOME and sleep ---------------------------------------------------------

static aptHookCookie cookie;
static bool resumed, cut_off;

static void on_apt(APT_HookType type, void *arg) { // called inside aptMainLoop(), on the main thread
    (void)arg;
    switch (type) {
    case APTHOOK_ONSUSPEND: diag_event(DIAG_E_HOME, 1, 0, "suspended"); break;
    case APTHOOK_ONRESTORE: diag_event(DIAG_E_HOME, 0, 0, "resumed"); break;
    case APTHOOK_ONSLEEP: diag_event(DIAG_E_SLEEP, 1, 0, "sleep"); break;
    case APTHOOK_ONWAKEUP: diag_event(DIAG_E_SLEEP, 0, 0, "wake"); break;
    default: diag_event(DIAG_E_HOME, 2, 0, "closing"); break;
    }
    if (type == APTHOOK_ONRESTORE || type == APTHOOK_ONWAKEUP) {
        resumed = true;
        romload_pause(false);
        sound_hush(false);
        return;
    }
    romload_pause(true);
    sound_hush(true);
    if (nif_state() != NIF_OFF) {
        cut_off = nif_state() != NIF_ERROR;
        nif_leave();
    }
    nif_leave(); // the network still works at this point: wait until the goodbye is out
    link_stop_within(100); // run() does the rest after waking up
    uds_link_cut(type == APTHOOK_ONEXIT); // nothing if local wireless is off
}

#ifdef AUTOTEST
void platform_test_event(APT_HookType type) { on_apt(type, NULL); }
#endif

void platform_hooks_init(void) { aptHook(&cookie, on_apt, NULL); }
void platform_hooks_exit(void) { aptUnhook(&cookie); }

void platform_set_online(bool session) {
    aptSetSleepAllowed(!session);
    aptSetHomeAllowed(!session);
}

static bool take(bool *flag) {
    bool v = *flag;
    *flag = false;
    return v;
}

bool platform_resumed(void) { return take(&resumed); }
bool platform_cut_off(void) { return take(&cut_off); }

// --- Network ----------------------------------------------------------------

#define SOC_MEM 0x100000
static u32 *soc_mem;
static unsigned users;
static bool ndm_on;

const char *network_up(unsigned user) {
    if (!users) {
        u32 wifi = 0;
        if (R_SUCCEEDED(acInit())) {
            ACU_GetWifiStatus(&wifi);
            acExit();
        }
        if (!wifi) return "No internet.";
        if (!soc_mem) soc_mem = memalign(0x1000, SOC_MEM);
        if (!soc_mem) return "Not enough memory. Restart the console.";
        if (R_FAILED(socInit(soc_mem, SOC_MEM))) return "Can't use the Wi-Fi. Restart the console.";
        // Keep StreetPass and SpotPass off the radio meanwhile. Only a help, so
        // failure does not matter.
        if (R_SUCCEEDED(ndmuInit())) {
            ndm_on = R_SUCCEEDED(NDMU_EnterExclusiveState(NDM_EXCLUSIVE_STATE_INFRASTRUCTURE));
            if (!ndm_on) ndmuExit();
        }
    }
    users |= user;
    return NULL;
}

bool network_used(unsigned user) { return users & user; }

void network_down(unsigned user) {
    if (!users) return;
    users &= ~user;
    if (users) return;
    if (ndm_on) {
        NDMU_LeaveExclusiveState();
        ndmuExit();
        ndm_on = false;
    }
    socExit();
}

// --- Keyboard ---------------------------------------------------------------

static SwkbdCallbackResult check_tag(void *user, const char **message, const char *typed, size_t len) {
    (void)user, (void)len;
    if (nametag_valid(typed, message)) return SWKBD_CALLBACK_OK;
    *message = ui_status_text(*message);
    return SWKBD_CALLBACK_CONTINUE;
}

static bool ask(SwkbdState *kb, char *out, size_t size, const char *current, const char *hint) {
    swkbdSetInitialText(kb, current);
    swkbdSetHintText(kb, hint);
#ifdef AUTOTEST
    on_apt(APTHOOK_ONRESTORE, NULL); // the keyboard is a program of its own, so this happens each time
    return autotest_typed(out, size);
#endif
    return swkbdInputText(kb, out, size) == SWKBD_BUTTON_CONFIRM;
}

bool ask_server(char *out, size_t size, const char *current) {
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_NUMPAD, 2, (int)size - 1);
    swkbdSetNumpadKeys(&kb, '.', ':');
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    return ask(&kb, out, size, current, "服务器地址，如 203.0.113.5");
}

static SwkbdCallbackResult check_save_name(void *user, const char **message, const char *typed, size_t len) {
    (void)user, (void)len;
    return savelist_name_ok(typed, message) ? SWKBD_CALLBACK_OK : SWKBD_CALLBACK_CONTINUE;
}

bool ask_save_name(char *out, size_t size, const char *current) {
    SwkbdState kb;
    swkbdInit(&kb, SWKBD_TYPE_WESTERN, 2, SAVE_NAME_MAX);
    swkbdSetFeatures(&kb, SWKBD_DEFAULT_QWERTY);
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, SWKBD_FILTER_CALLBACK, 0);
    swkbdSetFilterCallback(&kb, check_save_name, NULL);
    return ask(&kb, out, size, current, "Save name");
}

bool ask_nametag(char *out, size_t size, const char *current) {
    SwkbdState kb;
    // NORMAL rather than WESTERN: replacement keyboards (for example the
    // multilingual pinyin keyboard) force English in WESTERN mode.
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, NAMETAG_MAX);
    swkbdSetFeatures(&kb, SWKBD_DEFAULT_QWERTY | SWKBD_PREDICTIVE_INPUT);
    swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, SWKBD_FILTER_CALLBACK, 0);
    swkbdSetFilterCallback(&kb, check_tag, NULL);
    return ask(&kb, out, size, current, "昵称（最多 4 个汉字或 12 个英文字符）");
}

// --- SD writes --------------------------------------------------------------

static Thread thread;
static LightEvent wake;
static bool busy, quit; // atomic
static const char *job_path, *failed; // failed: atomic
static void *job_data;
static size_t job_len, job_cap;
static SaveEntry job_save; // id 0: an ordinary file. Else job_path is the folder of the saves
static void (*job_work)(void *); // NULL: a file to write
static void *job_arg;

static bool write_job(void) {
    return job_save.id ? savelist_write(job_path, &job_save, job_data) : file_save(job_path, job_data, job_len);
}

static void writer(void *arg) {
    (void)arg;
    for (;;) {
        LightEvent_Wait(&wake);
#ifdef AUTOTEST
        if (__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) svcSleepThread((s64)autotest_card_slow * 1000000);
#endif
        if (__atomic_load_n(&busy, __ATOMIC_ACQUIRE) && job_work) {
            job_work(job_arg);
            __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
        } else if (__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) {
            u64 start = platform_ms();
#ifdef AUTOTEST
            bool ok = !autotest_card_full && write_job();
#else
            bool ok = write_job();
#endif
            diag_event(DIAG_E_SAVE, ok ? (s32)job_len : -1, (s32)(platform_ms() - start), ok ? "written, bytes, ms" : "write failed");
            if (!ok) __atomic_store_n(&failed, job_path, __ATOMIC_RELEASE);
            __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
        }
        if (__atomic_load_n(&quit, __ATOMIC_ACQUIRE)) break;
    }
    diag_thread_done();
}

bool writer_init(void) {
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    LightEvent_Init(&wake, RESET_ONESHOT);
    if (platform_is_new3ds()) thread = threadCreate(writer, NULL, 0x4000, prio, 2, false); // New 3DS extra core, if allowed
    // Else on the game's core. On an Old 3DS before the game: there a picture may take longer than a refresh, and then the
    // game never sleeps. The writer itself mostly waits for the card.
    if (!thread) thread = threadCreate(writer, NULL, 0x4000, platform_is_new3ds() ? prio + 1 : prio - 1, -2, false);
    return thread != NULL;
}

static bool submit(const char *path, const void *data, size_t len, const SaveEntry *e) {
    if (!thread || __atomic_load_n(&busy, __ATOMIC_ACQUIRE) || __atomic_load_n(&failed, __ATOMIC_ACQUIRE)) return false;
    if (len > job_cap) {
        void *p = realloc(job_data, len);
        if (!p) return false;
        job_data = p;
        job_cap = len;
    }
    memcpy(job_data, data, len);
    job_path = path;
    job_save = e ? *e : (SaveEntry){0};
    job_len = len;
    job_work = NULL;
    __atomic_store_n(&busy, true, __ATOMIC_RELEASE);
    LightEvent_Signal(&wake);
    return true;
}

bool writer_submit(const char *path, const void *data, size_t len) { return submit(path, data, len, NULL); }

bool writer_submit_save(const char *dir, const SaveEntry *e, const void *data) { return submit(dir, data, KATAM_SAVE_SIZE, e); }

bool writer_run(void (*work)(void *), void *arg) {
    if (!thread) { // no memory for it at the start
        work(arg);
        return true;
    }
    if (__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) return false;
    job_work = work;
    job_arg = arg;
    __atomic_store_n(&busy, true, __ATOMIC_RELEASE);
    LightEvent_Signal(&wake);
    return true;
}

bool writer_idle(void) { return !__atomic_load_n(&busy, __ATOMIC_ACQUIRE); }

void writer_flush(void) {
    while (__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) svcSleepThread(1000000);
}

const char *writer_failed(void) { return __atomic_exchange_n(&failed, NULL, __ATOMIC_ACQ_REL); }

void writer_exit(void) {
    if (!thread) return;
    writer_flush();
    __atomic_store_n(&quit, true, __ATOMIC_RELEASE);
    LightEvent_Signal(&wake);
    threadJoin(thread, U64_MAX);
    threadFree(thread);
    thread = NULL;
    free(job_data);
    job_data = NULL;
    job_cap = 0;
}

float platform_l2_test(void) {
    enum { SIZE = 256 * 1024, LINE = 32 };
    volatile uint8_t *block = malloc(SIZE);
    u64 best = ~0ull;
    if (!block) return 0;
    for (int pass = 0; pass < 5; pass++) { // the first one fills the cache
        u64 t = svcGetSystemTick();
        for (int i = 0; i < SIZE; i += LINE) (void)block[i];
        t = svcGetSystemTick() - t;
        if (pass && t < best) best = t;
    }
    free((void *)block);
    return (float)best * 1e9f / (float)SYSCLOCK_ARM11 / (SIZE / LINE);
}
