/* In-box Xtream translator: live TV, films and series lists.

   hook() replaces the firmware's http_get at the call sites of the IPTV code.
   It answers the box's private requests from an Xtream-Codes provider:
     .../api/tv?a=..          -> get_live_streams (optionally one category), converted
     .../api/vod?a=..         -> get_vod_streams / get_series of one category, newest first
     .../api/categories?a=..  -> get_live/vod/series_categories, converted
     http/<id>  http/m<id>.<ext>  http/s<id>.<ext>
                              -> the stream address, no network request
   Everything else goes to the real http_get.  See tools/FORMAT.md section 47.

   Rules: no gp use, no libc of our own, returned bodies are malloc'ed and
   NUL-terminated because the caller frees them. */
#include "fw.h"
#ifdef XT_RELEASE        /* public builds carry no provider: it comes from the box's settings or iptv.txt */
#define XT_SERVER ""
#define XT_USER ""
#define XT_PASS ""
#define XT_LIVE_EXT "m3u8"
#else
#include "config.h"      /* private defaults for tests: XT_SERVER, XT_USER, XT_PASS, XT_LIVE_EXT */
#endif

#define MAX_CATS 200
static int cat_id[3][MAX_CATS];          /* provider category ids as listed: 0 films, 1 series, 2 live */
static int cat_count[3];
static int cat_mode;                     /* mode of the list the category index was last picked for */
#define KIND(mode) ((mode) == 2 ? 0 : (mode) == 3 ? 1 : 2)
#define FILM_LIMIT   500                 /* newest records of a category handed to the box */
#define SERIES_LIMIT 300

/* ---- provider settings ----
   Taken, in this order, from: a text block left in memory by the developer
   loader; the file iptv.txt in the root of a USB stick, which is also copied
   into the box's own settings (so the stick is only needed once); the box's
   settings page ("IPTV" under Configuracao de Ethernet, stored by the
   firmware, see FORMAT.md sections 54 and 58); the compiled-in defaults.
   File lines: server=http://host:port  username=..  password=..  ext=m3u8|ts */
struct settings { char server[128], user[64], pass[64], ext[8]; };
static struct settings cfg;
#ifdef XT_HOST_DEV
#define DEV_SETTINGS XT_HOST_DEV
#else
#define DEV_SETTINGS ((const char *)0x88255c00)       /* NUL-terminated text, first byte 0 = none */
#endif

static void load_settings(void);
static char *list_live(int *len);
static char *list_categories(int *len);
static char *list_vod(int *len);
static char *stream_address(const char *id, int *len);

char *answer(const char *url, int *len);
static char *fail(int *len);
void season_list(void);
int season_reply(char *buf, int size);

/* Entry points: a table of jumps at the very start, so their addresses never
   change (base, +8, +16).  The developer loader swaps this code under call
   sites that are already patched, and tools/patch_fw.py checks the map.
     hook(url, &len)                      replaces the firmware's fetch helper
     season_popup()                       replaces the call that opens the season popup
     season_fetch(url, buf, size, retries) replaces the season request */
#ifndef XT_HOST_DEV
__asm__(".section .text.a_entry,\"ax\",@progbits\n"
        ".set noreorder\n"
        ".globl hook\n.ent hook\nhook: j answer\n nop\n.end hook\n"
        ".globl season_popup\n.ent season_popup\nseason_popup: j season_popup_c\n nop\n.end season_popup\n"
        ".globl season_fetch\n.ent season_fetch\nseason_fetch: j season_fetch_c\n nop\n.end season_fetch\n"
        ".set reorder\n.text\n");
#else
char *hook(const char *url, int *len) { return answer(url, len); }
int season_fetch_c(const char *url, char *buf, int size, int retries);
int season_fetch(const char *url, char *buf, int size, int retries) { return season_fetch_c(url, buf, size, retries); }
#endif
int season_popup_c(void) { season_list(); return open_season_popup(); }
int season_fetch_c(const char *url, char *buf, int size, int retries) { (void)url; (void)retries; return season_reply(buf, size); }

/* The HTTPS client (inbox/tls.c, entry +232) starts its own check for a newer version; it does so once.
   Images built without the client have `break` words there, hence the look at the instruction. */
#define TLS_WATCH 0x881CA580
static __attribute__((noinline)) void start_update_watch(void)
{
#ifndef XT_HOST_DEV
    if ((*(volatile unsigned *)TLS_WATCH >> 26) == 2) ((void (*)(void))TLS_WATCH)();
#endif
}

__attribute__((noinline)) char *answer(const char *url, int *len)
{
    start_update_watch();
    load_settings();
    if (!cfg.server[0]) {                             /* nothing configured: ask nobody */
        if (fw_strstr(url, "/api/") || !fw_strncmp(url, "http/", 5)) return fail(len);
        return http_get(url, len);
    }
    if (fw_strstr(url, "/api/tv?a="))
        return list_live(len);
    if (fw_strstr(url, "/api/vod?a=") && (PIPOCA_MODE == 2 || PIPOCA_MODE == 3))
        return list_vod(len);
    if (fw_strstr(url, "/api/categories?a="))
        return list_categories(len);
    if (!fw_strncmp(url, "http/", 5))                /* our marker "xtrm:/<id>" after the box's "http"+url[5:] */
        return stream_address(url + 5, len);
    return http_get(url, len);
}

static __attribute__((noinline)) void set_field(char *dst, int size, const char *src)
{
    int n = 0;
    while (*src && *src != '\r' && *src != '\n' && n < size - 1) dst[n++] = *src++;
    while (n && (dst[n - 1] == ' ' || dst[n - 1] == '/')) n--;       /* no trailing blanks or slash */
    dst[n] = 0;
}

static __attribute__((noinline)) void take(const char *line, const char *key, char *dst, int size)
{
    size_t n = fw_strlen(key);
    if (!fw_strncmp(line, key, n)) set_field(dst, size, line + n);
}

static __attribute__((noinline)) void parse_settings(const char *t)
{
    /* a table and a loop on purpose: fewer live registers (see the note on s6 below) */
    static const struct { const char *key; char *dst; int size; } fields[] = {
        {"server=", cfg.server, sizeof cfg.server}, {"username=", cfg.user, sizeof cfg.user},
        {"password=", cfg.pass, sizeof cfg.pass}, {"ext=", cfg.ext, sizeof cfg.ext},
    };
    while (*t) {
        unsigned i;
        while (*t == ' ' || *t == '\r' || *t == '\n' || *t == '\t') t++;
        for (i = 0; i < sizeof fields / sizeof fields[0]; i++)
            take(t, fields[i].key, fields[i].dst, fields[i].size);
        while (*t && *t != '\n') t++;
    }
}

static __attribute__((noinline)) int read_usb_file(char *buf, int size)
{
    static const char *const paths[] = {"/udska1/iptv.txt", "/udska0/iptv.txt", "/udskb1/iptv.txt", "/udskb0/iptv.txt"};
    unsigned i;
    for (i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        void *fp = fw_fopen(paths[i], "rb");
        if (fp) {
            int n = (int)fw_fread(buf, 1, (size_t)size - 1, fp);
            fw_fclose(fp);
            if (n > 0) { buf[n] = 0; return 1; }
        }
    }
    return 0;
}

/* The settings typed on the box. The firmware keeps four 256-byte text fields
   (once its network-proxy settings): 0 format, 1 server, 2 user, 3 password.
   A full field has no terminating NUL; set_field() never reads past its limit. */
static __attribute__((noinline)) int box_settings(void)
{
    const char *server = BOX_SETTING(1), *format = BOX_SETTING(0);
    if (!server[0] || !fw_strncmp(server, "192.168.0.151", 13))        /* empty or the stock default */
        return 0;
    if (fw_strncmp(server, "http://", 7)) {                            /* "host:port" typed without the scheme */
        fw_memcpy(cfg.server, "http://", 7);
        set_field(cfg.server + 7, (int)sizeof cfg.server - 7, server);
    } else
        set_field(cfg.server, sizeof cfg.server, server);
    set_field(cfg.user, sizeof cfg.user, BOX_SETTING(2));
    set_field(cfg.pass, sizeof cfg.pass, BOX_SETTING(3));
    if (!fw_strncmp(format, "ts", 3) || !fw_strncmp(format, "m3u8", 5))
        set_field(cfg.ext, sizeof cfg.ext, format);
    return 1;
}

/* ---- iptv.txt as an import: keep what the file said in the box's settings ---- */
static __attribute__((noinline)) int differs(int field, const char *value)
{
    return fw_strncmp(BOX_SETTING(field), value, 255) != 0;
}

static __attribute__((noinline)) void store(unsigned id, const char *value)
{
    char buf[256];                       /* the firmware copies a whole 256-byte field */
    int i = 0;
    for (; value[i] && i < 255; i++) buf[i] = value[i];
    for (; i < 256; i++) buf[i] = 0;
    sys_set(id, (SYS_ARG)buf);
}

static __attribute__((noinline)) void import_settings(void)
{
    if (!cfg.server[0]) return;
    if (!differs(1, cfg.server) && !differs(2, cfg.user) && !differs(3, cfg.pass) && !differs(0, cfg.ext))
        return;                          /* already there: do not wear the flash */
    store(0x30f, cfg.server);
    store(0x311, cfg.user);
    store(0x312, cfg.pass);
    store(0x30e, cfg.ext);
    sys_save(2, 0x300);
    diag_printf("[xt] provider settings imported from iptv.txt\n");
}

__attribute__((noinline)) static void load_settings(void)
{
    char text[600];
    set_field(cfg.server, sizeof cfg.server, XT_SERVER);
    set_field(cfg.user, sizeof cfg.user, XT_USER);
    set_field(cfg.pass, sizeof cfg.pass, XT_PASS);
    set_field(cfg.ext, sizeof cfg.ext, XT_LIVE_EXT);
    if (DEV_SETTINGS[0] == 's' || DEV_SETTINGS[0] == 'u' || DEV_SETTINGS[0] == 'p' || DEV_SETTINGS[0] == 'e' || DEV_SETTINGS[0] == '#')
        parse_settings(DEV_SETTINGS);
    else if (read_usb_file(text, sizeof text)) {
        parse_settings(text);
        import_settings();
    } else
        box_settings();
}

/* ---- tiny JSON walker: calls emit() for the objects of the top-level array ---- */
#define NK 6
struct val { const char *s, *e; };       /* a string's body s..e, or a bare value at s with e = 0 */
struct item { struct val v[NK]; };       /* values of the wanted keys; [0] and [1] are required */
typedef char *(*emit_fn)(char *out, const struct item *it);

static const char *skip_string(const char *p)        /* p at the opening quote; returns the closing quote (or the end) */
{
    for (p++; *p && *p != '"'; p++)
        if (*p == '\\' && p[1]) p++;
    return p;
}

static int key_is(const char *k, const char *kend, const char *name)
{
    size_t n = fw_strlen(name);
    return (size_t)(kend - k) == n && !fw_strncmp(k, name, n);
}

/* The walker keeps its state in memory and is split into small functions on
   purpose: the firmware reserves register s6 (hardware base address, used by
   interrupt handlers), clang cannot be told to leave it alone, so no function
   here may need that many registers. build.sh refuses objects that use it. */
struct walker {
    const char *p;
    int depth;
    struct item it;
    const char *const *keys;
    int nkeys;
    emit_fn emit;                        /* 0 = only count */
    char *out;
    int index, first;                    /* objects seen; objects before `first` are not emitted */
    char **ends;                         /* if set: where each emitted record ended */
};

static __attribute__((noinline)) int take_value(struct walker *w, int i, const char *v)
{
    if (*v == '"') {
        const char *e = skip_string(v);
        if (!*e) return 0;
        w->it.v[i].s = v + 1; w->it.v[i].e = e;
        w->p = e + 1;
    } else {
        w->it.v[i].s = v; w->it.v[i].e = 0;
    }
    return 1;
}

static __attribute__((noinline)) int which_key(const struct walker *w, const char *k, const char *kend)
{
    int i;
    for (i = 0; i < w->nkeys; i++)
        if (key_is(k, kend, w->keys[i])) return i;
    return -1;
}

static __attribute__((noinline)) int on_string(struct walker *w)      /* w->p at an opening quote; 0 = input ended */
{
    const char *k = w->p + 1, *kend = skip_string(w->p), *v = kend;
    int i;
    if (!*kend) return 0;
    for (v++; *v == ' ' || *v == '\t' || *v == '\n' || *v == '\r'; v++) ;
    if (*v != ':' || w->depth != 2) { w->p = kend + 1; return 1; }
    for (v++; *v == ' '; v++) ;
    w->p = v;                                        /* by default the value is walked normally */
    i = which_key(w, k, kend);
    return i < 0 ? 1 : take_value(w, i, v);
}

static __attribute__((noinline)) void on_close(struct walker *w)
{
    if (!w->it.v[0].s || !w->it.v[1].s) return;
    if (w->emit && w->index >= w->first) {
        w->out = w->emit(w->out, &w->it);
        if (w->ends) w->ends[w->index - w->first] = w->out;
    }
    w->index++;
}

static __attribute__((noinline)) void on_bracket(struct walker *w, char c)
{
    if (c == '{' || c == '[') {
        w->depth++;
        if (c == '{' && w->depth == 2) { int i; for (i = 0; i < NK; i++) w->it.v[i].s = 0; }
    } else {
        if (c == '}' && w->depth == 2) on_close(w);
        w->depth--;
    }
}

/* returns the number of complete objects seen */
static __attribute__((noinline)) int walk(const char *p, const char *const *keys, int nkeys,
                                          emit_fn emit, char **out, int first, char **ends)
{
    struct walker w;
    int i;
    w.p = p; w.depth = 0; w.keys = keys; w.nkeys = nkeys; w.emit = emit;
    w.out = out ? *out : 0; w.index = 0; w.first = first; w.ends = ends;
    for (i = 0; i < NK; i++) w.it.v[i].s = 0;
    while (*w.p) {
        char c = *w.p;
        if (c == '"') { if (!on_string(&w)) break; continue; }
        if (c == '{' || c == '[' || c == '}' || c == ']') on_bracket(&w, c);
        w.p++;
    }
    if (out) *out = w.out;
    return w.index;
}

static int number(const char *p)
{
    int n = 0;
    while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
    return n;
}

static __attribute__((noinline)) char *put(char *out, const char *s) { while (*s) *out++ = *s++; return out; }

static char *put_digits(char *out, const char *p)
{
    while (*p >= '0' && *p <= '9') *out++ = *p++;
    return out;
}

/* Latin-1 letters 0xC0..0xFF without their accents (the box's list font is ASCII) */
static const char FOLD[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

static int hex4(const char *s)
{
    int i, v = 0;
    for (i = 0; i < 4; i++) {
        int c = (unsigned char)s[i];
        if (c >= '0' && c <= '9') c -= '0';
        else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') c = (c | 0x20) - 'a' + 10;
        else return -1;
        v = v * 16 + c;
    }
    return v;
}

/* copy a JSON string body as plain ASCII, at most max characters: accented
   Latin letters lose the accent, everything else outside ASCII is dropped,
   and no quote or backslash survives (the box prints these values again) */
static __attribute__((noinline)) char *copy_text(char *out, const char *s, const char *end, int max)
{
    int n = 0;
    while (s < end && n < max) {
        int c = (unsigned char)*s++;
        if (c == '\\' && s < end) {
            c = (unsigned char)*s++;
            if (c == 'u') {
                c = (end - s >= 4) ? hex4(s) : -1;
                s += (end - s >= 4) ? 4 : end - s;
            } else if (c == 'n' || c == 't' || c == 'r') c = ' ';
        } else if (c == 0xc3 && s < end) {           /* UTF-8, U+00C0..U+00FF */
            c = 0xc0 + ((unsigned char)*s++ & 0x3f);
        }
        if (c >= 0xc0 && c <= 0xff) c = FOLD[c - 0xc0];
        if (c == '"') c = '\'';
        if (c == '\\') c = ' ';
        if (c < 0x20 || c >= 0x7f) continue;
        if (c == ' ' && (!n || out[-1] == ' ')) continue;   /* no leading or doubled blanks */
        *out++ = (char)c; n++;
    }
    while (n && out[-1] == ' ') { out--; n--; }
    if (!n) *out++ = '?';
    return out;
}

static char *api_url(char *buf, const char *action, int category)
{
    int n = fw_sprintf(buf, "%s/player_api.php?username=%s&password=%s&action=%s",
                       cfg.server, cfg.user, cfg.pass, action);
    if (category > 0) fw_sprintf(buf + n, "&category_id=%d", category);
    return buf;
}

static char *finish(char *out_start, char *out, const char *tail, int *len)
{
    while (*tail) *out++ = *tail++;
    *out = 0;
    *len = (int)(out - out_start);
    return out_start;
}

static char *fail(int *len) { *len = 0; return 0; }

static char *fetch(const char *action, int category, int *n)
{
    char url[400];
    char *in;
    *n = 0;
    in = http_get(api_url(url, action, category), n);
    if (in && *n <= 2) { fw_free(in); in = 0; }
    return in;
}

/* ---- channel list ---- */
static const char *const LIVE_KEYS[] = { "stream_id", "name" };

static char *emit_channel(char *out, const struct item *it)
{
    if (!it->v[1].e) return out;
    out = put(out, "{\"name\":\"");
    out = copy_text(out, it->v[1].s, it->v[1].e, 60);
    out = put(out, "\",\"content\":[{\"url\":\"xtrm:/");
    out = put_digits(out, it->v[0].s);
    return put(out, "\",\"quality\":\"HD\"}]},");
}

__attribute__((noinline)) static char *list_live(int *len)
{
    int n = 0, category = 0;
    char *in, *out, *o;
    if (cat_mode == 4 && LIVE_CATEGORY_SET && LIVE_CATEGORY_IDX > 0 && LIVE_CATEGORY_IDX <= cat_count[2])
        category = cat_id[2][LIVE_CATEGORY_IDX - 1];
    in = fetch("get_live_streams", category, &n);
    if (!in) return fail(len);
    /* every converted record is shorter than its source record */
    out = fw_malloc((size_t)n + 64);
    if (!out) { fw_free(in); return fail(len); }
    o = put(out, "{\"programs\":[");
    walk(in, LIVE_KEYS, 2, emit_channel, &o, 0, 0);
    fw_free(in);
    if (o[-1] != ',') { fw_free(out); return fail(len); }     /* nothing converted */
    o--;                                                       /* drop the last comma */
    return finish(out, o, "]}", len);
}

/* ---- categories ---- */
static const char *const CAT_KEYS[] = { "category_id", "category_name" };
static int cat_kind;                     /* table being filled */
static const char *cat_key;

static char *emit_category(char *out, const struct item *it)
{
    const char *s = it->v[1].s, *e = it->v[1].e, *q;
    if (!e || cat_count[cat_kind] >= MAX_CATS) return out;
    cat_id[cat_kind][cat_count[cat_kind]++] = number(it->v[0].s);
    out = put(out, "{\"");
    out = put(out, cat_key);
    out = put(out, "\":\"");
    for (q = s; q + 2 < e; q++)                       /* "Canais | Esportes" -> "Esportes" */
        if (q[0] == ' ' && q[1] == '|' && q[2] == ' ') { s = q + 3; break; }
    out = copy_text(out, s, e, 31);
    return put(out, "\"},");
}

/* fills the id table of one kind; with want_text also returns the list for the box */
__attribute__((noinline)) static char *categories(int mode, int want_text, int *len)
{
    static const char *const ACTION[] = { "get_vod_categories", "get_series_categories", "get_live_categories" };
    char head[48];
    int n = 0, hl;
    char *in, *out, *o, *body;
    cat_kind = KIND(mode);
    cat_key = mode == 4 ? "category" : "categories";   /* as the firmware reads them */
    in = fetch(ACTION[cat_kind], 0, &n);
    if (!in) return fail(len);
    out = fw_malloc((size_t)n + 96);
    if (!out) { fw_free(in); return fail(len); }
    body = out + 48;                                  /* room in front for {"total":"N","categories":[ */
    o = body;
    cat_count[cat_kind] = 0;
    walk(in, CAT_KEYS, 2, emit_category, &o, 0, 0);
    fw_free(in);
    if (!cat_count[cat_kind] || !want_text) { fw_free(out); return fail(len); }
    o--;
    hl = fw_sprintf(head, "{\"total\":\"%d\",\"categories\":[", cat_count[cat_kind]);
    fw_memcpy(body - hl, head, (size_t)hl);
    o = finish(body - hl, o, "]}", len);
    /* the caller frees the pointer it gets, so the text must start at the block start */
    if (o != out) { int i; for (i = 0; i <= *len; i++) out[i] = o[i]; }
    return out;
}

static char *list_categories(int *len)
{
    cat_mode = PIPOCA_MODE;
    return categories(PIPOCA_MODE, 1, len);
}

/* ---- films and series ---- */
static const char *const FILM_KEYS[]   = { "stream_id", "name", "stream_icon", "rating", "container_extension" };
static const char *const SERIES_KEYS[] = { "series_id", "name", "cover", "rating", "plot", "genre" };

/* "7.5" or 7.5 -> "75" (the box wants 0..100) */
static char *put_star(char *out, const struct val *v)
{
    int n = 0;
    const char *p = v->s;
    if (p) {
        n = number(p) * 10;
        while (*p >= '0' && *p <= '9') p++;
        if (*p == '.' && p[1] >= '0' && p[1] <= '9') n += p[1] - '0';
        if (n > 100) n = 100;
    }
    return out + fw_sprintf(out, "%d", n);
}

/* The box asks for "http" + text[5:], so the address is written with "https"
   in front whatever it really is, and it is fetched over plain HTTP.  TMDB
   posters are asked in their small size.  Anything odd gives an address that
   fails at once, and the box then draws its placeholder. */
static __attribute__((noinline)) char *poster_rest(char *out, const char *s, const char *e)   /* 0 = odd address */
{
    while (s < e) {
        char c = *s++;
        if (c == '\\' && s < e && *s == '/') continue;              /* JSON's "\/" */
        if (c <= ' ' || c >= 0x7f || c == '"' || c == '\\') return 0;
        *out++ = c;
    }
    return out;
}

/* .../t/p/<size>/name -> .../t/p/w154/name, in place (start..end, room for 8 more) */
static __attribute__((noinline)) char *small_poster(char *start, char *end)
{
    char *p, *q;
    *end = 0;
    p = fw_strstr(start, "/t/p/");
    if (!p) return end;
    p += 5;
    for (q = p; *q && *q != '/'; q++) ;
    if (!*q) return end;
    if (q - p != 4) {                                 /* move the rest so that 4 characters fit */
        char *d = p + 4;
        int n = (int)(end - q), i;
        if (d < q) for (i = 0; i < n; i++) d[i] = q[i];
        else for (i = n - 1; i >= 0; i--) d[i] = q[i];
        end = d + n;
    }
    fw_memcpy(p, "w154", 4);
    return end;
}

static __attribute__((noinline)) char *put_poster(char *out, const struct val *v)
{
    const char *s = v->s, *e = v->e;
    char *o = 0;
    if (s && e && e - s >= 12 && e - s <= 300 && !fw_strncmp(s, "http", 4)) {
        s += 4;
        if (*s == 's') s++;
        if (*s == ':') { fw_memcpy(out, "https", 5); o = poster_rest(out + 5, s, e); }
        if (o) o = small_poster(out, o);
    }
    return o ? o : put(out, "https://127.0.0.1/x");
}

static char *put_ext(char *out, const struct val *v)
{
    const char *s = v->s;
    int n = 0;
    if (s && v->e)
        for (; s < v->e && n < 5; s++) {
            char c = *s;
            if (!((c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z'))) break;
            *out++ = c; n++;
        }
    return n ? out : put(out, "mp4");
}

#define FILM_RECORD 760                  /* upper bounds of one converted record */
static char *emit_film(char *out, const struct item *it)
{
    if (!it->v[1].e) return out;
    out = put(out, "{\"vodid\":\"");
    out = put_digits(out, it->v[0].s);
    out = put(out, "\",\"title\":\"");
    out = copy_text(out, it->v[1].s, it->v[1].e, 63);
    out = put(out, "\",\"director\":\"-\",\"overview\":\"");
    out = copy_text(out, it->v[1].s, it->v[1].e, 63);
    out = put(out, "\",\"star\":\"");
    out = put_star(out, &it->v[3]);
    out = put(out, "\",\"frontendcolored\":\"");
    out = put_poster(out, &it->v[2]);
    out = put(out, "\",\"audios\":[],\"content\":[{\"quality\":\"HD\",\"url\":\"xtrm:/m");
    out = put_digits(out, it->v[0].s);
    *out++ = '.';
    out = put_ext(out, &it->v[4]);
    return put(out, "\"}]},");
}

#define SERIES_RECORD 1200
static char *emit_series(char *out, const struct item *it)
{
    const char *p = it->v[0].s;
    int digits = 0;
    while (p[digits] >= '0' && p[digits] <= '9') digits++;
    if (!it->v[1].e || !digits || digits > 7) return out;     /* the box keeps the id in 8 bytes */
    out = put(out, "{\"serialid\":\"");
    out = put_digits(out, p);
    out = put(out, "\",\"title\":\"");
    out = copy_text(out, it->v[1].s, it->v[1].e, 63);
    out = put(out, "\",\"director\":\"");
    if (it->v[5].s && it->v[5].e > it->v[5].s) out = copy_text(out, it->v[5].s, it->v[5].e, 63); else *out++ = '-';
    out = put(out, "\",\"overview\":\"");
    if (it->v[4].s && it->v[4].e > it->v[4].s) out = copy_text(out, it->v[4].s, it->v[4].e, 500);
    else out = copy_text(out, it->v[1].s, it->v[1].e, 63);
    out = put(out, "\",\"star\":\"");
    out = put_star(out, &it->v[3]);
    out = put(out, "\",\"frontendcolored\":\"");
    out = put_poster(out, &it->v[2]);
    return put(out, "\",\"seasons\":[{\"season\":\"1\"}]},");
}

/* the records in tmp (record i ends at ends[i]) in reverse order, as the box's reply */
static __attribute__((noinline)) char *reversed(const char *tmp, char **ends, int take, int *len)
{
    char *out = fw_malloc((size_t)(ends[take - 1] - tmp) + 64), *w;
    int i;
    if (!out) return fail(len);
    w = out + fw_sprintf(out, "{\"totalRecords\":\"%d\",\"records\":[", take);
    for (i = take - 1; i >= 0; i--) {
        const char *from = i ? ends[i - 1] : tmp;
        fw_memcpy(w, from, (size_t)(ends[i] - from));
        w += ends[i] - from;
    }
    if (w[-1] != ',') { fw_free(out); return fail(len); }
    return finish(out, w - 1, "]}", len);
}

struct list { const char *const *keys; int nkeys; emit_fn emit; int limit, record; };

/* the last `limit` objects of the list, newest (= last) first */
__attribute__((noinline)) static char *newest(const char *in, const struct list *l, int *len)
{
    int count = walk(in, l->keys, l->nkeys, 0, 0, 0, 0), take = count < l->limit ? count : l->limit;
    char *tmp, *o, *out = 0, **ends;
    *len = 0;
    if (!take) return 0;
    tmp = fw_malloc((size_t)take * (size_t)l->record + 16);
    ends = fw_malloc((size_t)take * sizeof *ends);
    if (tmp && ends) {
        o = tmp;
        walk(in, l->keys, l->nkeys, l->emit, &o, count - take, ends);
        out = reversed(tmp, ends, take, len);
    }
    if (tmp) fw_free(tmp);
    if (ends) fw_free(ends);
    return out;
}

static const struct list FILMS  = { FILM_KEYS, 5, emit_film, FILM_LIMIT, FILM_RECORD };
static const struct list SERIES = { SERIES_KEYS, 6, emit_series, SERIES_LIMIT, SERIES_RECORD };

/* One category at a time: the whole catalogue is far too big for the box.
   "All" (which is what the box asks when a tile is opened) is the provider's
   first category. */
__attribute__((noinline)) static char *list_vod(int *len)
{
    int mode = PIPOCA_MODE, kind = KIND(mode), n = 0, idx = 0, category;
    char *in, *out;
    if (PIPOCA_STATE == 7 && cat_mode == mode) idx = LIVE_CATEGORY_IDX;
    cat_mode = mode;
    if (!cat_count[kind]) { int l; categories(mode, 0, &l); }
    if (!cat_count[kind]) return fail(len);
    category = cat_id[kind][idx > 0 && idx <= cat_count[kind] ? idx - 1 : 0];
    in = fetch(mode == 2 ? "get_vod_streams" : "get_series", category, &n);
    if (!in) return fail(len);
    out = newest(in, mode == 2 ? &FILMS : &SERIES, len);
    fw_free(in);
    return out;
}

/* ---- stream address ---- */
__attribute__((noinline)) static char *stream_address(const char *id, int *len)
{
    char *out = fw_malloc(480), *o;
    if (!out) return fail(len);
    if (*id == 'm' || *id == 's') {                   /* film or episode: <id>.<ext> follows */
        const char *p = id + 1;
        int n = 0;
        o = out + fw_sprintf(out, "{\"url\":\"%s/%s/%s/%s/", cfg.server, *id == 'm' ? "movie" : "series", cfg.user, cfg.pass);
        for (; n < 20 && ((*p >= '0' && *p <= '9') || *p == '.' || ((*p | 0x20) >= 'a' && (*p | 0x20) <= 'z')); n++) *o++ = *p++;
        return finish(out, o, "\"}", len);
    }
    *len = fw_sprintf(out, "{\"url\":\"%s/live/%s/%s/%d.%s\"}", cfg.server, cfg.user, cfg.pass, number(id), cfg.ext);
    return out;
}

/* ---- seasons and episodes ----
   The series list does not say which seasons a series has, so they are asked
   (get_series_info) when OK is pressed on a series, before the box opens its
   season popup.  The box takes at most 30 episodes per popup entry, so longer
   seasons are offered in parts: "2 (1-30)", "2 (31-60)". */
struct episode { int id; short season, num; char ext[6]; };
struct part { short season, parts; int first, count; };      /* episodes[first .. first+count) */
#define MAX_EPISODES 4000
#define MAX_PARTS 48
#define PART 30
static struct episode *episodes;
static int episode_count;
static struct part part[MAX_PARTS];
static int part_count;
static int series_id;

struct escan { const char *p; int depth, season, index; struct episode cur; };

static __attribute__((noinline)) void episode_key(struct escan *e, const char *k, const char *kend, const char *v)
{
    const char *n = *v == '"' ? v + 1 : v;
    if (key_is(k, kend, "id")) e->cur.id = number(n);
    else if (key_is(k, kend, "episode_num")) e->cur.num = (short)number(n);
    else if (key_is(k, kend, "season")) { if (!e->cur.season) e->cur.season = (short)number(n); }
    else if (key_is(k, kend, "container_extension") && *v == '"') {
        int i = 0;
        for (; i < 5 && ((n[i] >= '0' && n[i] <= '9') || ((n[i] | 0x20) >= 'a' && (n[i] | 0x20) <= 'z')); i++) e->cur.ext[i] = n[i];
        e->cur.ext[i] = 0;
    }
}

static __attribute__((noinline)) int episode_string(struct escan *e)        /* e->p at an opening quote; 0 = input ended */
{
    const char *k = e->p + 1, *kend = skip_string(e->p), *v = kend;
    if (!*kend) return 0;
    for (v++; *v == ' ' || *v == '\t' || *v == '\n' || *v == '\r'; v++) ;
    e->p = kend + 1;
    if (*v != ':') return 1;
    for (v++; *v == ' '; v++) ;
    if (e->depth == 1) { e->season = number(k); e->index = 0; }             /* "2":[ ... ] */
    else if (e->depth == 3) episode_key(e, k, kend, v);
    return 1;
}

static __attribute__((noinline)) void episode_bracket(struct escan *e, char c)
{
    if (c == '{' || c == '[') {
        e->depth++;
        if (c == '[' && e->depth == 2 && !e->season) e->index = 0;         /* list-of-lists form */
        if (c == '{' && e->depth == 3) { e->cur.id = 0; e->cur.num = 0; e->cur.season = (short)e->season; e->cur.ext[0] = 0; }
        return;
    }
    if (c == '}' && e->depth == 3 && e->cur.id > 0 && episode_count < MAX_EPISODES) {
        e->index++;
        if (e->cur.num <= 0) e->cur.num = (short)e->index;
        if (e->cur.season <= 0) e->cur.season = 1;
        if (!e->cur.ext[0]) fw_memcpy(e->cur.ext, "mp4", 4);
        episodes[episode_count++] = e->cur;
    }
    e->depth--;
}

/* p just after "episodes": */
static __attribute__((noinline)) void scan_episodes(const char *p)
{
    struct escan e;
    e.p = p; e.depth = 0; e.season = 0; e.index = 0;
    while (*e.p) {
        char c = *e.p;
        if (c == '"') { if (!episode_string(&e)) break; continue; }
        if (c == '{' || c == '[' || c == '}' || c == ']') {
            episode_bracket(&e, c);
            if (e.depth <= 0) break;
        }
        e.p++;
    }
}

static __attribute__((noinline)) void make_parts(void)
{
    int i = 0;
    part_count = 0;
    while (i < episode_count && part_count < MAX_PARTS) {
        int j = i, n, parts, k;
        while (j < episode_count && episodes[j].season == episodes[i].season) j++;
        n = j - i;
        parts = (n + PART - 1) / PART;
        for (k = 0; k < parts && part_count < MAX_PARTS; k++) {
            struct part *p = &part[part_count++];
            p->season = episodes[i].season; p->parts = (short)parts;
            p->first = i + k * PART;
            p->count = n - k * PART < PART ? n - k * PART : PART;
        }
        i = j;
    }
}

static __attribute__((noinline)) char *part_label(char *out, const struct part *p)
{
    int from = p->first, i = from;
    if (p->parts < 2) return out + fw_sprintf(out, "%d", p->season);
    while (i > 0 && episodes[i - 1].season == p->season) i--;                /* position within the season */
    return out + fw_sprintf(out, "%d (%d-%d)", p->season, from - i + 1, from - i + p->count);
}

/* asks the provider for the series' episodes; leaves episode_count 0 when nothing usable came */
static __attribute__((noinline)) void load_series(int id)
{
    char url[420];
    int n = 0;
    char *in, *e;
    if (episodes) { fw_free(episodes); episodes = 0; }
    episode_count = 0; part_count = 0; series_id = id;
    load_settings();
    if (!cfg.server[0]) return;
    fw_sprintf(api_url(url, "get_series_info", 0) + fw_strlen(url), "&series_id=%d", id);
    in = http_get(url, &n);
    if (!in) return;
    e = n > 2 ? fw_strstr(in, "\"episodes\":") : 0;
    if (e) episodes = fw_malloc(MAX_EPISODES * sizeof *episodes);
    if (episodes) { scan_episodes(e + 11); make_parts(); }
    fw_free(in);
}

static __attribute__((noinline)) char *put_episode(char *o, const struct episode *e)
{
    return o + fw_sprintf(o, "{\"chapter\":\"%d\",\"serialid\":\"%d\",\"audios\":[],\"content\":[{\"quality\":\"HD\",\"url\":\"xtrm:/s%d.%s\"}]},",
                          e->num % 100, series_id, e->id, e->ext);
}

/* the season request: {"Season <label>":[episode,...]} for the popup entry that was picked */
__attribute__((noinline)) int season_reply(char *buf, int size)
{
    int idx = LIVE_CATEGORY_IDX, i;
    const struct part *p;
    char *o = buf;
    if (idx < 0 || idx >= part_count || size < 64 + 128 * PART) return -1;
    p = &part[idx];
    /* The box lets OK through on an episode only if a flag indexed by the
       *season* index is set, and it sets one flag per episode; so the pick is
       turned into entry 0 here, and the reply is named after entry 0. */
    LIVE_CATEGORY_IDX = 0;
    o = put(o, "{\"Season ");
    o = part_label(o, &part[0]);
    o = put(o, "\":[");
    for (i = 0; i < p->count; i++) o = put_episode(o, &episodes[p->first + i]);
    if (o[-1] == ',') o--;
    o = put(o, "]}");
    *o = 0;
    return (int)(o - buf);
}

/* OK was pressed on a series: put its real seasons into the record before the popup reads them */
#ifndef XT_HOST_DEV
struct cjson { struct cjson *next, *prev, *child; int type; char *valuestring; int valueint; double valuedouble; char *string; };

static __attribute__((noinline)) void put_seasons(struct cjson *seasons)
{
    char *text = fw_malloc(48 * MAX_PARTS + 16), *o = text;
    struct cjson *list, *old;
    int i;
    if (!text) return;
    *o++ = '[';
    for (i = 0; i < part_count; i++) {
        o = put(o, "{\"season\":\"");
        o = part_label(o, &part[i]);
        o = put(o, "\"},");
    }
    o[-1] = ']'; *o = 0;
    list = cjson_parse(text);
    fw_free(text);
    if (!list) return;
    if (list->child) { old = seasons->child; seasons->child = list->child; list->child = old; }
    cjson_delete(list);
}

void season_list(void)
{
    struct cjson *rec, *sid, *seasons;
    if (PIPOCA_STATE != 3 || PIPOCA_MODE != 3 || !PIPOCA_RECORDS) return;   /* the call site is shared */
    rec = cjson_item(PIPOCA_RECORDS, PIPOCA_SELECTED);
    if (!rec) return;
    sid = cjson_get(rec, "serialid");
    seasons = cjson_get(rec, "seasons");
    if (!sid || !sid->valuestring || !seasons) return;
    pipoca_popup(1);                                  /* "loading" */
    load_series(number(sid->valuestring));
    pipoca_popup_hide();
    if (part_count) put_seasons(seasons);
}
#else
void season_list(void) { }
int xt_test_series(int id, char *labels) { int i; load_series(id); for (i = 0; i < part_count; i++) { labels = part_label(labels, &part[i]); *labels++ = '|'; } *labels = 0; return part_count; }
#endif
