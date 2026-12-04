#include "fw.h"
unsigned char t_mode = 4; int t_catset, t_catidx, t_state; char t_devsettings[700]; char t_box[4][256];
char *hook(const char *url, int *len);
int sys_set(unsigned id, unsigned long v) { int f = id == 0x30e ? 0 : id == 0x30f ? 1 : id == 0x311 ? 2 : id == 0x312 ? 3 : -1; fprintf(stderr, "  [sys_set] 0x%x <- %s\n", id, (const char *)v); if (f >= 0) memcpy(t_box[f], (const char *)v, 256); return 0; }
int sys_save(int mode, unsigned id) { fprintf(stderr, "  [sys_save] mode %d group 0x%x\n", mode, id); return 0; }
static const char *DIR;
char *http_get(const char *url, int *length)
{
    char path[512]; const char *f = 0; FILE *fp; long n; char *b;
    fprintf(stderr, "  [http_get] %s\n", url);
    if (strstr(url, "get_live_streams")) f = strstr(url, "category_id=") ? "live_cat.json" : "live_streams.json";
    else if (strstr(url, "get_series_info")) f = getenv("XT_INFOFILE") ? getenv("XT_INFOFILE") : "t_series_info.json";
    else if (strstr(url, "get_live_categories")) f = "live_categories.json";
    else if (strstr(url, "get_vod_categories")) f = "vod_categories.json";
    else if (strstr(url, "get_series_categories")) f = "series_categories.json";
    else if (strstr(url, "get_vod_streams")) f = getenv("XT_VODFILE") ? getenv("XT_VODFILE") : "vod_streams.json";
    else if (strstr(url, "get_series")) f = getenv("XT_SERFILE") ? getenv("XT_SERFILE") : "series_streams.json";
    if (!f) { *length = 0; return 0; }
    snprintf(path, sizeof path, "%s/%s", DIR, f);
    fp = fopen(path, "rb"); if (!fp) { *length = 0; return 0; }
    fseek(fp, 0, SEEK_END); n = ftell(fp); fseek(fp, 0, SEEK_SET);
    b = malloc(n + 1); fread(b, 1, n, fp); b[n] = 0; fclose(fp); *length = (int)n; return b;
}
int main(int argc, char **argv)
{
    int len = -1; char *r;
    DIR = argv[1]; t_catset = atoi(argv[3]); t_catidx = atoi(argv[4]);
    if (getenv("XT_DEVTEXT")) strcpy(t_devsettings, getenv("XT_DEVTEXT"));
    { const char *n[4] = {"XT_BOX_FORMAT", "XT_BOX_SERVER", "XT_BOX_USER", "XT_BOX_PASS"}; int i; for (i = 0; i < 4; i++) if (getenv(n[i])) strncpy(t_box[i], getenv(n[i]), 256); }
    if (getenv("XT_MODE")) t_mode = atoi(getenv("XT_MODE"));
    if (getenv("XT_STATE")) t_state = atoi(getenv("XT_STATE"));
    if (!strcmp(argv[2], "series")) {
        int xt_test_series(int, char *); int season_fetch(const char *, char *, int, int);
        static char labels[4000], buf[0x80000]; int i, n = xt_test_series(10044, labels);
        printf("%d parts: %s\n", n, labels);
        for (i = 0; i < n + 1; i++) { int r; memset(buf, 0, sizeof buf); t_catidx = i; r = season_fetch("x", buf, sizeof buf, 2); printf("pick %d -> %d, index now %d, strlen %zu\n%.150s ... %s\n", i, r, t_catidx, strlen(buf), buf, r > 60 ? buf + r - 60 : ""); }
        return 0;
    }
    if (argc > 5) { int l2; char *c = hook("http://x/api/categories?a=T", &l2); free(c); }   /* fill the category table first */
    r = hook(argv[2], &len);
    if (!r) { fprintf(stderr, "  NULL, len %d\n", len); return 1; }
    if ((int)strlen(r) != len) { fprintf(stderr, "  LENGTH MISMATCH %d vs %zu\n", len, strlen(r)); return 2; }
    fwrite(r, 1, len, stdout); free(r); return 0;
}
