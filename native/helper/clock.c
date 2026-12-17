/* clock.c: the camera's clock (udate) read, and Linux's clock set from it (--set-clock). */
#include "a7hacks.h"

/* ---- the clock (--set-clock) ----
 * The camera keeps its date and time in its own driver (udate.ko, counted on from a hardware timer; its text in
 * /proc/udm/udate: see native/common/udate.c), not in Linux's clock, which the boot snapshot brings back at the
 * second it was taken (65.5 s after 1970 began). Linux's clock is set to that UTC, through Android's alarm
 * driver (ANDROID_ALARM_SET_RTC: the way Android itself sets it, so its alarms keep up; there is no RTC chip
 * behind it here, so only RAM changes), or with settimeofday if that fails. To get it within a few tenths of a
 * second it waits for the driver's second to tick over. Answer (also in /android/dev/a7hacks.ck):
 *   clock set Y-M-D h:m:s +OFF (alarm | tod) | clock same +OFF | clock unset | clock error ...
 * (OFF: minutes east of UTC; the time shown is local). Left alone when it is already within 2 s. */
/* the driver's local time as seconds since 1970 (local), and its offset in minutes:
 * 1 ok, 0 unset / no data, -1 can't read */
int udread(long *t, int *off) {
    char b[512];
    int f = sc(SYS_OPEN, (long)UDATE, 0, 0, 0, 0);
    if (f < 0) return -1;
    int n = sc(SYS_READ, f, (long)b, sizeof b - 1, 0, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (n <= 0) return -1;
    b[n] = 0;
    long long lt;
    int r = udparse(b, &lt, off);           /* native/common/udate.c */
    if (r == 1) *t = (long)lt;
    return r;
}
static void outoff(int off) {
    out(off < 0 ? " -" : " +"); outn((u32)(off < 0 ? -off : off));
}
static void out2(int v) { char b[3] = {(char)('0' + v / 10), (char)('0' + v % 10), 0}; out(b); }
int setclock(void) {
    long t, t1; int off, off1;
    int r = udread(&t, &off);
    if (r < 0) { out("clock error read " UDATE); return 2; }
    if (!r) { out("clock unset"); return 1; }
    long tv[2], tz[2];
    if (sc(SYS_GETTIMEOFDAY, (long)tv, (long)tz, 0, 0, 0) < 0) tv[0] = 0;
    long d = tv[0] + off * 60L - t;
    if (d >= -2 && d <= 2) { out("clock same"); outoff(off); return 0; }
    /* wait for the driver's second to tick over (at most ~1.2 s), so that we know it to ~20 ms */
    long ts[2] = {0, 20000000};
    for (int i = 0; i < 60; i++) {
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
        if (udread(&t1, &off1) != 1) { out("clock error read " UDATE); return 2; }
        if (t1 != t) { t = t1; off = off1; break; }
    }
    long utc = t - off * 60L;
    long now[2] = {utc, 10000000};                       /* timespec: half a poll into the new second */
    const char *how = " (alarm)";
    int a = sc(SYS_OPEN, (long)ALARMDEV, 2, 0, 0, 0);    /* O_RDWR */
    long e = a < 0 ? -1 : sc(SYS_IOCTL, a, 0x40086105, (long)now, 0, 0);   /* ANDROID_ALARM_SET_RTC */
    if (a >= 0) sc(SYS_CLOSE, a, 0, 0, 0, 0);
    if (e < 0) {
        long tod[2] = {utc, 10000};                      /* timeval */
        how = " (tod)";
        if (sc(SYS_SETTIMEOFDAY, (long)tod, 0, 0, 0, 0) < 0) { out("clock error set"); return 2; }
    }
    long day = t / 86400, sec = t % 86400;
    int Y = 1970; while (udays70(Y + 1, 1, 1) <= day) Y++;
    int M = 1; while (M < 12 && udays70(Y, M + 1, 1) <= day) M++;
    out("clock set "); outn(Y); out("-"); out2(M); out("-"); out2((int)(day - udays70(Y, M, 1) + 1));
    out(" "); out2((int)(sec / 3600)); out(":"); out2((int)(sec / 60 % 60)); out(":"); out2((int)(sec % 60));
    outoff(off); out(how);
    return 0;
}
