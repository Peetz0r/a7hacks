/* udate.c: the camera's clock as /proc/udm/udate shows it, parsed (see udate.h). No library calls, so the helper
 * (no file access but through its own sc()) and the SSH service (musl) can both have it. The camera keeps its date
 * and time in its own driver (udate.ko: UTC, plus the time zone and summer time offsets from the menu), not in
 * Linux's clock; the driver shows the local time:
 *   ---------- Clock ----------
 *    [TIME]
 *     2026/11/22 14:5:3 [LOCAL TIME]
 *    [AREA]
 *     <TD>60 <DST>0 [VALID]
 * (TD, DST in minutes; local = UTC + TD + DST); "[UTC]" instead of "[LOCAL TIME]": no area set (offset 0);
 * anything else there (UNSET TIME, NO DATA): the clock isn't set. */
#include "udate.h"

static int unum(const char **p, int *v) {
    const char *q = *p; int neg = 0, n = 0, d = 0;
    while (*q == ' ' || *q == '\n' || *q == '\r' || *q == '\t') q++;
    if (*q == '-') { neg = 1; q++; }
    while (*q >= '0' && *q <= '9' && d < 9) { n = n * 10 + (*q++ - '0'); d++; }
    if (!d) return 0;
    *v = neg ? -n : n; *p = q; return 1;
}
static const char *after(const char *s, const char *w) {
    for (; *s; s++) { int i = 0; while (w[i] && s[i] == w[i]) i++; if (!w[i]) return s + i; }
    return 0;
}
long udays70(int y, int m, int d) {
    static const short cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    long n = (long)(y - 1970) * 365 + (y - 1969) / 4 + cum[m - 1] + d - 1;
    if (m > 2 && (y & 3) == 0) n++;
    return n;
}
int udparse(const char *b, long long *t, int *off) {
    const char *p = after(b, "[TIME]");
    int Y, M, D, h, mi, se, td = 0, dst = 0;
    if (!p || !unum(&p, &Y) || *p++ != '/' || !unum(&p, &M) || *p++ != '/' || !unum(&p, &D)
        || !unum(&p, &h) || *p++ != ':' || !unum(&p, &mi) || *p++ != ':' || !unum(&p, &se)) return -1;
    while (*p == ' ') p++;
    int local = after(p, "[LOCAL TIME]") == p + 12, utc = after(p, "[UTC]") == p + 5;
    if (!local && !utc) return 0;                       /* UNSET TIME / NO DATA */
    if (local) {
        const char *a = after(p, "<TD>"); if (!a || !unum(&a, &td)) return -1;
        a = after(p, "<DST>"); if (!a || !unum(&a, &dst)) return -1;
    }
    if (Y < 2014 || Y > 2099 || M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || se > 60) return -1;
    if (td < -24 * 60 || td > 24 * 60 || dst < 0 || dst > 120) return -1;
    *t = (long long)udays70(Y, M, D) * 86400 + h * 3600 + mi * 60 + se;
    *off = td + dst;
    return 1;
}
