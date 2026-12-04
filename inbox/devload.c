/* Developer loader (never part of a public image).

   Wraps the OnCreate handler of the "Ajuste de Sistema" page: every time that
   page is opened, the box fetches a fresh translator build from the developer's
   PC and copies it over the one in memory. Turnaround: seconds instead of a
   20-minute serial load or a firmware update.  See tools/FORMAT.md section 52. */
#include "fw.h"
#include "devconfig.h"            /* DEV_URL (xt.bin) and DEV_SETTINGS_URL (iptv.txt) on the developer PC */

#define TRANSLATOR_BASE 0x8824e918u
#define TRANSLATOR_MAX  (0x88255800u - TRANSLATOR_BASE)       /* this loader sits right after */
#define DEV_SETTINGS_ADDR 0x88255c00u                           /* read by xt.c */

static void sync_caches(unsigned start, unsigned len)
{
    unsigned p;
    for (p = start & ~15u; p < start + len; p += 16)
        __asm__ volatile(".set push\n.set mips32r2\nsynci 0(%0)\n.set pop" : : "r"(p));
    __asm__ volatile("sync");
}

int devload_oncreate(int a, int b, int c, int d)
{
    int r = orig_ajuste_oncreate(a, b, c, d);
    int n = 0;
    unsigned char *body;
    if (!net_is_up()) return r;
    body = (unsigned char *)http_get(DEV_URL, &n);
    if (!body || n < 64 || (n & 3) || (unsigned)n > TRANSLATOR_MAX
        || (body[3] & 0xfc) != 0x08 || body[4] || body[7]) {  /* must start with its jump table: "j x; nop" */
        diag_printf("[dev] no new translator (%d bytes)\n", n);
    } else {
        fw_memcpy((void *)TRANSLATOR_BASE, body, (size_t)n);
        sync_caches(TRANSLATOR_BASE, (unsigned)n);
        diag_printf("[dev] translator replaced: %d bytes, first word %02x%02x%02x%02x\n",
                    n, body[3], body[2], body[1], body[0]);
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
