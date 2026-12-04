/* Entry points and globals of the stock firmware (LITE_HD2_1.80).
   The functions are ordinary externs; link.py resolves them from fw.sym, so
   calls are plain `jal`s and cost no registers.  Sources: tools/FORMAT.md
   sections 16, 38, 45-47. */
typedef unsigned int size_t;

int   diag_printf(const char *fmt, ...);     /* console; silent unless the gate flags are cleared */
int   net_is_up(void);
/* returns the body (heap block, NUL-terminated) and stores its length; NULL and 0 when nothing came back */
char *http_get(const char *url, int *length);

void  *fw_malloc(size_t);
void   fw_free(void *);
void  *fw_memcpy(void *, const void *, size_t);
size_t fw_strlen(const char *);
char  *fw_strstr(const char *, const char *);
int    fw_strncmp(const char *, const char *, size_t);
int    fw_sprintf(char *, const char *, ...);
void  *fw_fopen(const char *path, const char *mode);
int    fw_fclose(void *);
size_t fw_fread(void *, size_t, size_t, void *);
int    orig_ajuste_oncreate(int, int, int, int);
/* settings store: sys_set writes a RAM field (strings: a whole 256-byte field is copied),
   sys_save(2, group) writes the group to flash if it changed */
int    sys_set(unsigned id, unsigned value_or_pointer);
int    sys_save(int mode, unsigned id);

struct cjson;
struct cjson *cjson_parse(const char *text);
void   cjson_delete(struct cjson *);
struct cjson *cjson_get(struct cjson *object, const char *name);
struct cjson *cjson_item(struct cjson *array, int index);
int    open_season_popup(void);
int    pipoca_popup(int kind);               /* 1 = "loading" */
int    pipoca_popup_hide(void);
#define PIPOCA_RECORDS     (*(struct cjson **)0x80603dc4)             /* film/series grid: the records array */
#define PIPOCA_SELECTED    (*(volatile int *)0x80b5a9dc)             /* absolute index of the focused record */
#define PIPOCA_MODE        (*(volatile unsigned char *)0x80603ddc)   /* 2 films, 3 series, 4 live */
#define PIPOCA_STATE       (*(volatile int *)0x80603d8c)             /* films/series page: 7 = category popup */
#define LIVE_CATEGORY_SET  (*(volatile int *)0x80603da4)             /* non-zero while the live view is open */
#define LIVE_CATEGORY_IDX  (*(volatile int *)0x80b5aca0)             /* picked in any category popup; 1-based, 0 = all */
/* text fields of the firmware's settings store used for the provider: 0 format, 1 server, 2 user, 3 password */
#define BOX_SETTING(i)      ((const char *)(0x80c4392c + 0x100 * (i)))
#define SYS_ARG unsigned
#define EVENT_HANDLED 0x200
