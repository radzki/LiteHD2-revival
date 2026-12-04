/* Developer loader (never part of a public image).

   Wraps the OnCreate handler of the "Ajuste de Sistema" page: every time that
   page is opened, the box fetches a fresh translator build from the developer's
   PC and copies it over the one in memory. Turnaround: seconds instead of a
   20-minute serial load or a firmware update.  See tools/FORMAT.md section 52. */
#include "fw.h"
#include "devconfig.h"            /* DEV_URL (xt.bin) and DEV_SETTINGS_URL (iptv.txt) on the developer PC */

#define TRANSLATOR_BASE 0x8824e918u
#define TRANSLATOR_MAX  (0x88255c00u - TRANSLATOR_BASE)       /* the developer settings text follows */
#define DEV_SETTINGS_ADDR 0x88255c00u                           /* read by xt.c */

static void sync_caches(unsigned start, unsigned len)
{
    unsigned p;
    for (p = start & ~15u; p < start + len; p += 16)
        __asm__ volatile(".set push\n.set mips32r2\nsynci 0(%0)\n.set pop" : : "r"(p));
    __asm__ volatile("sync");
}

#define TLS_BASE 0x881ca498u                                    /* inbox/tls.c, in the freed Kartina block */
#define TLS_MAX  (0x881dc000u - TLS_BASE)                       /* this loader sits at 0x881dc000 */

/* fetch a code blob that starts with its jump table ("j x; nop") and copy it over the one in memory */
static void refresh(const char *url, unsigned base, unsigned max, const char *what)
{
    int n = 0;
    unsigned char *body = (unsigned char *)http_get(url, &n);
    if (!body || n < 64 || (n & 3) || (unsigned)n > max || (body[3] & 0xfc) != 0x08 || body[4] || body[7]) {
        diag_printf("[dev] no new %s (%d bytes)\n", what, n);
    } else {
        fw_memcpy((void *)base, body, (size_t)n);
        sync_caches(base, (unsigned)n);
        diag_printf("[dev] %s replaced: %d bytes\n", what, n);
    }
    if (body) fw_free(body);
}

int devload_oncreate(int a, int b, int c, int d)
{
    int r = orig_ajuste_oncreate(a, b, c, d);
    int n = 0, st = 0;
    unsigned char *body;
    if (!net_is_up()) return r;
    refresh(DEV_URL, TRANSLATOR_BASE, TRANSLATOR_MAX, "translator");
    refresh(DEV_TLS_URL, TLS_BASE, TLS_MAX, "tls");
    body = fw_malloc(4096);                                     /* HTTPS self-test, result on the console */
    if (body && (*(unsigned *)TLS_BASE >> 26) == 2) {
        n = ((int (*)(const char *, unsigned char *, int, int *))TLS_BASE)(DEV_TLS_TEST_URL, body, 4095, &st);
        if (n >= 0) body[n > 40 ? 40 : n] = 0;
        diag_printf("[dev] https test: status %d, %d bytes: %s\n", st, n, n > 0 ? (char *)body : "");
    }
    if (body) fw_free(body);
    /* optional provider settings for the translator, same format as iptv.txt on the stick */
    n = 0;
    body = (unsigned char *)http_get(DEV_SETTINGS_URL, &n);
    if (body && n > 8 && n < 0x2f0 && body[0] != '<') {
        fw_memcpy((void *)DEV_SETTINGS_ADDR, body, (size_t)n);
        ((char *)DEV_SETTINGS_ADDR)[n] = 0;
        diag_printf("[dev] settings from the PC: %d bytes\n", n);
    } else {
        ((char *)DEV_SETTINGS_ADDR)[0] = 0;
        diag_printf("[dev] no settings from the PC\n");
    }
    if (body) fw_free(body);
    return r;
}
