/* Wireless link, console side. Wire format: LINK.md. The console never listens for connections: it asks
 * its own network where the computer is, connects to it, and both ends prove that they know the key made
 * at pairing before anything else is said. The computer can only choose which part of a reported file it
 * wants. Sockets never block: on the 3DS a blocked call would hold up the game's own network. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "diag_int.h"

enum { PORT = 27886, MAX_BODY = 32768 + 64, HEAD = 8, MAC = 16, PIECE = 16384, LIVE_RING = 65536, MAX_TEXT = 32768 };
enum { M_INFO = 1, M_LIVE, M_OFFER, M_DATA, M_DONE, M_TEXT, M_PING, M_WELCOME = 16, M_WANT, M_RESULT, M_PONG };
enum { TO_PAIR = 1, TO_CONNECT };                               /* what a hello or a search is for */
enum { HELLO_LEN = 56, CHALLENGE_LEN = 72, REVEAL_LEN = 64, FIND_LEN = 40, MAX_FOUND = 4 };
enum { S_OK, S_UNKNOWN, S_NO_PAIRING, S_BUSY };                 /* status of a challenge */
enum { FIND_MS = 1000, FIND_EVERY_MS = 300, CONFIRM_MS = 60000, DECLINED_MS = 30000 };

uint32_t link_sending, link_status;

/* ---- from other threads */

enum { NO_NUMBER = 1000000 };                                   /* numbers have six digits */
static uint32_t number = NO_NUMBER, answer = NO_NUMBER;         /* answer: number, | 1 << 31 if they are the same */
static uint32_t forget, online_too, running, note;
enum { N_NONE, N_DECLINED, N_FAILED, N_NO_RANDOM };
static struct { uint32_t head, tail, dropped; uint8_t buf[LIVE_RING]; } live;

void link_live(const uint8_t *p, uint32_t len)
{
    if (RLOAD(&link_status) != DIAG_LINK_CONNECTED) return;
    uint32_t h = live.head, n = len + 4;
    if (LIVE_RING - (h - ALOAD(&live.tail)) < n) { AADD(&live.dropped, 1); return; }
    for (uint32_t i = 0; i < n; i++)
        live.buf[(h + i) % LIVE_RING] = i < 4 ? (uint8_t)(len >> (8 * i)) : p[i - 4];
    ASTORE(&live.head, h + n);
}

int diag_link_status(void) { return (int)RLOAD(&link_status); }

const char *diag_link_text(void)
{
    switch (RLOAD(&link_status)) {
    case DIAG_LINK_UNPAIRED:
        switch (RLOAD(&note)) {
        case N_DECLINED: return "Not paired. Looking again...";
        case N_FAILED: return "Pairing failed. Trying again...";
        case N_NO_RANDOM: return "Can't pair: no secure random numbers.";
        default: return "Looking for a computer...";
        }
    case DIAG_LINK_PAIRING: return "Computer found. Pairing...";
    case DIAG_LINK_CONFIRM: return "Does the computer show the same number?";
    case DIAG_LINK_SEARCHING: return "Looking for your computer...";
    case DIAG_LINK_CONNECTED: return "Connected to your computer.";
    case DIAG_LINK_REFUSED: return "The computer doesn't know this console. Forget it here and pair again.";
    case DIAG_LINK_PAUSED: return "Paused while you play online.";
    default: return "Off";
    }
}

int32_t diag_link_number(void)
{
    uint32_t n = ALOAD(&number);
    return n < NO_NUMBER ? (int32_t)n : -1;
}

void diag_link_answer(int32_t shown, int same)
{
    if (shown >= 0 && shown < NO_NUMBER) ASTORE(&answer, (uint32_t)shown | (same ? 1u << 31 : 0));
}

void diag_link_forget(void) { if (RLOAD(&running)) ASTORE(&forget, 1); }
void diag_link_online(int allowed) { ASTORE(&online_too, allowed != 0); }

void diag_link_start(void)
{
    if (!RLOAD(&G.on) || !G.dev_link || RLOAD(&running)) return;
    ASTORE(&G.stop_link, 0);
    ASTORE(&forget, 0);
    ASTORE(&running, 1);
    RSTORE(&note, N_NONE);
    RSTORE(&link_status, DIAG_LINK_UNPAIRED);
    if (port_start_thread(1, link_main, G.core)) { ASTORE(&running, 0); RSTORE(&link_status, DIAG_LINK_OFF); }
}

static int stop_within(int ms)
{
    if (!RLOAD(&running)) return 1;
    ASTORE(&G.stop_link, 1);
    if (!port_join_thread(1, ms)) return 0;
    ASTORE(&running, 0);
    RSTORE(&link_status, DIAG_LINK_OFF);
    return 1;
}

void diag_link_stop(void) { stop_within(FOREVER); }
int diag_link_stop_within(uint32_t ms) { return stop_within(ms > 60000 ? 60000 : (int)ms); }

/* ---- everything below runs on the link thread */

struct place { uint32_t ip; uint16_t port; };
static struct { struct place last; uint8_t key[32]; int paired; } peer;
static struct {
    int fd;
    struct hmac tx_key, rx_key;
    uint64_t tx_seq, rx_seq;
    uint8_t rx[HEAD + MAX_BODY + MAC], tx[HEAD + MAX_BODY + MAC];
    uint32_t rx_len, tx_len, tx_at, last_rx, last_ping;
} con;
static struct { int fd; uint32_t number, size, at, want_from, offered, is_current, active; char leaf[40]; struct sha256 sha; } out;
static uint32_t held_number;    /* the open file: the computer has the report in it */
static struct { struct place at; uint32_t when; } declined[MAX_FOUND];
static uint32_t declines;

static uint32_t now_ms(void) { return (uint32_t)(port_time() / (port_tick_hz / 1000)); }
static void put32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p)
{ return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static int in_the_way(void) { return RLOAD(&writer_online) && !ALOAD(&online_too); }
static int stopping(void) { return ALOAD(&G.stop_link) || ALOAD(&forget) || in_the_way(); }
static int would_block(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR; }

/* ---- the key file */

static int unhex(uint8_t *o, const char *s, int n)
{
    for (int i = 0; i < 2 * n; i++) {
        int c = s[i], v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return -1;
        o[i / 2] = (uint8_t)(i & 1 ? o[i / 2] | v : v << 4);
    }
    return 0;
}

static int read_key(const char *leaf)
{
    char path[192], t[256] = "", *p;
    unsigned a, b, c, d, port;
    writer_make_name(path, sizeof path, leaf);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = (int)read(fd, t, sizeof t - 1);
    close(fd);
    memset(&peer, 0, sizeof peer);
    if (n <= 0 || strncmp(t, "link=2\n", 7) || !(p = strstr(t, "\nkey=")) || strlen(p) < 70 || p[69] != '\n'
        || unhex(peer.key, p + 5, 32)) return 0;
    if ((p = strstr(t, "\nlast=")) && sscanf(p + 6, "%3u.%3u.%3u.%3u:%5u", &a, &b, &c, &d, &port) == 5
        && (a | b | c | d) < 256 && port < 65536) {
        peer.last.ip = a << 24 | b << 16 | c << 8 | d;
        peer.last.port = (uint16_t)port;
    }
    peer.paired = 1;
    return 1;
}

/* A new file is complete before the old one goes. */
static void save_key(void)
{
    char path[192], fresh[192], t[256];
    uint32_t ip = peer.last.ip;
    int n = snprintf(t, sizeof t, "link=2\nlast=%u.%u.%u.%u:%u\nkey=", (unsigned)(ip >> 24), (unsigned)(ip >> 16 & 255),
        (unsigned)(ip >> 8 & 255), (unsigned)(ip & 255), (unsigned)peer.last.port);
    for (int i = 0; i < 32; i++) n += snprintf(t + n, sizeof t - (size_t)n, "%02x", peer.key[i]);
    t[n++] = '\n';
    writer_make_name(path, sizeof path, "link.key");
    writer_make_name(fresh, sizeof fresh, "link.new");
    int fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    int ok = write(fd, t, (size_t)n) == n && !fsync(fd);
    close(fd);
    memset(t, 0, sizeof t);
    if (!ok) { unlink(fresh); return; }
    unlink(path);                       /* rename does not replace on the 3DS */
    rename(fresh, path);
}

static void delete_key(void)
{
    char path[192];
    writer_make_name(path, sizeof path, "link.key");
    unlink(path);
    writer_make_name(path, sizeof path, "link.new");
    unlink(path);
    memset(&peer, 0, sizeof peer);
}

/* ---- one connection: opening and closing */

static void end_out(void)
{
    if (out.fd >= 0) close(out.fd);
    memset(&out, 0, sizeof out);
    out.fd = -1;
    RSTORE(&link_sending, 0);
}

static void drop_connection(void)
{
    if (con.fd >= 0) close(con.fd);
    con.fd = -1;
    con.rx_len = con.tx_len = con.tx_at = 0;
    end_out();
}

/* 1 when complete, 0 on failure, timeout or a request to stop. */
static int transfer(uint8_t *p, uint32_t len, int sending)
{
    uint32_t t0 = now_ms();
    while (len) {
        int n = (int)(sending ? send(con.fd, p, len, 0) : recv(con.fd, p, len, 0));
        if (n > 0) { p += n; len -= (uint32_t)n; continue; }
        if (n == 0 || !would_block() || stopping() || now_ms() - t0 > 5000) return 0;
        port_sleep_ms(10);
    }
    return 1;
}

static int set_nonblocking(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    return fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0 ? -1 : 0;
}

static struct sockaddr_in to_sockaddr(struct place p)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(p.port);
    a.sin_addr.s_addr = htonl(p.ip);
    return a;
}

static int open_socket(struct place p)
{
    struct sockaddr_in a = to_sockaddr(p);
    uint32_t t0 = now_ms();
    if (!port_net_allowed(p.ip) || !p.port) return -1;
    con.fd = socket(AF_INET, SOCK_STREAM, 0);
    if (con.fd < 0) return -1;
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(con.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    if (set_nonblocking(con.fd)) { drop_connection(); return -1; }
    /* Calling connect() again tells the outcome on every system; poll() on the 3DS is known to report
     * errors late. */
    while (connect(con.fd, (struct sockaddr *)&a, sizeof a) < 0) {
        if (errno == EISCONN) break;
        if (!(would_block() || errno == EALREADY) || stopping() || now_ms() - t0 > 4000) { drop_connection(); return -1; }
        port_sleep_ms(50);
    }
    return 0;
}

/* ---- finding the computer. A search and its answer are 40 bytes: magic, kind, 0, u16 port, nonce[16], tag[16].
 * The tag lets only the paired computer recognise its console, and the console its computer. Without a pairing
 * an answer proves nothing; the connection does that. */

static void find_tag(uint8_t o[32], const char *label, const uint8_t *p)
{
    struct hmac h;
    hmac_init(&h, peer.key, 32);
    hmac_add(&h, label, strlen(label));
    hmac_add(&h, p, 24);
    hmac_end(&h, o);
}

static int was_declined(struct place p)
{
    for (int i = 0; i < MAX_FOUND; i++)
        if (declined[i].at.ip == p.ip && declined[i].at.port == p.port && now_ms() - declined[i].when < DECLINED_MS) return 1;
    return 0;
}

/* Returns how many were found; *unknown = a computer answered that does not know our key. */
static int find(int kind, struct place found[MAX_FOUND], int *unknown)
{
    uint8_t ask[FIND_LEN] = "KDF2", p[FIND_LEN + 8], t[32];
    struct port_place to[MAX_FOUND + 1];
    uint32_t t0 = now_ms(), sent = 0;
    int n = 0, one = 1, places = port_places(to, MAX_FOUND, PORT), fd;
    *unknown = 0;
    if (kind == TO_CONNECT && port_net_allowed(peer.last.ip)) to[places++] = (struct port_place){ peer.last.ip, peer.last.port };
    if (!places) return 0;
    ask[4] = (uint8_t)kind;
    if (port_random(ask + 8, 16)) return 0;
    if (kind == TO_CONNECT) { find_tag(t, "find", ask); memcpy(ask + 24, t, 16); }
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    if (set_nonblocking(fd)) { close(fd); return 0; }
    if (SO_BROADCAST) setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);      /* 0: not needed on the 3DS */
    while (!stopping() && now_ms() - t0 < FIND_MS) {
        if (now_ms() - t0 >= sent * FIND_EVERY_MS) {
            for (int i = 0; i < places; i++) {
                struct sockaddr_in a = to_sockaddr((struct place){ to[i].ip, to[i].port });
                sendto(fd, ask, FIND_LEN, 0, (struct sockaddr *)&a, sizeof a);
            }
            sent++;
        }
        for (int k = 0; k < 16; k++) {
            struct sockaddr_in a;
            socklen_t alen = sizeof a;
            int len = (int)recvfrom(fd, p, sizeof p, 0, (struct sockaddr *)&a, &alen), known = 0;
            if (len < 0) break;
            struct place at = { ntohl(a.sin_addr.s_addr), (uint16_t)(p[6] | p[7] << 8) };
            if (len != FIND_LEN || memcmp(p, "KDA2", 4) || memcmp(p + 8, ask + 8, 16) || !port_net_allowed(at.ip) || !at.port) continue;
            if (kind == TO_CONNECT) {
                if (p[4] == TO_CONNECT) find_tag(t, "here", p);
                if (p[4] != TO_CONNECT || !same_bytes(t, p + 24, 16)) { *unknown = 1; continue; }
                found[0] = at;
                close(fd);
                return 1;
            }
            if (p[4] != TO_PAIR || was_declined(at)) continue;
            for (int i = 0; i < n; i++) known |= found[i].ip == at.ip && found[i].port == at.port;
            if (!known && n < MAX_FOUND) found[n++] = at;
        }
        port_sleep_ms(10);
    }
    close(fd);
    return n;
}

/* ---- proving the key */

static void derive(uint8_t o[32], const uint8_t key[32], const char *label, const uint8_t *hello, const uint8_t *challenge)
{
    struct hmac h;
    hmac_init(&h, key, 32);
    hmac_add(&h, label, strlen(label));
    if (hello) { hmac_add(&h, hello, HELLO_LEN); hmac_add(&h, challenge, 40); }
    hmac_end(&h, o);
}

static void open_channel(const uint8_t to_computer[32], const uint8_t to_console[32])
{
    hmac_init(&con.tx_key, to_computer, 32);
    hmac_init(&con.rx_key, to_console, 32);
    con.tx_seq = con.rx_seq = 0;
}

/* S_OK and the whole challenge, another status, or -1 */
static int say_hello(uint8_t *hello, uint8_t *ch)
{
    if (!transfer(hello, HELLO_LEN, 1) || !transfer(ch, 8, 0) || memcmp(ch, "KDL2", 4)) return -1;
    if (ch[4] == S_OK && !transfer(ch + 8, CHALLENGE_LEN - 8, 0)) return -1;
    return ch[4];
}

/* 1 connected, 0 try later, -1 refused */
static int handshake(void)
{
    uint8_t hello[HELLO_LEN] = "KDL2", ch[CHALLENGE_LEN], m[32], n[32];
    struct hmac h;
    hello[4] = TO_CONNECT;
    if (port_random(hello + 24, 32)) return 0;
    hmac_init(&h, peer.key, 32);
    hmac_add(&h, "who", 3);
    hmac_add(&h, hello + 24, 32);
    hmac_end(&h, m);
    memcpy(hello + 8, m, 16);
    int s = say_hello(hello, ch);
    if (s) return s == S_UNKNOWN ? -1 : 0;
    derive(m, peer.key, "computer", hello, ch);
    if (!same_bytes(m, ch + 40, 32)) return -1;         /* not the paired computer: tell it nothing */
    derive(m, peer.key, "console", hello, ch);
    if (!transfer(m, 32, 1)) return 0;
    derive(m, peer.key, "to computer", hello, ch);
    derive(n, peer.key, "to console", hello, ch);
    open_channel(m, n);
    return 1;
}

/* ---- pairing */

/* Shows the number until the player answers: 1 the same, -1 not, 0 no answer or the computer left. */
static int ask_owner(uint32_t shown)
{
    uint32_t t0 = now_ms(), a;
    uint8_t b;
    int r = 0;
    ASTORE(&answer, NO_NUMBER);
    ASTORE(&number, shown);
    ASTORE(&link_status, DIAG_LINK_CONFIRM);
    while (!stopping() && now_ms() - t0 < CONFIRM_MS) {
        a = ALOAD(&answer);
        if ((a & 0x7FFFFFFF) == shown) { r = a >> 31 ? 1 : -1; break; }
        if (recv(con.fd, &b, 1, 0) >= 0 || !would_block()) break;       /* nothing may come before the answer */
        port_sleep_ms(20);
    }
    ASTORE(&link_status, DIAG_LINK_PAIRING);
    ASTORE(&number, NO_NUMBER);
    return r;
}

/* The console is bound to its key and nonce by a hash before the computer sends its own, and the computer sends
 * its own before it sees them. So nobody in between can try keys until both numbers are the same.
 * 1 paired and connected, 0 failed, -1 declined */
static int pair(struct place at)
{
    static const uint8_t base[32] = { 9 };
    uint8_t t[HELLO_LEN + CHALLENGE_LEN + REVEAL_LEN] = "KDL2", secret[32], shared[32], key[32], m[32], n[32], got[32];
    uint8_t *ch = t + HELLO_LEN, *mine = ch + CHALLENGE_LEN;
    struct sha256 s;
    struct hmac h;
    int r = 0;
    RSTORE(&link_status, DIAG_LINK_PAIRING);
    if (port_random(secret, 32) || port_random(mine + 32, 32)) { RSTORE(&note, N_NO_RANDOM); return 0; }
    x25519(mine, secret, base);
    t[4] = TO_PAIR;
    sha256_init(&s);
    sha256_add(&s, "KDL2 commit", 11);
    sha256_add(&s, mine, REVEAL_LEN);
    sha256_end(&s, t + 24);
    if (open_socket(at)) return 0;
    if (say_hello(t, ch) || x25519(shared, secret, ch + 40) || !transfer(mine, REVEAL_LEN, 1)) goto end;
    hmac_init(&h, shared, 32);
    hmac_add(&h, "pair", 4);
    hmac_add(&h, t, sizeof t);
    hmac_end(&h, key);
    derive(m, key, "number", 0, 0);
    r = ask_owner((uint32_t)((get32(m) | (uint64_t)get32(m + 4) << 32) % NO_NUMBER));
    if (r <= 0) goto end;
    derive(m, key, "same", 0, 0);
    derive(n, key, "stored", 0, 0);
    r = transfer(m, 32, 1) && transfer(got, 32, 0) && same_bytes(n, got, 32);
    if (!r) goto end;
    derive(peer.key, key, "long term", 0, 0);
    peer.last = at;
    peer.paired = 1;
    save_key();
    derive(m, key, "to computer", 0, 0);
    derive(n, key, "to console", 0, 0);
    open_channel(m, n);
end:
    memset(secret, 0, sizeof secret);
    memset(shared, 0, sizeof shared);
    memset(key, 0, sizeof key);
    if (r < 0) { declined[declines % MAX_FOUND].at = at; declined[declines++ % MAX_FOUND].when = now_ms(); }
    return r;
}

/* ---- messages */

static void tag_of(uint8_t o[32], const struct hmac *base, uint64_t seq, const uint8_t *msg, uint32_t len)
{
    struct hmac h = *base;
    uint8_t s[8];
    put32(s, (uint32_t)seq);
    put32(s + 4, (uint32_t)(seq >> 32));
    hmac_add(&h, s, 8);
    hmac_add(&h, msg, len);
    hmac_end(&h, o);
}

/* The body is already at con.tx + HEAD. Only called when nothing is waiting to be sent. */
static void queue(int type, uint32_t len)
{
    uint8_t t[32];
    put32(con.tx, len);
    put32(con.tx + 4, (uint32_t)type);
    tag_of(t, &con.tx_key, con.tx_seq++, con.tx, HEAD + len);
    memcpy(con.tx + HEAD + len, t, MAC);
    con.tx_len = HEAD + len + MAC;
    con.tx_at = 0;
}

/* Type of one complete, authentic message with its body at con.rx + HEAD; 0 nothing yet, -1 broken. */
static int next_message(uint32_t *len)
{
    for (;;) {
        uint32_t want = HEAD;
        if (con.rx_len >= HEAD) {
            uint32_t n = get32(con.rx);
            if (n > MAX_BODY) return -1;
            want = HEAD + n + MAC;
            if (con.rx_len == want) {
                uint8_t t[32];
                tag_of(t, &con.rx_key, con.rx_seq++, con.rx, HEAD + n);
                con.rx_len = 0;
                if (!same_bytes(t, con.rx + HEAD + n, MAC) || get32(con.rx + 4) - 1 > 254) return -1;
                *len = n;
                con.last_rx = now_ms();
                return (int)get32(con.rx + 4);
            }
        }
        int n = (int)recv(con.fd, con.rx + con.rx_len, want - con.rx_len, 0);
        if (n == 0) return -1;
        if (n < 0) return would_block() ? 0 : -1;
        con.rx_len += (uint32_t)n;
    }
}

/* ---- sending bundles */

static int side_file(char *path, size_t cap, const char *leaf, const char *ext)
{
    struct stat st;
    snprintf(path, cap, "%s/%.*s%s", G.dir, (int)strlen(leaf) - 4, leaf, ext);
    return stat(path, &st) == 0;
}

struct search { char stem[40]; uint32_t number, current, skipped; };
static void see_name(void *user, const char *name, uint32_t size)
{
    struct search *f = user;
    size_t n = strlen(name);
    (void)size;
    if (n < 16 || n >= sizeof f->stem || strcmp(name + n - 4, ".rep")) return;
    uint32_t k = (uint32_t)strtoul(name, 0, 10);
    if (!k) return;
    if (k == f->current && held_number == k) return;    /* once more when it is closed */
    if (k == f->current && RLOAD(&G.report_status) == DIAG_REPORT_SAVING) { f->skipped = 1; return; }
    if (!f->number || k < f->number) { f->number = k; memcpy(f->stem, name, n - 4); f->stem[n - 4] = 0; }
}

/* Offers the oldest reported file that the computer does not have. The folder is only read after something
 * changed. */
static uint32_t none_at;
static void offer_file(void)
{
    char path[192], best[40];
    struct stat st;
    uint32_t size = 0, seq = ALOAD(&G.reported);
    struct search f = { .current = writer_current(&size) };
    if (seq == none_at || ALOAD(&G.ready) != 1 || port_list(G.dir, see_name, &f)) return;
    if (!f.number) { if (!f.skipped) none_at = seq; return; }
    uint32_t best_number = f.number, current = f.current;
    snprintf(best, sizeof best, "%.34s.kdg", f.stem);
    end_out();
    RSTORE(&link_sending, best_number);
    out.number = best_number;
    out.is_current = best_number == current;
    memcpy(out.leaf, best, sizeof best);
    if (out.is_current) out.size = size;
    else {
        writer_make_name(path, sizeof path, best);
        out.fd = open(path, O_RDONLY);
        if (out.fd < 0 || stat(path, &st)) {        /* a marker without its log */
            side_file(path, sizeof path, best, ".rep");
            unlink(path);
            end_out();
            return;
        }
        out.size = (uint32_t)st.st_size;
    }
    out.offered = now_ms();
    sha256_init(&out.sha);
    uint8_t *b = con.tx + HEAD;
    put32(b, out.number);
    put32(b + 4, out.size);
    b[8] = (uint8_t)out.is_current;
    b[9] = (uint8_t)strlen(best);
    memcpy(b + 10, best, b[9]);
    queue(M_OFFER, 10u + b[9]);
}

static int read_out(uint8_t *dst, uint32_t n)
{
    if (out.is_current) return writer_read_current(out.number, out.at, dst, n) == (int)n;
    uint32_t got = 0;
    while (got < n) {
        int k = (int)read(out.fd, dst + got, n - got);
        if (k <= 0) return 0;
        got += (uint32_t)k;
    }
    return 1;
}

/* What the computer already has is still read, for the checksum over the whole file. */
static void send_piece(void)
{
    uint8_t *b = con.tx + HEAD;
    uint32_t n = out.size - out.at < PIECE ? out.size - out.at : PIECE;
    if (!n) {
        put32(b, out.number);
        put32(b + 4, out.size);
        sha256_end(&out.sha, b + 8);
        queue(M_DONE, 40);
        out.active = 2;
        out.offered = now_ms();
        return;
    }
    if (!read_out(b + 8, n)) { end_out(); return; }     /* closed or deleted meanwhile: offered again */
    sha256_add(&out.sha, b + 8, n);
    out.at += n;
    if (out.at <= out.want_from) return;
    put32(b, out.number);
    put32(b + 4, out.at - n);
    queue(M_DATA, 8 + n);
}

/* ---- the speed test's results, next to our folder: each is sent when it is new to this connection */

static const char *const text_name[] = {"speedtest.txt", "speedtest-old.txt", "speedtest-old3ds.txt"};
enum { TEXTS = sizeof text_name / sizeof text_name[0] };
static struct { int32_t size; int64_t time; } text_sent[TEXTS];

static int send_text(void)                          /* one at a time; 0: none is new */
{
    char path[192];
    struct stat st;
    const char *slash = strrchr(G.dir, '/');
    for (int i = 0; i < TEXTS; i++) {
        snprintf(path, sizeof path, "%.*s%s", slash ? (int)(slash - G.dir) + 1 : 0, G.dir, text_name[i]);
        if (stat(path, &st) || st.st_size <= 0 || ((int32_t)st.st_size == text_sent[i].size && (int64_t)st.st_mtime == text_sent[i].time)) continue;
        text_sent[i].size = (int32_t)st.st_size;
        text_sent[i].time = (int64_t)st.st_mtime;
        int fd = open(path, O_RDONLY), n;
        uint32_t len = 0;
        if (fd < 0) continue;
        while (len < MAX_TEXT && (n = (int)read(fd, con.tx + HEAD + len, MAX_TEXT - len)) > 0) len += (uint32_t)n;
        close(fd);
        if (!len) continue;
        queue(M_TEXT, len);
        return 1;
    }
    return 0;
}

/* ---- one connection */

static int handle(int type, const uint8_t *b, uint32_t len)
{
    char path[192], to[192];
    switch (type) {
    case M_WANT:
        if (len == 8 && out.number && get32(b) == out.number && !out.active) {
            out.want_from = get32(b + 4);
            if (out.want_from > out.size) out.want_from = 0;
            if (out.want_from < out.size) out.want_from -= out.want_from % PIECE;
            out.active = 1;
        }
        return 1;
    case M_RESULT:
        if (len != 5 || !out.number || get32(b) != out.number) return 1;
        if (b[4]) {         /* 1 stored, 2 refused for good: either way it is not offered again */
            if (out.is_current) held_number = out.number;
            else {
                side_file(path, sizeof path, out.leaf, ".rep");
                side_file(to, sizeof to, out.leaf, ".snt");
                unlink(to);
                rename(path, to);
            }
        }
        end_out();
        return 1;
    case M_WELCOME: case M_PONG: return 1;
    default: return 0;
    }
}

static void send_live(void)
{
    uint32_t t = live.tail, len = 0;
    for (uint32_t i = 0; i < 4; i++) len |= (uint32_t)live.buf[(t + i) % LIVE_RING] << (8 * i);
    for (uint32_t i = 0; i < len; i++) con.tx[HEAD + i] = live.buf[(t + 4 + i) % LIVE_RING];
    ASTORE(&live.tail, t + 4 + len);
    queue(M_LIVE, len);
}

static void talk(void)
{
    char id[33], *text = (char *)con.tx + HEAD;
    uint32_t len, now = now_ms(), last_scan = now - 10000, last_text = now - 20000;
    for (int i = 0; i < 16; i++) snprintf(id + 2 * i, 3, "%02x", G.build_hash[i]);
    queue(M_INFO, (uint32_t)snprintf(text, 1024, "link=2\ngit_commit=%s\nbuild_hash=%s\n", G.git_commit, id));
    con.last_rx = con.last_ping = now;
    memset(text_sent, 0, sizeof text_sent);
    RSTORE(&note, N_NONE);
    ASTORE(&live.tail, ALOAD(&live.head));
    ASTORE(&link_status, DIAG_LINK_CONNECTED);
    while (!stopping()) {
        int busy = 0, type;
        while (con.tx_at < con.tx_len) {
            int k = (int)send(con.fd, con.tx + con.tx_at, con.tx_len - con.tx_at, 0);
            if (k < 0 && would_block()) break;
            if (k <= 0) return;
            con.tx_at += (uint32_t)k;
            busy = 1;
        }
        if (con.tx_at == con.tx_len) con.tx_len = con.tx_at = 0;
        type = next_message(&len);
        if (type < 0) return;
        if (type > 0) { busy = 1; if (!handle(type, con.rx + HEAD, len)) return; }
        now = now_ms();
        if (now - con.last_rx > 20000) return;
        if (out.number && out.active != 1 && now - out.offered > 15000) end_out();
        if (!con.tx_len) {
            if (ALOAD(&live.head) != live.tail) { send_live(); busy = 1; }
            else if (now - con.last_ping > 5000) { con.last_ping = now; queue(M_PING, 0); }
            else if (RLOAD(&writer_online)) ;       /* the game needs the network: files wait */
            else if (out.active == 1) { send_piece(); busy = 1; }
            else if (!RLOAD(&writer_playing) && now - last_text > 10000) { if (!send_text()) last_text = now; }
            else if (!out.number && now - last_scan > 3000) { last_scan = now; offer_file(); }
        }
        port_sleep_ms(busy ? 1 : 15);
    }
}

static void pause_ms(uint32_t ms)
{
    uint32_t t0 = now_ms();
    while (!stopping() && now_ms() - t0 < ms) port_sleep_ms(50);
}

void link_main(void)
{
    uint32_t rounds = 0;                            /* without success */
    port_thread_enter(0);
    con.fd = out.fd = -1;
    held_number = none_at = 0;
    memset(declined, 0, sizeof declined);
    memset(&peer, 0, sizeof peer);
    if (!read_key("link.key") && !read_key("link.new")) memset(&peer, 0, sizeof peer);
    while (!ALOAD(&G.stop_link)) {
        struct place found[MAX_FOUND];
        int unknown, n, r = 0;
        if (AXCHG(&forget, 0)) {
            delete_key();
            memset(declined, 0, sizeof declined);
            RSTORE(&note, N_NONE);
            RSTORE(&link_status, DIAG_LINK_UNPAIRED);
            rounds = 0;
        }
        if (in_the_way()) {
            RSTORE(&link_status, DIAG_LINK_PAUSED);
            port_sleep_ms(100);
            continue;
        }
        uint32_t resting = peer.paired ? DIAG_LINK_SEARCHING : DIAG_LINK_UNPAIRED, st = RLOAD(&link_status);
        if (st != resting && !(peer.paired && st == DIAG_LINK_REFUSED)) RSTORE(&link_status, resting);
        n = find(peer.paired ? TO_CONNECT : TO_PAIR, found, &unknown);
        for (int i = 0; i < n && r <= 0 && !stopping(); i++) {
            if (peer.paired) r = open_socket(found[i]) ? 0 : handshake();
            else {
                r = pair(found[i]);
                if (r <= 0 && RLOAD(&note) != N_NO_RANDOM) RSTORE(&note, r < 0 ? N_DECLINED : N_FAILED);
                RSTORE(&link_status, r > 0 ? DIAG_LINK_PAIRING : DIAG_LINK_UNPAIRED);
            }
            if (r > 0) {
                if (peer.last.ip != found[i].ip || peer.last.port != found[i].port) { peer.last = found[i]; save_key(); }
                talk();
            }
            drop_connection();
        }
        if (stopping()) continue;
        if (peer.paired) RSTORE(&link_status, r < 0 || (!n && unknown) ? DIAG_LINK_REFUSED : DIAG_LINK_SEARCHING);
        rounds = r > 0 ? 0 : rounds + 1;
        /* Nobody there: often at first, later every 15 s, every 60 s during an online game. */
        pause_ms(r > 0 ? 1000 : RLOAD(&writer_online) ? 60000 : rounds < 30 ? 3000 : 15000);
    }
    drop_connection();
    memset(&peer, 0, sizeof peer);
}
