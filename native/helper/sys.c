/* sys.c: the basics: the system calls (with the test build's hook), the answer line and status files, the stop hold
 * (hold), clocks and small helpers. */
#include "a7hacks.h"

#ifdef A7TEST                   /* the test build: native/test/shim.c comes in front of these (see native/test/run.py) */
#define sc sc_real
#define sc6 sc6_real
#endif
long sc(long n, long a, long b, long c, long d, long e) {
    register long r7 __asm__("r7") = n; register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b; register long r2 __asm__("r2") = c;
    register long r3 __asm__("r3") = d; register long r4 __asm__("r4") = e;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4) : "memory");
    return r0;
}
long sc6(long n, long a, long b, long c, long d, long e, long f) {
    register long r7 __asm__("r7") = n; register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b; register long r2 __asm__("r2") = c;
    register long r3 __asm__("r3") = d; register long r4 __asm__("r4") = e;
    register long r5 __asm__("r5") = f;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
    return r0;
}
#ifdef A7TEST
#undef sc
#undef sc6
#include "../test/shim.c"
#endif
#define SYS_RT_SIGPROCMASK 175

/* the answer line, collected here and written out at the end */
char msg[2048];
int mlen;
void out(const char *s) { while (*s && mlen < (int)sizeof msg - 2) msg[mlen++] = *s++; }
void outb(const u8 *s, int n) {
    for (int i = 0; i < n && mlen < (int)sizeof msg - 2; i++) msg[mlen++] = (s[i] >= 32 && s[i] < 127) ? s[i] : '?';
}
void outn(u32 v) {
    char b[12]; int i = 11; b[i] = 0;
    do { b[--i] = '0' + v % 10; v /= 10; } while (v && i > 0);
    out(b + i);
}
int dec(const char *s, u32 *v) {
    u32 x = 0; if (!*s) return 0;
    for (; *s; s++) { if (*s < '0' || *s > '9') return 0; x = x * 10 + (*s - '0'); }
    *v = x; return 1;
}
int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 32; if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int same(const u8 *a, const u8 *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }

/* writes one status line to path (via path.t and a rename, so readers never see half a line) */
void statusto(const char *path, const char *tmp, const char *s) {
    int f = sc(SYS_OPEN, (long)tmp, 01 | 0100 | 01000, 0644, 0, 0);
    if (f < 0) return;
    int n = 0; while (s[n]) n++;
    sc(SYS_WRITE, f, (long)s, n, 0, 0);
    sc(SYS_WRITE, f, (long)"\n", 1, 0, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    sc(SYS_RENAME, (long)tmp, (long)path, 0, 0, 0);
}
void outx(u32 v) {
    char b[9]; for (int i = 0; i < 8; i++) b[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15];
    b[8] = 0; out(b);
}
/* holds a stop (kill: SIGTERM, as the app's Restart sends; and SIGINT) off while on, so a write is never left
 * half done: the signal waiting takes effect as soon as the write is complete */
void hold(int on) {
    u32 set[2] = { 1u << (15 - 1) | 1u << (2 - 1), 0 };
    sc(SYS_RT_SIGPROCMASK, on ? 0 /* SIG_BLOCK */ : 1 /* SIG_UNBLOCK */, (long)set, 0, 8, 0);
}

/* straight to stdout (for the modes that print more than the answer line) */
void say(const char *s) { int n = 0; while (s[n]) n++; sc(SYS_WRITE, 1, (long)s, n, 0, 0); }
void sayn(u32 v) { char b[12]; int i = 11; b[i] = 0; do { b[--i] = '0' + v % 10; v /= 10; } while (v && i > 0); say(b + i); }
void sayx(u32 v) { char b[9]; for (int i = 0; i < 8; i++) b[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15]; b[8] = 0; say(b); }
/* clocks: CLOCK_MONOTONIC in microseconds (usnow), clock id in milliseconds (msclock) */
u32 usnow(void) {          /* microseconds, wrapping: only differences count */
    long ts[2]; ts[0] = ts[1] = 0;
    sc(SYS_CLOCK_GETTIME, 1, (long)ts, 0, 0, 0);
    return (u32)ts[0] * 1000000u + (u32)ts[1] / 1000u;
}
u32 msclock(int id) { long ts[2] = {0, 0}; sc(SYS_CLOCK_GETTIME, id, (long)ts, 0, 0, 0); return (u32)ts[0] * 1000u + (u32)ts[1] / 1000000u; }
/* string compares: the first n bytes; whole strings */
int eqn(const char *a, const char *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
int eq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
