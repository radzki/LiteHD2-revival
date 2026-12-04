/* blobtest <https url>: the in-box client (inbox/tls.c) as a MIPS Linux program under qemu, firmware calls
   mapped to libc. Prints status, length and the first bytes of the body. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdarg.h>
#include <time.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
void *fw_malloc(unsigned n) { return malloc(n); }
void fw_free(void *p) { free(p); }
int fw_socket(int a, int b, int c) { (void)b; return socket(a, SOCK_STREAM, c);   /* Linux/MIPS numbers the socket types differently from the box */ }
int fw_connect(int fd, const void *sa, int len) { const unsigned char *b = sa; struct sockaddr_in s = {0};
    (void)len; s.sin_family = b[1]; __builtin_memcpy(&s.sin_port, b + 2, 2); __builtin_memcpy(&s.sin_addr, b + 4, 4);
    { int r = connect(fd, (struct sockaddr *)&s, sizeof s); if (r) perror("connect"); return r; } }
int fw_write(int fd, const void *b, int n) { return (int)write(fd, b, n); }
int fw_read(int fd, void *b, int n) { return (int)read(fd, b, n); }
int fw_close(int fd) { return close(fd); }
struct hostent *fw_gethostbyname(const char *h) { struct hostent *e = gethostbyname(h); return e; }
int diag_printf(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); return 0; }
unsigned count(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)t.tv_nsec; }
int https_get(const char *url, unsigned char *buf, int size, int *status);
int main(int argc, char **argv) {
    int size = argc > 2 ? atoi(argv[2]) : (1 << 20), st = 0, n;
    unsigned char *buf = malloc(size + 1);
    n = https_get(argv[1], buf, size, &st);
    printf("status %d, length %d, body starts: %.60s\n", st, n, n > 0 && n < 4096 ? (char *)buf : "");
    if (argc > 3 && n > 0) { FILE *f = fopen(argv[3], "wb"); fwrite(buf, 1, n, f); fclose(f); }
    return 0;
}
