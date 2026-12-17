/* util.c: small pure helpers (no system calls: picbuild.c uses them on a PC too): bytes compared and hashed, numbers
 * read and written. */
#include <string.h>
#include "a7hacks.h"

int same(const void *a, const void *b, int n) { return !memcmp(a, b, (unsigned)n); }
int eq(const char *a, const char *b) { return !strcmp(a, b); }
/* FNV-1a, 32 bits: how the patchers recognise Sony's bytes (gen.py hashes them the same way) */
u32 fnv(const void *p, u32 n) { const u8 *b = p; u32 h = 0x811c9dc5u; for (u32 i = 0; i < n; i++) h = (h ^ b[i]) * 0x01000193u; return h; }
u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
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
/* V in decimal, in B (at least 11 bytes): where the digits start */
const char *dstr(u32 v, char *b) { int i = 11; b[i] = 0; do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v); return b + i; }
/* V as 8 hex digits, in B (at least 9 bytes) */
const char *xstr(u32 v, char *b) { for (int i = 0; i < 8; i++) b[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15]; b[8] = 0; return b; }
