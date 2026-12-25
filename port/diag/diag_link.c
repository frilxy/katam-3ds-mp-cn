/* Wireless link, console side. Wire format: LINK.md. The console only ever connects out, to the one
 * paired address on its own network, and both ends prove that they know the key before anything else
 * is said. Sockets never block: on the 3DS a blocked call would hold up the game's own network. */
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

enum { DEFAULT_PORT = 27886, MAX_BODY = 32768 + 64, HEAD = 8, MAC = 16, PIECE = 16384, LIVE_RING = 65536,
    PBKDF2_ROUNDS = 10000, MAX_BUILD = 64 << 20 };
enum { M_INFO = 1, M_LIVE, M_OFFER, M_DATA, M_DONE, M_BUILD_STATE, M_PING, M_BUILD_WANT,
    M_WELCOME = 16, M_WANT, M_RESULT, M_BUILD_OFFER, M_BUILD_DATA, M_PONG };
enum { HELLO_LEN = 56, CHALLENGE_LEN = 72 };

uint32_t link_sending, link_status;

/* ---- from other threads */

static struct { uint32_t state; char address[40], code[24]; } ask;  /* 0 free 1 filling 2 pair 3 address 4 forget */
static struct { uint32_t head, tail, dropped; uint8_t buf[LIVE_RING]; } live;
static struct { uint32_t status, answer, is_cia, size, received; char name[48], id[36]; uint8_t sha[32]; } build;
static uint32_t running;

void link_live(const uint8_t *p, uint32_t len)
{
    if (RLOAD(&link_status) != DIAG_LINK_CONNECTED) return;
    uint32_t h = live.head, n = len + 4;
    if (LIVE_RING - (h - ALOAD(&live.tail)) < n) { AADD(&live.dropped, 1); return; }
    for (uint32_t i = 0; i < n; i++)
        live.buf[(h + i) % LIVE_RING] = i < 4 ? (uint8_t)(len >> (8 * i)) : p[i - 4];
    ASTORE(&live.head, h + n);
}

static int post(uint32_t what, const char *address, const char *code)
{
    if (!RLOAD(&running) || !acas(&ask.state, 0, 1)) return -1;
    copy_text(ask.address, sizeof ask.address, address);
    copy_text(ask.code, sizeof ask.code, code);
    ASTORE(&ask.state, what);
    return 0;
}

/* a.b.c.d or a.b.c.d:port */
static int parse_address(const char *s, uint32_t *ip, uint16_t *port)
{
    uint32_t part[5] = { 0, 0, 0, 0, DEFAULT_PORT };
    int i = 0, digits = 0;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            part[i] = digits ? part[i] * 10 + (uint32_t)(*s - '0') : (uint32_t)(*s - '0');
            if (++digits > 5 || part[i] > (i == 4 ? 65535u : 255u)) return -1;
        } else {
            if (!digits) return -1;
            if (!*s) break;
            if (*s != (i == 3 ? ':' : '.') || ++i > 4) return -1;
            digits = 0;
        }
    }
    if (i < 3 || !part[4]) return -1;
    *ip = part[0] << 24 | part[1] << 16 | part[2] << 8 | part[3];
    *port = (uint16_t)part[4];
    return 0;
}

/* Letters and digits of the code, upper case; look-alikes are folded as in Crockford base 32. */
static int clean_code(char o[17], const char *in)
{
    int n = 0;
    for (; *in; in++) {
        char c = *in >= 'a' && *in <= 'z' ? (char)(*in - 32) : *in;
        if (c == '-' || c == ' ') continue;
        if (c == 'O') c = '0';
        if (c == 'I' || c == 'L') c = '1';
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) || n == 16) return -1;
        o[n++] = c;
    }
    o[n] = 0;
    return n == 12 || n == 16 ? n : -1;
}

/* The last 4 characters of a 16-character code are the low 20 bits of the Mac's address. */
static int address_from_code(char *o, size_t cap, const char *tail)
{
    static const char letters[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    uint32_t v = 0, own = port_own_ip();
    for (int i = 0; i < 4; i++) {
        const char *p = strchr(letters, tail[i]);
        if (!p) return -1;
        v = v << 5 | (uint32_t)(p - letters);
    }
    if (!own) return -1;
    v |= own & 0xFFF00000u;
    snprintf(o, cap, "%u.%u.%u.%u", (unsigned)(v >> 24), (unsigned)(v >> 16 & 255), (unsigned)(v >> 8 & 255), (unsigned)(v & 255));
    return 0;
}

int diag_link_status(void) { return (int)RLOAD(&link_status); }

int diag_link_pair(const char *address, const char *code)
{
    uint32_t ip; uint16_t port; char c[17], from_code[20];
    int n = code ? clean_code(c, code) : -1;
    if (n < 0) return -1;
    if (!address) {
        if (n != 16 || address_from_code(from_code, sizeof from_code, c + 12)) return -1;
        address = from_code;
    }
    c[12] = 0;
    if (parse_address(address, &ip, &port)) return -1;
    if (post(2, address, c)) return -1;
    RSTORE(&link_status, DIAG_LINK_PAIRING);
    return 0;
}

int diag_link_set_address(const char *address)
{
    uint32_t ip; uint16_t port;
    if (!address || parse_address(address, &ip, &port)) return -1;
    return post(3, address, "");
}

void diag_link_forget(void) { post(4, "", ""); }

void diag_build_info(struct diag_build *o)
{
    memset(o, 0, sizeof *o);
    o->status = (int32_t)ALOAD(&build.status);
    if (!o->status) return;
    o->is_cia = build.is_cia;
    o->size = build.size;
    o->received = RLOAD(&build.received);
    memcpy(o->name, build.name, sizeof o->name);
    memcpy(o->id, build.id, sizeof o->id);
}

void diag_build_answer(int install)
{
    uint32_t s = ALOAD(&build.status);
    if (s == DIAG_BUILD_ASK) ASTORE(&build.answer, install ? 1 : 2);
    else if (s >= DIAG_BUILD_DONE) ASTORE(&build.answer, 3);    /* the result has been read */
}

void diag_link_start(void)
{
    if (!RLOAD(&G.on) || !G.dev_link || RLOAD(&running)) return;
    ASTORE(&G.stop_link, 0);
    ASTORE(&ask.state, 0);
    ASTORE(&running, 1);
    RSTORE(&link_status, DIAG_LINK_UNPAIRED);
    if (port_start_thread(1, link_main, G.core)) { ASTORE(&running, 0); RSTORE(&link_status, DIAG_LINK_OFF); }
}

void diag_link_stop(void)
{
    if (!RLOAD(&running)) return;
    ASTORE(&G.stop_link, 1);
    port_join_thread(1);
    ASTORE(&running, 0);
    RSTORE(&link_status, DIAG_LINK_OFF);
}

/* ---- everything below runs on the link thread */

static struct { char address[40]; uint8_t id[16], key[32]; int paired; } peer;
static struct {
    int fd;
    struct hmac tx_key, rx_key;
    uint64_t tx_seq, rx_seq;
    uint8_t rx[HEAD + MAX_BODY + MAC], tx[HEAD + MAX_BODY + MAC];
    uint32_t rx_len, tx_len, tx_at, last_rx, last_ping;
} con;
static struct { int fd; uint32_t number, size, at, want_from, offered, is_current, active; char leaf[40]; struct sha256 sha; } out;
static uint32_t held_number;    /* the open file: the Mac has the report in it */

static uint32_t now_ms(void) { return (uint32_t)(port_time() / (port_tick_hz / 1000)); }
static void put32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p)
{ return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static int unhex(uint8_t *o, const char *s, int n)
{
    for (int i = 0; i < 2 * n; i++) {
        int c = s[i], v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return -1;
        o[i / 2] = (uint8_t)(i & 1 ? o[i / 2] | v : v << 4);
    }
    return 0;
}
static void to_hex(char *o, const uint8_t *p, int n) { for (int i = 0; i < n; i++) snprintf(o + 2 * i, 3, "%02x", p[i]); }

static void load_key(void)
{
    char path[192], t[256] = "", *p, *q;
    uint32_t ip; uint16_t port;
    memset(&peer, 0, sizeof peer);
    writer_make_name(path, sizeof path, "link.key");
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    int n = (int)read(fd, t, sizeof t - 1);
    close(fd);
    if (n <= 0) return;
    if (!(p = strstr(t, "address=")) || !(q = strchr(p, '\n')) || q - p - 8 >= (int)sizeof peer.address) return;
    memcpy(peer.address, p + 8, (size_t)(q - p - 8));
    if (parse_address(peer.address, &ip, &port)) return;
    if (!(p = strstr(t, "\nid=")) || strlen(p) < 36 || unhex(peer.id, p + 4, 16)) return;
    if (!(p = strstr(t, "\nkey=")) || strlen(p) < 69 || unhex(peer.key, p + 5, 32)) return;
    peer.paired = 1;
}

static void save_key(void)
{
    char path[192], t[256], id[33], key[65];
    to_hex(id, peer.id, 16);
    to_hex(key, peer.key, 32);
    int n = snprintf(t, sizeof t, "address=%s\nid=%s\nkey=%s\n", peer.address, id, key);
    writer_make_name(path, sizeof path, "link.key");
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return;
    if (write(fd, t, (size_t)n) == n) fsync(fd);
    close(fd);
}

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

static int stopping(void) { return ALOAD(&G.stop_link) || ALOAD(&ask.state) > 1; }
static int would_block(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR; }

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

static int open_socket(const char *address)
{
    struct sockaddr_in a;
    uint32_t ip, t0 = now_ms();
    uint16_t port;
    if (parse_address(address, &ip, &port) || !port_net_allowed(ip)) {
        RSTORE(&link_status, DIAG_LINK_BAD_ADDRESS);
        return -1;
    }
    con.fd = socket(AF_INET, SOCK_STREAM, 0);
    if (con.fd < 0) return -1;
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(con.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(ip);
    int fl = fcntl(con.fd, F_GETFL, 0);
    if (fl < 0 || fcntl(con.fd, F_SETFL, fl | O_NONBLOCK) < 0) { drop_connection(); return -1; }
    /* Calling connect() again tells the outcome on every system; poll() on the 3DS is known to report
     * errors late. */
    while (connect(con.fd, (struct sockaddr *)&a, sizeof a) < 0) {
        if (errno == EISCONN) break;
        if (!(would_block() || errno == EALREADY) || stopping() || now_ms() - t0 > 4000) { drop_connection(); return -1; }
        port_sleep_ms(50);
    }
    return 0;
}

static void derive(uint8_t o[32], const uint8_t key[32], const char *label, const uint8_t *hello, const uint8_t *challenge)
{
    struct hmac h;
    hmac_init(&h, key, 32);
    hmac_add(&h, label, strlen(label));
    hmac_add(&h, hello, HELLO_LEN);
    hmac_add(&h, challenge, 40);
    hmac_end(&h, o);
}

/* 1 connected, 0 try later, -1 refused */
static int handshake(const char *code)
{
    uint8_t hello[HELLO_LEN] = "KDL1", ch[CHALLENGE_LEN], key[32], m[32], salt[80];
    hello[4] = code ? 1 : 2;
    memcpy(hello + 8, peer.id, 16);
    if (port_random(hello + 24, 32)) return 0;
    if (!transfer(hello, HELLO_LEN, 1) || !transfer(ch, 8, 0)) return 0;
    if (memcmp(ch, "KDL1", 4)) return -1;
    if (ch[4]) return ch[4] == 3 ? 0 : -1;
    if (!transfer(ch + 8, CHALLENGE_LEN - 8, 0)) return 0;
    if (code) {
        memcpy(salt, peer.id, 16);
        memcpy(salt + 16, hello + 24, 32);
        memcpy(salt + 48, ch + 8, 32);
        pbkdf2_sha256(code, salt, sizeof salt, PBKDF2_ROUNDS, key);
    } else memcpy(key, peer.key, 32);
    derive(m, key, "mac", hello, ch);
    if (!same_bytes(m, ch + 40, 32)) return -1;         /* not the paired Mac: tell it nothing */
    derive(m, key, "console", hello, ch);
    if (!transfer(m, 32, 1)) return 0;
    derive(m, key, "to mac", hello, ch);
    hmac_init(&con.tx_key, m, 32);
    derive(m, key, "to console", hello, ch);
    hmac_init(&con.rx_key, m, 32);
    con.tx_seq = con.rx_seq = 0;
    if (code) derive(peer.key, key, "long term", hello, ch);
    return 1;
}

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

/* Offers the oldest reported file that the Mac does not have. The folder is only read after something changed. */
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

/* What the Mac already has is still read, for the checksum over the whole file. */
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

/* ---- receiving a build */

static int build_fd = -1;
static uint32_t build_wanted, build_note;       /* note: tell the Mac the new status */

static void build_path(char *p, size_t cap) { writer_make_name(p, cap, build.is_cia ? "incoming.cia" : "incoming.3dsx"); }

static void build_end(uint32_t status, const char *text)
{
    if (build_fd >= 0) close(build_fd);
    build_fd = -1;
    if (text) copy_text(build.name, sizeof build.name, text);
    ASTORE(&build.answer, 0);
    ASTORE(&build.status, status);
    build_note = 1;
}

static void build_offer(const uint8_t *b, uint32_t len)
{
    uint32_t st = RLOAD(&build.status), n = 0;
    if (len < 54 || b[53] > len - 54) return;
    if (st == DIAG_BUILD_ASK || st == DIAG_BUILD_INSTALLING) { build_note = 1; return; }
    if (st == DIAG_BUILD_RECEIVING && !memcmp(build.sha, b + 4, 32)) {      /* after a lost connection */
        build_wanted = 1;
        return;
    }
    uint32_t size = get32(b);
    if (!size || size > MAX_BUILD || b[36] > 1) return;
    if (build_fd >= 0) close(build_fd);
    build_fd = -1;
    ASTORE(&build.status, DIAG_BUILD_NONE);
    build.size = size;
    build.is_cia = b[36];
    memcpy(build.sha, b + 4, 32);
    to_hex(build.id, b + 37, 16);
    for (uint32_t i = 0; i < b[53] && n + 1 < sizeof build.name; i++) {
        char c = (char)b[54 + i];
        int ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' || c == '-' || c == '_';
        build.name[n++] = ok ? c : '_';
    }
    build.name[n] = 0;
    RSTORE(&build.received, 0);
    ASTORE(&build.answer, 0);
    ASTORE(&build.status, DIAG_BUILD_RECEIVING);
    build_wanted = 1;
}

static void build_data(const uint8_t *b, uint32_t len)
{
    if (RLOAD(&build.status) != DIAG_BUILD_RECEIVING || build_fd < 0 || len < 5) return;
    uint32_t have = build.received, n = len - 4;
    if (get32(b) != have || n > build.size - have) return;
    if (write(build_fd, b + 4, n) != (int)n) { build_end(DIAG_BUILD_FAILED, "SD card full or faulty"); return; }
    RSTORE(&build.received, have + n);
}

/* Checks what is really on the card. Uses con.tx as its buffer, so nothing may be waiting there. */
static void build_check(void)
{
    char path[192];
    uint8_t d[32], *t = con.tx + HEAD;
    struct sha256 s;
    int n;
    uint32_t total = 0;
    fsync(build_fd);
    close(build_fd);
    build_path(path, sizeof path);
    build_fd = open(path, O_RDONLY);
    sha256_init(&s);
    while (build_fd >= 0 && (n = (int)read(build_fd, t, PIECE)) > 0) { sha256_add(&s, t, (uint32_t)n); total += (uint32_t)n; }
    sha256_end(&s, d);
    if (total == build.size && same_bytes(d, build.sha, 32)) { build_end(DIAG_BUILD_ASK, 0); return; }
    build_end(DIAG_BUILD_FAILED, "damaged on the way");
    unlink(path);
}

static void build_step(void)        /* nothing is waiting to be sent */
{
    char path[192], err[48] = "";
    uint32_t st = RLOAD(&build.status), a = AXCHG(&build.answer, 0);
    if (st == DIAG_BUILD_ASK && a) {
        build_path(path, sizeof path);
        if (a == 2) { unlink(path); build_end(DIAG_BUILD_NONE, "declined"); return; }
        ASTORE(&build.status, DIAG_BUILD_INSTALLING);
        int bad = port_install_build(path, (int)build.is_cia, err, sizeof err);
        if (!bad) unlink(path);
        build_end(bad ? DIAG_BUILD_FAILED : DIAG_BUILD_DONE, bad ? err : "installed: restart the game");
        return;
    }
    if (st >= DIAG_BUILD_DONE && a == 3) { ASTORE(&build.status, DIAG_BUILD_NONE); return; }
    if (RLOAD(&link_status) != DIAG_LINK_CONNECTED) return;
    if (st == DIAG_BUILD_RECEIVING && build_wanted && !RLOAD(&writer_online)) {
        build_wanted = 0;
        if (build_fd < 0) {
            build_path(path, sizeof path);
            build_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            RSTORE(&build.received, 0);
            if (build_fd < 0) { build_end(DIAG_BUILD_FAILED, "cannot write to the SD card"); return; }
        }
        put32(con.tx + HEAD, build.received);
        queue(M_BUILD_WANT, 4);
        return;
    }
    if (st == DIAG_BUILD_RECEIVING && build_fd >= 0 && build.received == build.size) build_check();
    if (build_note) {
        uint8_t *b = con.tx + HEAD;
        uint32_t n = (uint32_t)strlen(build.name);
        build_note = 0;
        b[0] = (uint8_t)RLOAD(&build.status);
        memcpy(b + 1, build.name, n);
        queue(M_BUILD_STATE, 1 + n);
    }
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
    case M_BUILD_OFFER: build_offer(b, len); return 1;
    case M_BUILD_DATA: build_data(b, len); return 1;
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
    uint32_t len, now = now_ms(), last_scan = now - 10000;
    to_hex(id, G.build_hash, 16);
    queue(M_INFO, (uint32_t)snprintf(text, 1024, "link=1\ngit_commit=%s\nbuild_hash=%s\n", G.git_commit, id));
    con.last_rx = con.last_ping = now;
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
        if (!con.tx_len) build_step();
        if (!con.tx_len) {
            if (ALOAD(&live.head) != live.tail) { send_live(); busy = 1; }
            else if (now - con.last_ping > 5000) { con.last_ping = now; queue(M_PING, 0); }
            else if (RLOAD(&writer_online)) ;       /* the game needs the network: bundles wait */
            else if (out.active == 1) { send_piece(); busy = 1; }
            else if (!out.number && now - last_scan > 3000) { last_scan = now; offer_file(); }
        }
        port_sleep_ms(busy ? 1 : 15);
    }
}

static void pause_ms(uint32_t ms)
{
    uint32_t t0 = now_ms();
    while (!stopping() && now_ms() - t0 < ms) { build_step(); port_sleep_ms(50); }
}

static void pair(const char *address, const char *code)
{
    static const uint8_t zero[16];
    int r = 0, bad = 0;
    typeof(peer) old = peer;
    copy_text(peer.address, sizeof peer.address, address);
    RSTORE(&link_status, DIAG_LINK_PAIRING);
    if (!memcmp(peer.id, zero, 16) && port_random(peer.id, 16)) r = -1;
    for (int i = 0; i < 3 && !r && !bad && !stopping(); i++) {
        if (!open_socket(peer.address)) r = handshake(code);
        else bad = RLOAD(&link_status) == DIAG_LINK_BAD_ADDRESS;
        if (r > 0) {        /* the first message proves that the Mac has stored the key as well */
            uint32_t len, t0 = now_ms();
            int type = 0;
            while (!(type = next_message(&len)) && now_ms() - t0 < 5000 && !stopping()) port_sleep_ms(10);
            r = type == M_WELCOME ? 1 : -1;
        }
        if (r <= 0) { drop_connection(); if (!r) port_sleep_ms(500); }
    }
    if (r > 0) { peer.paired = 1; save_key(); talk(); drop_connection(); return; }
    peer = old;
    if (!bad) RSTORE(&link_status, DIAG_LINK_REFUSED);
    if (peer.paired) pause_ms(5000);
}

void link_main(void)
{
    port_thread_enter(0);
    con.fd = out.fd = -1;
    held_number = none_at = 0;
    load_key();
    while (!ALOAD(&G.stop_link)) {
        uint32_t what = ALOAD(&ask.state);
        if (what > 1) {
            char address[40], code[24], path[192];
            memcpy(address, ask.address, sizeof address);
            memcpy(code, ask.code, sizeof code);
            ASTORE(&ask.state, 0);
            if (what == 2) pair(address, code);
            else if (what == 3) {
                copy_text(peer.address, sizeof peer.address, address);
                if (peer.paired) save_key();
            } else {
                writer_make_name(path, sizeof path, "link.key");
                unlink(path);
                memset(&peer, 0, sizeof peer);
                RSTORE(&link_status, DIAG_LINK_UNPAIRED);
            }
            continue;
        }
        if (!peer.paired) { pause_ms(200); continue; }
        if (RLOAD(&link_status) != DIAG_LINK_REFUSED) RSTORE(&link_status, DIAG_LINK_SEARCHING);
        int r = 0;
        if (!open_socket(peer.address)) r = handshake(0);
        if (r > 0) { talk(); RSTORE(&link_status, DIAG_LINK_SEARCHING); }
        drop_connection();
        if (r < 0) RSTORE(&link_status, DIAG_LINK_REFUSED);
        /* Absent Mac: one attempt every 15 s, every 60 s during an online game. */
        pause_ms(r > 0 ? 1000 : r < 0 ? 30000 : RLOAD(&writer_online) ? 60000 : 15000);
    }
    drop_connection();
    if (build_fd >= 0) { close(build_fd); build_fd = -1; ASTORE(&build.status, DIAG_BUILD_NONE); }
}
