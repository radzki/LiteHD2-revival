/* Host-side stand-ins for the firmware functions, to test xt.c on a PC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *http_get(const char *url, int *length);
#define diag_printf printf
#define fw_malloc malloc
#define fw_free free
#define fw_memcpy memcpy
#define fw_strlen strlen
#define fw_strstr strstr
#define fw_strncmp strncmp
#define fw_sprintf sprintf
#define fw_fopen(p, m) ((void *)fopen(getenv("XT_USBFILE") ? getenv("XT_USBFILE") : "/nonexistent", m))
#define fw_fclose(f) fclose((FILE *)(f))
#define fw_fread(b, s, n, f) fread(b, s, n, (FILE *)(f))
extern char t_devsettings[];
#define XT_HOST_DEV t_devsettings
extern unsigned char t_mode; extern int t_catset, t_catidx;
#define PIPOCA_MODE t_mode
#define LIVE_CATEGORY_SET t_catset
#define LIVE_CATEGORY_IDX t_catidx
extern int t_state;
#define PIPOCA_STATE t_state
extern char t_box[4][256];
#define BOX_SETTING(i) (t_box[i])
int sys_set(unsigned id, unsigned long value_or_pointer);
int sys_save(int mode, unsigned id);
#define SYS_ARG unsigned long

static inline int open_season_popup(void) { return 0; }
