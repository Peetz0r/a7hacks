/* util.c: small helpers: the status line, toasts, files, time (see a7ssh.c). */
#include "a7ssh.h"

/* ---- small helpers ---- */
void status(const char *fmt, ...) {
    static char last[256];
    char s[256];
    va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof s, fmt, ap); va_end(ap);
    if (!strcmp(s, last)) return;
    strcpy(last, s);
    FILE *f = fopen(STATUS ".t", "w");
    if (!f) return;
    fprintf(f, "%s\n", s);
    fclose(f);
    rename(STATUS ".t", STATUS);
}
/* toasts: lines on the camera's screen one after the other, drawn by the helper's OSD loop (liba7hacks.so
 * --osd-loop, while A7HACKS.INI's osd is on): in TOAST a line "START END TEXT" each, the times in ms of
 * CLOCK_BOOTTIME (as that loop's clock; it drops what has ended, so toasts written while it doesn't run never show
 * up late). A newer file replaces the lot. N texts, MS[i] ms each. */
void toasts(int n, char texts[][96], const unsigned *ms) {
    struct timespec t;
    if (clock_gettime(CLOCK_BOOTTIME, &t)) clock_gettime(CLOCK_MONOTONIC, &t);
    unsigned at = (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000);
    FILE *f = fopen(TOAST ".t", "w");
    if (!f) return;
    for (int i = 0; i < n; i++) { fprintf(f, "%u %u %s\n", at, at + ms[i], texts[i]); at += ms[i]; }
    fclose(f);
    rename(TOAST ".t", TOAST);
}
void toast(const char *text) {
    char t[1][96];
    unsigned ms = 10000;
    snprintf(t[0], sizeof t[0], "%s", text);
    toasts(1, t, &ms);
}
int writefile(const char *path, const char *data, int mode) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    size_t n = strlen(data);
    int r = write(fd, data, n) == (ssize_t)n ? 0 : -1;
    close(fd);
    return r;
}
char *readfile(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    size_t cap = 4096, n = 0;
    char *b = malloc(cap + 1);
    for (;;) {
        if (n == cap) b = realloc(b, (cap *= 2) + 1);
        ssize_t r = read(fd, b + n, cap - n);
        if (r <= 0) break;
        n += r;
    }
    close(fd);
    b[n] = 0;
    if (len) *len = n;
    return b;
}
double mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
void msleep(int ms) { struct timespec t = {ms / 1000, (ms % 1000) * 1000000L}; while (nanosleep(&t, &t) && errno == EINTR); }
