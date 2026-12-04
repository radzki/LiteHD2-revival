/* tls.c - HTTPS client that lives in the freed Kartina TV block (tools/FORMAT.md sections 66-71).
 *
 * Built with GCC (-ffixed-s6: the firmware keeps a hardware base in s6) and BearSSL, linked at 0x881CA498.
 * The file starts with a jump table so that callers (inbox/xt.c) use fixed addresses:
 *     +0   int https_get(const char *url, unsigned char *buf, int size, int *status)
 *     +8   update check: replaces `jal http_get` at 0x88287810 of the network update page
 *     +16  update download: replaces the `jal` to the page's download opener at 0x88286d3c
 *     +32  200 bytes: address of the update description (fw.json), written by tools/patch_fw.py;
 *          empty = the page keeps using its plain-HTTP address
 * The server certificate is NOT validated (see tls_profile.h). */
#include <stddef.h>
#include <stdint.h>
#include "tls_profile.h"

#ifndef TLS_HOSTTEST        /* the entry table and the update-page hooks only make sense inside the firmware */
__asm__(".section .text.a_entry,\"ax\",@progbits\n.set noreorder\n"
        ".globl tls_entry\ntls_entry: j https_get\n nop\n"
        " j upd_check\n nop\n"
        " j upd_open\n nop\n"
        " nop\n nop\n"
        ".globl upd_source\nupd_source: .space 200\n"
        /* The page timer calls the opener with a0 = image address, a1 = &size, a2 = retries and ignores the
           result. For an https address the whole image is fetched here; on success we continue at the
           timer's own "slice done" code (0x88286c00), which draws 100 %, opens the confirm dialog and
           returns through the timer's epilogue; it reloads everything it needs from memory. */
        ".globl upd_open\nupd_open:\n"
        " addiu $sp, $sp, -32\n sw $ra, 28($sp)\n sw $a0, 16($sp)\n sw $a1, 20($sp)\n sw $a2, 24($sp)\n"
        " jal upd_download\n nop\n"
        " lw $ra, 28($sp)\n lw $a0, 16($sp)\n lw $a1, 20($sp)\n lw $a2, 24($sp)\n"
        " beqz $v0, 1f\n addiu $sp, $sp, 32\n"
        " addiu $v0, $v0, -1\n beqz $v0, 2f\n nop\n"
        " jr $ra\n nop\n"                               /* 2: failed, page already put back to its list */
        "1: j 0x88217014\n nop\n"                       /* 0: not https, the firmware's own opener */
        "2: j 0x88286c00\n nop\n"                       /* 1: image complete */
        ".set reorder\n.text\n");
extern const char upd_source[200];
#endif

/* firmware routines (addresses in tls.ld) */
extern void *fw_malloc(unsigned);
extern void fw_free(void *);
extern int fw_socket(int, int, int), fw_connect(int, const void *, int), fw_write(int, const void *, int),
           fw_read(int, void *, int), fw_close(int);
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

static int io_trace;                                   /* developer diagnostics: last raw socket results */
static int sock_rd(void *c, unsigned char *b, size_t n) { int r = fw_read(*(int *)c, b, (int)n);
    if (r <= 0) diag_printf("[tls] read(%d) = %d after %d calls\n", (int)n, r, io_trace); io_trace++; return r <= 0 ? -1 : r; }
static int sock_wr(void *c, const unsigned char *b, size_t n) { int r = fw_write(*(int *)c, b, (int)n);
    if (r <= 0) diag_printf("[tls] write(%d) = %d after %d calls\n", (int)n, r, io_trace); io_trace++; return r <= 0 ? -1 : r; }

#ifdef TLS_HOSTTEST
extern unsigned count(void);
#else
static unsigned count(void) { unsigned v; __asm__ volatile("mfc0 %0, $9" : "=r"(v)); return v; }      /* CP0 Count: the only clock-like source at hand */
#endif

static int dial(const char *host) {
    unsigned char sa[0x20]; struct hostent *h = fw_gethostbyname(host); int fd;
    if (!h || !h->h_addr_list || !h->h_addr_list[0]) return -1;
    memset(sa, 0, sizeof sa);
    sa[0] = 0x10; sa[1] = 2; sa[2] = 443 >> 8; sa[3] = 443 & 0xff;          /* BSD sockaddr_in: len, family, port */
    memcpy(sa + 4, h->h_addr_list[0], 4);
    fd = fw_socket(2, 1, 6);
    diag_printf("[tls] %s = %d.%d.%d.%d, socket %d\n", host, sa[4], sa[5], sa[6], sa[7], fd);
    if (fd < 0) return -1;
    if (fw_connect(fd, sa, sizeof sa) < 0) { fw_close(fd); return -1; }
    return fd;
}

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; return o; }

/* one request; returns body length (>= 0), -1 on failure, -2 when *next holds a redirect target */
#define HDR_MAX 12288       /* room for one reply header */
#define URL_MAX 1536        /* GitHub's signed download addresses are several hundred characters long */
static int once(struct tls *t, const char *host, const char *path, unsigned char *buf, int size, int *status, char *next) {
    unsigned seed[8]; char *req = next + URL_MAX, *o; unsigned char *hdr = (unsigned char *)req + URL_MAX + 256;
    int fd, n, got = 0, body = -1, i;
    fd = dial(host);
    if (fd < 0) { diag_printf("[tls] cannot reach %s\n", host); return -1; }
    seed[0] = count(); seed[1] = (unsigned)(size_t)buf; seed[2] = (unsigned)fd; seed[3] = (unsigned)(size_t)&fd;
    for (i = 4; i < 8; i++) { volatile unsigned k = 0; while (k < 997u * (unsigned)i) k++; seed[i] = count() ^ t->iobuf[i * 61]; }
    io_trace = 0;
    tls_setup(t, host, seed, sizeof seed, sock_rd, sock_wr, &fd);
    o = put(req, "GET "); o = put(o, path); o = put(o, " HTTP/1.0\r\nHost: "); o = put(o, host);
    o = put(o, "\r\nUser-Agent: LiteHD2-revival\r\nAccept: */*\r\nConnection: close\r\n\r\n");
    br_sslio_write_all(&t->io, req, (size_t)(o - req)); br_sslio_flush(&t->io);
    /* the header goes to our own memory: GitHub's redirect replies carry several KiB of header lines */
    while (body < 0 && got < HDR_MAX && (n = br_sslio_read(&t->io, hdr + got, (size_t)(HDR_MAX - got))) > 0) {
        got += n;
        for (i = 0; i + 3 < got; i++)
            if (hdr[i] == '\r' && hdr[i + 1] == '\n' && hdr[i + 2] == '\r' && hdr[i + 3] == '\n') { body = i + 4; break; }
    }
    if (body >= 0) {
        *status = got > 12 ? (hdr[9] - '0') * 100 + (hdr[10] - '0') * 10 + (hdr[11] - '0') : 0;
        if (*status / 100 == 3) {
            for (i = 0; i + 10 < body; i++)
                if (hdr[i] == '\n' && (hdr[i + 1] | 0x20) == 'l' && !memcmp(hdr + i + 2, "ocation: ", 9)) {
                    int k = 0; i += 11;
                    while (i < body && hdr[i] != '\r' && k < URL_MAX - 1) next[k++] = (char)hdr[i++];
                    next[k] = 0; fw_close(fd); return -2;
                }
        }
        got -= body;
        if (got > size) got = size;
        memcpy(buf, hdr + body, (size_t)got);
        while (got < size && (n = br_sslio_read(&t->io, buf + got, (size_t)(size - got))) > 0) got += n;
    }
    i = br_ssl_engine_last_error(&t->cc.eng);
    fw_close(fd);
    if (body < 0 || (i != 0 && i != BR_ERR_IO)) { diag_printf("[tls] %s: failed, engine error %d\n", host, i); return -1; }
    return got;
}

/* https_get("https://host/path", buf, size, &status): body into buf, length returned; follows redirects */
int https_get(const char *url, unsigned char *buf, int size, int *status) {
    struct tls *t; char *u, host[128]; int hops, n = -1, st = 0, k;
    t = fw_malloc(sizeof *t + URL_MAX + URL_MAX + 256 + HDR_MAX);   /* context, current address, request text, reply header */
    if (!t) return -1;
    u = (char *)(t + 1);
    for (k = 0; url[k] && k < URL_MAX - 1; k++) u[k] = url[k];
    u[k] = 0;
    for (hops = 0; hops < 5; hops++) {
        const char *p = u;
        if (memcmp(p, "https://", 8)) { n = -1; break; }
        p += 8;
        for (k = 0; *p && *p != '/' && k < 127; k++) host[k] = *p++;
        host[k] = 0;
        n = once(t, host, *p ? p : "/", buf, size, &st, u);
        if (n != -2) break;
        n = -1;
    }
    if (status) *status = st;
    fw_free(t);
    diag_printf("[tls] status %d, %d bytes\n", st, n);
    return n;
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

/* the page's version check: same contract as the firmware's http_get (malloc'd text, length through len) */
char *upd_check(const char *url, int *len) {
    const char *src = upd_source[0] ? upd_source : url;
    char *body; int n, st = 0;
    if (!is_https(src)) return fw_http_get(url, len);
    *len = 0;
    body = fw_malloc(8192);
    if (!body) return 0;
    n = https_get(src, (unsigned char *)body, 8191, &st);
    if (st != 200 || n <= 0) { fw_free(body); return 0; }
    body[n] = 0; *len = n;
    return body;
}

/* 0 = not an https address; 1 = image in the page's buffer; 2 = failed */
int upd_download(const char *url) {
    int n, st = 0;
    if (!is_https(url)) return 0;
    n = https_get(url, UPD_BUFFER, 0x1000000, &st);
    if (st == 200 && n > 0) { UPD_RECEIVED = n; UPD_SIZE = n; return 1; }
    UPD_STATE = 2; fw_popup_close(0x5a, 0xaa); UPD_WAITING = 0;      /* back to the list instead of retrying for ever */
    return 2;
}
#endif
