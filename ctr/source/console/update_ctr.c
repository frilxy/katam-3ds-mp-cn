// The way Universal-Updater asks, which is known to work on consoles: libcurl with mbedTLS over the sockets of the
// system. The system's own HTTPS is not used: it is not known to speak the TLS 1.2 that GitHub wants.
#include "update_ctr.h"
#include "../update.h"
#include "diag.h"
#include "platform.h"
#include <3ds.h>
#include <curl/curl.h>
#include <stdatomic.h>
#include <string.h>

enum { STACK = 0x10000, CONNECT_S = 10, WHOLE_S = 20, WAIT_MS = 1000 }; // WAIT_MS: the main menu stands still first

static Thread thread;
static atomic_bool stop, over;
static char own_version[16], answer[UPDATE_ANSWER_MAX], found[40], notice[40];
static size_t got;
static int result, status; // of curl, of GitHub
static bool answered;      // no second try
static bool tried;         // not again before the main menu was left
static u64 wanted_since, began;

static size_t take(char *data, size_t size, size_t n, void *user) {
    (void)user;
    size_t len = size * n;
    const size_t room = sizeof answer - 1 - got;
    if (len > room) len = room;
    memcpy(answer + got, data, len), got += len;
    return got < sizeof answer - 1 ? size * n : 0; // 0 ends it: the version stands at the beginning
}

static int go_on(void *user, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)user, (void)a, (void)b, (void)c, (void)d;
    return atomic_load(&stop);
}

static void run(void *arg) {
    (void)arg;
    if (R_SUCCEEDED(sslcInit(0))) { // mbedTLS takes its random numbers from the system
        if (!curl_global_init(CURL_GLOBAL_DEFAULT)) {
            CURL *c = curl_easy_init();
            if (c) {
                long code = 0;
                curl_easy_setopt(c, CURLOPT_URL, UPDATE_URL);
                curl_easy_setopt(c, CURLOPT_USERAGENT, "Amazing-Mirror-3DS"); // GitHub refuses a request without one
                curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L); // after a rename of the repository
                curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
                curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, (long)CONNECT_S);
                curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)WHOLE_S);
                curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
                // Not checked, as in FBI and Anemone3DS: the clock of many consoles is wrong, which fails every
                // certificate. All that is taken from the answer is a version number to show; nothing is downloaded.
                curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
                curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
                curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, take);
                curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
                curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, go_on);
                result = curl_easy_perform(c);
                curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
                status = (int)code;
                curl_easy_cleanup(c);
            }
            curl_global_cleanup();
        }
        sslcExit();
    }
    answer[got] = 0;
    if (status == 200) update_text(own_version, answer, found, sizeof found);
    atomic_store(&over, true);
}

static bool reap(u64 ns) { // true: no thread any more
    if (!thread) return true;
    if (!atomic_load(&over) && (!ns || R_FAILED(threadJoin(thread, ns)) || !atomic_load(&over))) return false;
    threadJoin(thread, U64_MAX);
    threadFree(thread);
    thread = NULL;
    network_down(NET_FOR_UPDATE);
    answered = status == 200 && !atomic_load(&stop);
    if (answered) memcpy(notice, found, sizeof notice);
    diag_event(DIAG_E_NOTE, result, status, "update check: result of curl (23 = enough read), answer of GitHub");
    diag_event(DIAG_E_NOTE, (s32)(platform_ms() - began), notice[0] != 0, "update check: ms, a newer version is out");
    return true;
}

void update_step(bool wanted, const char *own) {
    const u64 now = platform_ms();
    if (!reap(0)) {
        if (!wanted) atomic_store(&stop, true), tried = false;
        return;
    }
    if (!wanted) tried = false;
    if (!wanted || answered || tried) wanted_since = 0;
    else if (!wanted_since) wanted_since = now;
    if (!wanted_since || now - wanted_since < WAIT_MS || !osGetWifiStrength()) return;
    if (network_up(NET_FOR_UPDATE)) { // no internet yet: ask again after WAIT_MS, not in every picture
        wanted_since = now;
        return;
    }
    tried = true;
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    strncpy(own_version, own, sizeof own_version - 1);
    got = 0, result = -1, status = 0, found[0] = 0, began = now, wanted_since = 0;
    atomic_store(&stop, false), atomic_store(&over, false);
    thread = threadCreate(run, NULL, STACK, prio + 2, -2, false); // below the music and the SD card
    if (!thread) network_down(NET_FOR_UPDATE), answered = true;
}

bool update_out_of_the_way(uint32_t ms) {
    atomic_store(&stop, true);
    wanted_since = 0;
    return reap(ms * 1000000ull);
}

const char *update_notice(void) { return notice; }
