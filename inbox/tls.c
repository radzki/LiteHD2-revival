/* tls.c - HTTPS client that lives in the freed Kartina TV block (tools/FORMAT.md sections 66-71).
 *
 * Built with GCC (-ffixed-s6: the firmware keeps a hardware base in s6) and BearSSL, linked at 0x881CA498.
 * The file starts with a jump table so that callers (inbox/xt.c) use fixed addresses:
 *     +0   int https_get(const char *url, unsigned char *buf, int size, int *status)
 *     +8   update check: replaces `jal http_get` at 0x88287810 of the network update page
 *     +16  update download, opener: replaces the `jal` at 0x88286d3c
 *     +24  update download, reader: replaces the `jal` at 0x88286bbc
 *     +32  200 bytes: address of the update description (fw.json), written by tools/patch_fw.py;
 *          empty = the page keeps using its plain-HTTP address
 *     +232 void upd_watch_start(void): starts the background check for a newer version (once)
 *     +240 int web_hook(conn): request callback of the box's web server (tools/patch_fw.py points the
 *          server at it); answers "/" with the phone remote page, everything else goes to the firmware
 *     +248 int ir_check(id): the infrared driver's remote-ID test (tools/patch_fw.py --remote-import);
 *          accepts a second remote whose codes were imported from remote.txt into the box's settings
 * The server certificate is NOT validated (see tls_profile.h). */
#include <stddef.h>
#include <stdint.h>
#include "tls_profile.h"

#ifndef TLS_HOSTTEST        /* the entry table and the update-page hooks only make sense inside the firmware */
__asm__(".section .text.a_entry,\"ax\",@progbits\n.set noreorder\n"
        ".globl tls_entry\ntls_entry: j https_get\n nop\n"
        " j upd_check\n nop\n"
        " j upd_open\n nop\n"
        " j upd_read\n nop\n"
        ".globl upd_source\nupd_source: .space 200\n"
        " j upd_watch_start\n nop\n"
        " j web_hook\n nop\n"
        " j ir_check\n nop\n"
        ".set reorder\n.text\n");
extern const char upd_source[200];
#endif

/* firmware routines (addresses in tls.ld) */
extern void *fw_malloc(unsigned);
extern void fw_free(void *);
extern int fw_socket(int, int, int), fw_connect(int, const void *, int), fw_write(int, const void *, int),
           fw_read(int, void *, int), fw_close(int);
extern int fw_setsockopt(int, int, int, const void *, int);
extern int diag_printf(const char *, ...);
struct hostent { char *h_name; char **h_aliases; int h_addrtype; int h_length; char **h_addr_list; };
extern struct hostent *fw_gethostbyname(const char *);

void *memcpy(void *d, const void *s, size_t n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n) { char *a = d; const char *b = s;
    if (a <= b) while (n--) *a++ = *b++; else while (n--) a[n] = b[n]; return d; }
void *memset(void *d, int c, size_t n) { char *a = d; while (n--) *a++ = (char)c; return d; }
int memcmp(const void *x, const void *y, size_t n) { const unsigned char *a = x, *b = y;
    for (; n--; a++, b++) if (*a != *b) return *a - *b; return 0; }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

#define STATE __attribute__((section(".data")))   /* the room after the binary is not zeroed: no .bss */
static int io_trace STATE = 0;                                   /* developer diagnostics: last raw socket results */
static int sock_rd(void *c, unsigned char *b, size_t n) { int r = fw_read(*(int *)c, b, (int)n);
    if (r <= 0) diag_printf("[tls] read(%d) = %d after %d calls\n", (int)n, r, io_trace); io_trace++; return r <= 0 ? -1 : r; }
static int sock_wr(void *c, const unsigned char *b, size_t n) { int r = fw_write(*(int *)c, b, (int)n);
    if (r <= 0) diag_printf("[tls] write(%d) = %d after %d calls\n", (int)n, r, io_trace); io_trace++; return r <= 0 ? -1 : r; }

#ifdef TLS_HOSTTEST
extern unsigned count(void);
#else
static unsigned count(void) { unsigned v; __asm__ volatile("mfc0 %0, $9" : "=r"(v)); return v; }      /* CP0 Count: the only clock-like source at hand */
#endif

#define IO_TIMEOUT 20                          /* seconds without data before a read or write gives up */
static int dial(const char *host) {
    unsigned char sa[0x20]; struct hostent *h = fw_gethostbyname(host); int fd;
    if (!h || !h->h_addr_list || !h->h_addr_list[0]) return -1;
    memset(sa, 0, sizeof sa);
    sa[0] = 0x10; sa[1] = 2; sa[2] = 443 >> 8; sa[3] = 443 & 0xff;          /* BSD sockaddr_in: len, family, port */
    memcpy(sa + 4, h->h_addr_list[0], 4);
    fd = fw_socket(2, 1, 6);
    diag_printf("[tls] %s = %d.%d.%d.%d, socket %d\n", host, sa[4], sa[5], sa[6], sa[7], fd);
    if (fd < 0) return -1;
    {   int tv[2] = { IO_TIMEOUT, 0 };                                      /* a silent server must not hang the caller */
        fw_setsockopt(fd, 0xffff, 0x1006, tv, sizeof tv);                   /* SOL_SOCKET, SO_RCVTIMEO */
        fw_setsockopt(fd, 0xffff, 0x1005, tv, sizeof tv); }                 /* SO_SNDTIMEO */
    if (fw_connect(fd, sa, sizeof sa) < 0) { fw_close(fd); return -1; }
    return fd;
}

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; return o; }

#define HDR_MAX 12288       /* room for one reply header: GitHub's redirect replies carry several KiB */
#define URL_MAX 1536        /* GitHub's signed download addresses are several hundred characters long */

/* one open download: TLS state, socket, and what is left of the first read after the header */
struct conn {
    struct tls t;
    int fd, status, length;                 /* length = Content-Length, -1 if the server did not say */
    int have, pos;                          /* body bytes already sitting in hdr[pos..have) */
    char url[URL_MAX], req[URL_MAX + 256];
    unsigned char hdr[HDR_MAX];
};

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* value of a header line ("\nname: value\r") inside hdr[0..end), or 0 */
static const char *header(const unsigned char *hdr, int end, const char *name) {
    int i, k, n = (int)strlen(name);
    for (i = 0; i + n + 3 < end; i++) {
        if (hdr[i] != '\n') continue;
        for (k = 0; k < n && lower(hdr[i + 1 + k]) == name[k]; k++) ;
        if (k == n && hdr[i + 1 + n] == ':' && hdr[i + 2 + n] == ' ') return (const char *)hdr + i + 3 + n;
    }
    return 0;
}

/* connect, ask, read the header; 0 = header in c->hdr, 1 = redirect (c->url replaced), -1 = failed */
static int request(struct conn *c, const unsigned char *salt) {
    unsigned seed[8]; char host[128], *o; const char *p = c->url, *v; int got = 0, body = -1, n, i, k;
    if (memcmp(p, "https://", 8)) return -1;
    p += 8;
    for (k = 0; *p && *p != '/' && k < 127; k++) host[k] = *p++;
    host[k] = 0;
    c->fd = dial(host);
    if (c->fd < 0) { diag_printf("[tls] cannot reach %s\n", host); return -1; }
    seed[0] = count(); seed[1] = (unsigned)(size_t)salt; seed[2] = (unsigned)c->fd; seed[3] = (unsigned)(size_t)&seed;
    for (i = 4; i < 8; i++) { volatile unsigned w = 0; while (w < 997u * (unsigned)i) w++; seed[i] = count() ^ c->hdr[i * 61]; }
    io_trace = 0;
    tls_setup(&c->t, host, seed, sizeof seed, sock_rd, sock_wr, &c->fd);
    o = put(c->req, "GET "); o = put(o, *p ? p : "/"); o = put(o, " HTTP/1.0\r\nHost: "); o = put(o, host);
    o = put(o, "\r\nUser-Agent: LiteHD2-revival\r\nAccept: */*\r\nConnection: close\r\n\r\n");
    br_sslio_write_all(&c->t.io, c->req, (size_t)(o - c->req)); br_sslio_flush(&c->t.io);
    while (body < 0 && got < HDR_MAX && (n = br_sslio_read(&c->t.io, c->hdr + got, (size_t)(HDR_MAX - got))) > 0) {
        got += n;
        for (i = 0; i + 3 < got; i++)
            if (c->hdr[i] == '\r' && c->hdr[i + 1] == '\n' && c->hdr[i + 2] == '\r' && c->hdr[i + 3] == '\n') { body = i + 4; break; }
    }
    if (body < 0) {
        diag_printf("[tls] %s: no reply header, engine error %d\n", host, br_ssl_engine_last_error(&c->t.cc.eng));
        fw_close(c->fd); return -1;
    }
    c->status = got > 12 ? (c->hdr[9] - '0') * 100 + (c->hdr[10] - '0') * 10 + (c->hdr[11] - '0') : 0;
    if (c->status / 100 == 3 && (v = header(c->hdr, body, "location")) != 0) {
        for (k = 0; v[k] != '\r' && k < URL_MAX - 1; k++) c->url[k] = v[k];
        c->url[k] = 0; fw_close(c->fd); return 1;
    }
    c->length = -1;
    if ((v = header(c->hdr, body, "content-length")) != 0)
        for (c->length = 0; *v >= '0' && *v <= '9'; v++) c->length = c->length * 10 + (*v - '0');
    c->pos = body; c->have = got;
    return 0;
}

/* open "https://host/path", following redirects; the reply's status and length are in the result */
static struct conn *conn_open(const char *url) {
    struct conn *c = fw_malloc(sizeof *c); int hops, r = -1, k;
    if (!c) return 0;
    for (k = 0; url[k] && k < URL_MAX - 1; k++) c->url[k] = url[k];
    c->url[k] = 0;
    for (hops = 0; hops < 5 && (r = request(c, (const unsigned char *)url)) == 1; hops++) ;
    if (r != 0) { fw_free(c); return 0; }
    return c;
}

/* next piece of the body: > 0 bytes, or 0 at the end or on an error */
static int conn_read(struct conn *c, unsigned char *buf, int n) {
    int r;
    if (c->pos < c->have) {
        r = c->have - c->pos; if (r > n) r = n;
        memcpy(buf, c->hdr + c->pos, (size_t)r); c->pos += r;
        return r;
    }
    r = br_sslio_read(&c->t.io, buf, (size_t)n);
    return r > 0 ? r : 0;
}

static void conn_close(struct conn *c) { fw_close(c->fd); fw_free(c); }

/* https_get("https://host/path", buf, size, &status): body into buf, length returned; follows redirects */
int https_get(const char *url, unsigned char *buf, int size, int *status) {
    struct conn *c = conn_open(url); int got = 0, n, st = 0;
    if (c) {
        st = c->status;
        while (got < size && (n = conn_read(c, buf + got, size - got)) > 0) got += n;
        conn_close(c);
    } else got = -1;
    if (status) *status = st;
    diag_printf("[tls] status %d, %d bytes\n", st, got);
    return got;
}

#ifndef TLS_HOSTTEST
/* ---- network update page (tools/FORMAT.md sections 33, 73, 74) ---- */
extern char *fw_http_get(const char *url, int *len);
extern void fw_popup_close(int id, int how);
#define UPD_STATE    (*(volatile int *)0x806041a0)
#define UPD_BUFFER   (*(unsigned char **)0x80604180)
#define UPD_RECEIVED (*(volatile int *)0x80604184)
#define UPD_SIZE     (*(volatile int *)0x80604190)
#define UPD_WAITING  (*(volatile unsigned char *)0x8060418c)

static int is_https(const char *u) { return !memcmp(u, "https://", 8); }

extern int fw_sleep(unsigned ms);
static volatile int watch_busy STATE = 0;      /* the background check is on the network */

/* the page's version check: same contract as the firmware's http_get (malloc'd text, length through len) */
char *upd_check(const char *url, int *len) {
    const char *src = upd_source[0] ? upd_source : url;
    char *body; int n, st = 0;
    if (!is_https(src)) return fw_http_get(url, len);
    *len = 0;
    for (n = 0; watch_busy && n < 100; n++) fw_sleep(100);
    body = fw_malloc(8192);
    if (!body) return 0;
    n = https_get(src, (unsigned char *)body, 8191, &st);
    if (st != 200 || n <= 0) { fw_free(body); return 0; }
    body[n] = 0; *len = n;
    return body;
}

/* The page timer does the download itself, one piece per tick (about 300 ms). Blocking it for the whole
   image crashed the box (FORMAT.md section 79), so only the two calls it makes are replaced:
   the opener (connect, request, header) and the reader (next piece). */
extern int fw_upd_opener(const char *url, int *size, int retries);
extern int fw_upd_reader(unsigned char *chunk, int max);
static struct conn *upd_conn STATE = 0;
static int upd_left STATE = 0;
#define UPD_PIECE 0x10000                  /* at most this much per tick */

static void upd_fail(void) {               /* back to the list instead of retrying for ever */
    if (upd_conn) { conn_close(upd_conn); upd_conn = 0; }
    UPD_STATE = 2; fw_popup_close(0x5a, 0xaa); UPD_WAITING = 0;
    diag_printf("[tls] update download failed\n");
}

int upd_open(const char *url, int *size, int retries) {
    if (upd_conn) { conn_close(upd_conn); upd_conn = 0; }
    if (!is_https(url)) return fw_upd_opener(url, size, retries);
    upd_conn = conn_open(url);
    if (!upd_conn || upd_conn->status != 200 || upd_conn->length <= 0 || upd_conn->length > 0x1000000) {
        upd_fail(); return -1;
    }
    upd_left = upd_conn->length; *size = upd_left;
    diag_printf("[tls] update image: %d bytes\n", upd_left);
    return 0;
}

int upd_read(unsigned char *chunk, int max) {
    int want, got = 0, n;
    if (!upd_conn) return fw_upd_reader(chunk, max);
    want = upd_left < UPD_PIECE ? upd_left : UPD_PIECE;
    if (want > max) want = max;
    while (got < want && (n = conn_read(upd_conn, chunk + got, want - got)) > 0) got += n;
    upd_left -= got;
    if (upd_left == 0) { conn_close(upd_conn); upd_conn = 0; }
    else if (got == 0) upd_fail();
    return got;
}

/* ---- notice of a newer version (tools/FORMAT.md section 83) ----
   A thread of its own asks for the update description now and then and compares the version in it with
   the box's. When the published one is newer, the text in the centre frame of the main menu is replaced.
   Nothing is downloaded or installed here. */
extern int fw_task_create(const char *name, void (*entry)(void *), void *arg, unsigned prio, unsigned stack,
                          int run, void **handle);
#define OWN_VERSION  ((const char *)0x83C6C894 + 9)            /* "LITE_HD2_N.NN": the N.NN */
#define CENTRE_TEXT  (*(const unsigned short *volatile *)0x8699B9C4)   /* string 0x594 of the Portuguese table */
#define WATCH_FIRST  30                        /* seconds after start */
#define WATCH_RETRY  (10 * 60)                 /* after a failed check */
#define WATCH_AGAIN  (6 * 60 * 60)             /* after a good one */
static unsigned short notice[40] STATE = { 0 };
static void *watch_task STATE = 0;
static int watch_started STATE = 0;

static int digit(int c) { return c >= '0' && c <= '9'; }

/* the N.NN that ends the first "version" value of the description; 0 when there is none */
static const char *published(const char *t) {
    const char *e;
    for (; *t; t++) if (!memcmp(t, "\"version\"", 9)) break;
    if (!*t) return 0;
    for (t += 9; *t && *t != '"'; t++) ;
    if (!*t) return 0;
    for (e = ++t; *e && *e != '"'; e++) ;
    if (!*e || e - t < 4) return 0;
    e -= 4;
    return digit(e[0]) && e[1] == '.' && digit(e[2]) && digit(e[3]) ? e : 0;
}

static void show_notice(const char *v) {
    static const unsigned short a[] = { 'N','o','v','a',' ','v','e','r','s',0xe3,'o',' ', 0 },
                                b[] = { ' ','e','m',' ','U','t','i','l','i','t',0xe1,'r','i','o','s', 0 };
    unsigned short *o = notice; const unsigned short *p; int i;
    for (p = a; *p; p++) *o++ = *p;
    for (i = 0; i < 4; i++) *o++ = (unsigned char)v[i];
    for (p = b; *p; p++) *o++ = *p;
    *o = 0;
    CENTRE_TEXT = notice;
}

/* ---- phone remote page (tools/FORMAT.md section 87) ----
 * The firmware's web server (Mongoose, port 80) only has pages when a thumb drive with a WebRemote folder
 * is plugged in. web_hook() is installed as its request callback and answers "/" itself: with the copy of
 * web/remote.html built into this file (gzip), or with a newer copy the watch thread fetched from the same
 * release as fw.json. The callback runs on the server's three worker threads (16 KiB stacks) at once: it
 * only reads `page`, which the watch thread replaces with one pointer store and never frees. */
struct page { int len, gz; const unsigned char *data; };
#include "build/page.h"                        /* static const unsigned char page_gz[] */
static const struct page built_in = { sizeof page_gz, 1, page_gz };
static const struct page *volatile page STATE = &built_in;
#define PAGE_MAX 0x10000
extern int fw_web_handler(void *conn);                         /* the callback this one replaces */
extern int fw_web_send(void *conn, const void *buf, int len);  /* sends in 8 KiB pieces */

int web_hook(void *conn) {
    const char *method = ((const char **)conn)[0], *uri = ((const char **)conn)[1];
    const struct page *p = page;
    char h[224], *o = h, num[12]; int i = 0, n = p->len;
    if (!method || !uri || memcmp(method, "GET", 4) || uri[0] != '/' || uri[1]) return fw_web_handler(conn);
    o = put(o, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-cache\r\n");
    if (p->gz) o = put(o, "Content-Encoding: gzip\r\n");
    o = put(o, "Connection: close\r\nContent-Length: ");
    do num[i++] = (char)('0' + n % 10); while (n /= 10);
    while (i) *o++ = num[--i];
    o = put(o, "\r\n\r\n");
    fw_web_send(conn, h, (int)(o - h));
    fw_web_send(conn, p->data, p->len);
    return 1;
}

/* Fetch remote.html from where fw.json comes from; keep it when it is a page and differs from the one in use. */
static void refresh_page(void) {
    char url[232], *e; unsigned char *b; struct page *np; const struct page *cur = page; int n, st = 0;
    e = put(url, upd_source); *e = 0;
    if (e - url < 8 || memcmp(e - 7, "fw.json", 7)) return;
    *put(e - 7, "remote.html") = 0;
    b = fw_malloc(sizeof *np + PAGE_MAX);
    if (!b) return;
    np = (struct page *)b; b += sizeof *np;
    n = https_get(url, b, PAGE_MAX, &st);
    if (st != 200 || n < 256 || n >= PAGE_MAX || memcmp(b, "<!doctype html>", 15)
        || (!cur->gz && cur->len == n && !memcmp(cur->data, b, n))) { fw_free(np); return; }
    np->len = n; np->gz = 0; np->data = b;
    page = np;                                 /* the old copy may be on its way to a browser: not freed */
    diag_printf("[tls] remote page updated, %d bytes\n", n);
}

static void watch(void *arg) {
    int wait = WATCH_FIRST, n, st; char *body; const char *v;
    (void)arg;
    for (;;) {
        for (; wait > 0; wait -= 10) fw_sleep(10000);
        wait = WATCH_RETRY;
        body = fw_malloc(8192);
        if (!body) continue;
        st = 0; watch_busy = 1;
        n = https_get(upd_source, (unsigned char *)body, 8191, &st);
        watch_busy = 0;
        if (st == 200 && n > 0) {
            body[n] = 0; wait = WATCH_AGAIN;
            v = published(body);
            if (v && memcmp(v, OWN_VERSION, 4) > 0) { show_notice(v); diag_printf("[tls] newer version published: %c%c%c%c\n", v[0], v[1], v[2], v[3]); }
        }
        fw_free(body);
        if (st == 200) refresh_page();
    }
}

/* ---- second infrared remote (tools/FORMAT.md section 88) ----
 * The firmware accepts one remote ID (NEC) and maps the command byte to a key through a table. With
 * `patch_fw.py --remote-import` the driver's ID test calls ir_check(): the original remote goes the old way;
 * a second remote is accepted when its ID and buttons are in the box's settings. They get there from
 * remote.txt in the root of a thumb drive, which is needed once: pressing any button of a remote the box
 * does not know makes a small thread look for the file and save it to flash.
 *
 *   # remote.txt: values are the NEC command bytes in hex
 *   id=9F
 *   up=00
 *   ok=1F
 *   ...       names: see rc_names below
 *
 * Kept in the unused tail of the 256-byte "Formato" settings field (setting 0x30e, saved with group 0x300;
 * patch_fw.py makes the firmware's own writes to that field stop after 15 characters):
 *   'R' 'C' id count, then count pairs {command, key}.
 * The key table (0x100 bytes, written by patch_fw.py) holds the stock table in its first 0x6c bytes; the
 * key of the second remote's button is put in its last byte and that index is returned. */
extern int fw_ir_read(void);                   /* the waiting command (0x100 = none); clears the "waiting" flag */
extern void *fw_fopen(const char *path, const char *mode);
extern int fw_fclose(void *);
extern unsigned fw_fread(void *, unsigned, unsigned, void *);
extern int fw_sys_save(int mode, unsigned id);
#define IR_STOCK_ID  (*(volatile unsigned short *)0x80600998)
#define IR_TABLE     ((volatile unsigned char *)0x882561D0)
#define RC_STORE     ((volatile unsigned char *)(0x80C4392C + 0x10))
#define RC_ROOM      0xF0
#define RC_MAX       ((RC_ROOM - 4) / 2)
#define KEY_POWER    0x0D
static volatile int rc_want STATE = 0;
static int rc_started STATE = 0;
static int rc_first STATE = 0;
static void *rc_handle STATE = 0;

static const struct { const char *name; unsigned char key; } rc_names[] = {
    {"up", 0x0E}, {"down", 0x0F}, {"left", 0x10}, {"right", 0x11}, {"ok", 0x12}, {"return", 0x97}, {"exit", 0x99},
    {"menu", 0x17}, {"power", KEY_POWER}, {"volume_up", 0x15}, {"volume_down", 0x16}, {"mute", 0x14},
    {"channel_up", 0x90}, {"channel_down", 0x91}, {"info", 0x98}, {"epg", 0x9B}, {"play", 0x1C}, {"pause", 0x1D},
    {"stop", 0x1B}, {"rewind", 0x20}, {"fast_forward", 0x1F}, {"previous", 0x22}, {"next", 0x21},
    {"red", 0x23}, {"green", 0x24}, {"yellow", 0x25}, {"blue", 0x26}, {"subtitle", 0x9C}, {"text", 0x9A},
    {"tv_radio", 0x94}, {"record", 0xA2}, {"source", 0xA1},
    {"0", 0}, {"1", 1}, {"2", 2}, {"3", 3}, {"4", 4}, {"5", 5}, {"6", 6}, {"7", 7}, {"8", 8}, {"9", 9},
};

static int rc_blank(int c) { return c == ' ' || c == '\t' || c == '\r'; }

/* "name = value" at p: the value's position, or 0 when the line names something else */
static const char *rc_value(const char *p, const char *name) {
    for (; *name; name++, p++) if (*p != *name) return 0;
    while (rc_blank(*p)) p++;
    if (*p != '=') return 0;
    for (p++; rc_blank(*p); p++) ;
    return p;
}

/* one or two hex digits (an "0x" in front is allowed), nothing but blanks after them; -1 otherwise */
static int rc_hex(const char *p) {
    int v = 0, n = 0, d;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    for (;; p++, n++) {
        d = *p >= '0' && *p <= '9' ? *p - '0' : (*p | 0x20) >= 'a' && (*p | 0x20) <= 'f' ? (*p | 0x20) - 'a' + 10 : -1;
        if (d < 0) break;
        v = v * 16 + d;
    }
    while (rc_blank(*p)) p++;
    return n >= 1 && n <= 2 && (*p == '\n' || !*p) ? v : -1;
}

/* text of remote.txt -> the stored form in out[RC_ROOM]; 0 when the file gives no usable remote */
static int rc_parse(const char *t, unsigned char *out) {
    int n = 0, id = -1, v; unsigned i; const char *p;
    memset(out, 0, RC_ROOM);
    while (*t) {
        while (rc_blank(*t) || *t == '\n') t++;
        if ((p = rc_value(t, "id")) != 0) id = rc_hex(p);
        else for (i = 0; i < sizeof rc_names / sizeof rc_names[0]; i++)
            if ((p = rc_value(t, rc_names[i].name)) != 0) {
                if ((v = rc_hex(p)) >= 0 && n < RC_MAX) { out[4 + 2 * n] = (unsigned char)v; out[5 + 2 * n] = rc_names[i].key; n++; }
                break;
            }
        while (*t && *t != '\n') t++;
    }
    if (id <= 0 || id > 0xFF || n == 0) return 0;
    out[0] = 'R'; out[1] = 'C'; out[2] = (unsigned char)id; out[3] = (unsigned char)n;
    return 1;
}

/* a text file from the root of the thumb drive, NUL-terminated (caller frees); 0 when there is none */
static char *stick_file(const char *name) {
    static const char *const roots[] = { "/udska1/", "/udska0/", "/udskb1/", "/udskb0/" };
    char path[40], *text; void *fp; unsigned i; int n = 0;
    text = fw_malloc(4096);
    if (!text) return 0;
    for (i = 0; i < sizeof roots / sizeof roots[0] && n <= 0; i++) {
        *put(put(path, roots[i]), name) = 0;
        if ((fp = fw_fopen(path, "rb")) != 0) { n = (int)fw_fread(text, 1, 4095, fp); fw_fclose(fp); }
    }
    if (n <= 0) { fw_free(text); return 0; }
    text[n] = 0;
    return text;
}

/* 1 = remote.txt was there */
static int rc_import(void) {
    unsigned char out[RC_ROOM]; char *text = stick_file("remote.txt");
    if (!text) return 0;
    {
        if (!rc_parse(text, out)) diag_printf("[rc] remote.txt: no id or no buttons\n");
        else if (out[2] == IR_STOCK_ID) diag_printf("[rc] remote.txt: that is the original remote's id\n");
        else if (memcmp(out, (const void *)RC_STORE, RC_ROOM)) {
            memcpy((void *)RC_STORE, out, RC_ROOM);
            fw_sys_save(2, 0x300);
            diag_printf("[rc] remote.txt imported: id %02x, %d buttons\n", out[2], out[3]);
        }
    }
    fw_free(text);
    return 1;
}

/* ---- wifi.txt (tools/FORMAT.md section 89) ----
 * ssid=<network name>  and  password=<WPA/WPA2 passphrase> (no password line = open network) in wifi.txt on
 * the thumb drive: the box is switched to Wi-Fi and joins that network, now and after every start. The
 * calls are the ones the firmware's own Wi-Fi page makes for "add manually" + "Auto Conectar" + "Link":
 * the profile goes to the firmware's Wi-Fi store (NVM id 2, written to flash at once), then command 3
 * is given to its Wi-Fi task. Nothing is done when the stored network already is this one, or while no
 * Wi-Fi dongle is plugged in (the cable would be dropped for nothing). */
extern int fw_nvm_read(int id, int off, void *buf, int len);
extern int fw_sys_set(unsigned id, unsigned value);
#define CALL(ret, addr, ...) ((ret (*)(__VA_ARGS__))(addr))
#define NET_TYPE       (*(volatile unsigned char *)0x80C43D9D)   /* setting 0x30a: 0 cable, 1 Wi-Fi */
#define NET_TYPE_OLD   (*(volatile unsigned char *)0x80602E9C)   /* what command 3 takes as the type before the switch */
#define NET_TYPE_GUI1  (*(volatile unsigned char *)0x80602F01)
#define NET_TYPE_GUI2  (*(volatile unsigned char *)0x80602F02)
#define WIFI_DONGLE    (*(volatile unsigned *)0x80605A54)        /* non-zero: a Wi-Fi dongle was recognised */
#define NET_CUR_IF     (*(volatile unsigned *)0x80605F04)        /* 1 = eth1 (Wi-Fi) */
#define NET_ETH1_UP    (*(volatile unsigned *)0x80606BF8)        /* 1 = eth1 has its address */
#define WIFI_KEY       "MAC_MANUAL_ADD"                           /* how the Wi-Fi page names a network added by hand */

static int str_eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }

/* the value of "key=" lines: the rest of the line without blanks at either end */
static void wifi_field(const char *t, const char *key, char *dst, int size) {
    const char *p, *e; int n;
    dst[0] = 0;
    while (*t) {
        while (rc_blank(*t) || *t == '\n') t++;
        if ((p = rc_value(t, key)) != 0) {
            for (e = p; *e && *e != '\n'; e++) ;
            while (e > p && rc_blank(e[-1])) e--;
            n = (int)(e - p); if (n > size - 1) n = size - 1;
            memcpy(dst, p, (size_t)n); dst[n] = 0;
        }
        while (*t && *t != '\n') t++;
    }
}

/* 0 = no wifi.txt, 1 = dealt with, -1 = no dongle (yet): worth another try */
static int wifi_import(void) {
    char ssid[0x22], psk[0x41], cur[0x41]; unsigned char e[0xE0], arr[0x254], ip[0x11], slot = 0, one = 1;
    char *text = stick_file("wifi.txt"); int open, i;
    if (!text) return 0;
    memset(psk, 0, sizeof psk);
    wifi_field(text, "ssid", ssid, sizeof ssid);
    wifi_field(text, "password", psk, sizeof psk);
    fw_free(text);
    open = !psk[0];
    if (!ssid[0] || (!open && strlen(psk) < 8)) { diag_printf("[wifi] wifi.txt: no ssid, or a password under 8 characters\n"); return 1; }
    /* already the stored network? then leave flash and link alone */
    memset(cur, 0, sizeof cur); fw_nvm_read(2, 0x37, cur, 0x21);
    if (str_eq(cur, ssid)) {
        memset(cur, 0, sizeof cur); fw_nvm_read(2, 0xF4, cur, 0x40); fw_nvm_read(2, 0x1B4, &slot, 1);
        if (!memcmp(cur, psk, 0x40) && slot == 1 && NET_TYPE == 1) return 1;
    }
    if (!WIFI_DONGLE) { diag_printf("[wifi] wifi.txt found but no Wi-Fi dongle\n"); return -1; }
    diag_printf("[wifi] wifi.txt: joining %s\n", ssid);

    if (NET_TYPE != 1) {                                   /* what the settings page does for "Rede Wifi" */
        NET_TYPE_OLD = NET_TYPE;
        fw_sys_set(0x30A, 1); fw_sys_save(2, 0x300);
        CALL(int, 0x834723C8, void)();                    /* stop the DHCP client */
        CALL(void, 0x83472D30, int)(1);                   /* stored "active slot" = Wi-Fi */
        CALL(void, 0x83472D0C, unsigned char *)(&one);    /* the same in RAM */
        CALL(void, 0x8827F8CC, int)(10);                  /* network set-up for eth1 */
        NET_TYPE_GUI1 = 1; NET_TYPE_GUI2 = 1;
    }

    /* the profile, as the Wi-Fi page stores a network added by hand with "Auto Conectar" */
    memset(e, 0, sizeof e);
    e[3] = 3; memset(e + 6, 1, 6);
    memcpy(e + 0x0D, WIFI_KEY, sizeof WIFI_KEY);
    memcpy(e + 0x1F, ssid, strlen(ssid) + 1); memcpy(e + 0x41, psk, 0x41);
    e[1] = open ? 0 : 6; e[2] = open ? 1 : 6; e[5] = open ? 0 : 7;
    CALL(void, 0x88125B24, void *)(arr);                  /* the five remembered networks; entry 0 = auto-connect */
    memcpy(arr + 0x22, WIFI_KEY, sizeof WIFI_KEY); memcpy(arr + 0x34, psk, 0x41);
    arr[0x75] = 0; arr[0x76] = 0;
    if (str_eq((char *)arr + 0x77 + 0x22, WIFI_KEY)) arr[0x77] = arr[0x77 + 0x22] = arr[0x77 + 0x34] = 0;
    CALL(void, 0x88125B10, void *)(arr); fw_sys_save(2, 0x300);
    CALL(void, 0x88125AC0, void *)(e);                    /* "added by hand" entry of the list */
    CALL(void, 0x88125AE8, void *)(e);                    /* last linked: the start-up check compares it with entry 0 */
    CALL(int, 0x834746BC, int, const char *)(1, ssid);    /* WIFI_IF_SetSSID */
    CALL(int, 0x83473318, int, int)(1, 0);                /* network type: infrastructure */
    CALL(int, 0x83472F8C, int, int)(1, open ? 0 : 7);     /* auth: open / WPA2-PSK (the Realtek driver reads the AP's own) */
    CALL(int, 0x834736D8, int, int)(1, 0);                /* DHCP */
    CALL(int, 0x88125B60, int, int, int)(1, 0, 0);
    memset(ip, 0, sizeof ip);
    CALL(int, 0x83473614, int, void *)(1, ip);
    CALL(int, 0x88125B60, int, int, const char *)(0, 5, "0.0.0.0");
    CALL(int, 0x88125B60, int, int, int)(0, 6, 0);
    CALL(int, 0x83472E18, int, int)(1, open ? 1 : 6);     /* encryption: none / AES */
    if (open) CALL(int, 0x834731B0, int, const char *)(1, psk);   /* empty WEP key */
    else      CALL(int, 0x83473048, int, const char *)(1, psk);   /* WPA passphrase */

    CALL(void, 0x83472D0C, unsigned char *)(&one);
    fw_sleep(1000);
    CALL(int, 0x80355BCC, int)(3);                        /* Wi-Fi task: switch in and connect */
    for (i = 0; i < 120; i++) {
        fw_sleep(500);
        if (NET_CUR_IF == 1 && NET_ETH1_UP == 1) { diag_printf("[wifi] connected after %d s\n", i / 2); return 1; }
    }
    diag_printf("[wifi] no address after 60 s (name or password wrong, or out of range?)\n");
    return 1;
}

/* One thread for both files. A pass is asked for by ir_check(); the stick may still be mounting and the
   dongle still starting, so it looks for up to half a minute. */
static void rc_task(void *arg) {
    int tries, a, b;
    (void)arg;
    for (;;) {
        if (rc_want) {
            for (tries = 0; tries < 10; tries++) {
                a = rc_import(); b = wifi_import();
                if (b >= 0 && (a || b)) break;
                fw_sleep(3000);
            }
            fw_sleep(2000); rc_want = 0;
        }
        fw_sleep(500);
    }
}

static void rc_ask_import(void) {
    rc_want = 1;
    if (!rc_started) { rc_started = 1; fw_task_create("StickImp", rc_task, 0, 0x14, 0x8000, 1, &rc_handle); }
}

/* Stand-by wake. The box really powers down; a small co-processor then watches the infrared pin. Each time
   stand-by is entered the firmware reloads that co-processor and fills its wake list (six remotes: ID and
   power button) from a table next to the stock key table. Only its first slot is used; the second gets this
   remote's ID and its power button as received (bits reversed). Done at every accepted press, which is
   always before the power key takes effect. (Writing the co-processor's buffer directly, as 3.04/3.05 did,
   is wiped at stand-by entry.) */
#define WAKE_SLOT1_ID   (*(volatile unsigned *)0x83C6D350)
#define WAKE_SLOT1_KEY  (*(volatile unsigned *)0x83C6D35C)
static void rc_wake(const volatile unsigned char *s, int n) {
    int i, b, c, r;
    for (i = 0; i < n; i++) if (s[5 + 2 * i] == KEY_POWER) {
        for (c = s[4 + 2 * i], r = 0, b = 0; b < 8; b++) r |= ((c >> b) & 1) << (7 - b);
        WAKE_SLOT1_ID = s[2]; WAKE_SLOT1_KEY = (unsigned)r;
        return;
    }
}

/* id = the ID byte the chip received (0 = nothing waiting). Returns the table index of the key,
   0x100 for "no key", or a negative number for "not ours" (the driver then leaves the code alone, as before). */
int ir_check(int id) {
    const volatile unsigned char *s = RC_STORE; int cmd, i, n;
    if (id && !rc_first) { rc_first = 1; rc_ask_import(); }      /* first button after the start, any remote */
    if (id == IR_STOCK_ID) return fw_ir_read();
    if (!id) return -1;
    if (s[0] != 'R' || s[1] != 'C' || s[2] != id) { rc_ask_import(); return -1; }
    cmd = fw_ir_read();
    n = s[3] > RC_MAX ? RC_MAX : s[3];
    rc_wake(s, n);
    for (i = 0; i < n; i++) if (s[4 + 2 * i] == cmd) { IR_TABLE[0xFF] = s[5 + 2 * i]; return 0xFF; }
    rc_ask_import();                           /* a button the list does not have: the file may have gained it */
    return 0x100;
}

void upd_watch_start(void) {
    if (watch_started || !is_https(upd_source)) return;
    watch_started = 1;
    fw_task_create("UpdWatch", watch, 0, 0x14, 0x10000, 1, &watch_task);
}
#endif
