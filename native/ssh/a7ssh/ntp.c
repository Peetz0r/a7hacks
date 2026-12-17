/* ntp.c: the time check (--ntp SERVER) (see a7ssh.c).
 *
 * The time: once per connection (once there is DNS: pump writes the DHCP server's to our RAM /etc/resolv.conf), the
 * loop runs "liba7ssh.so --ntp SERVER" (INI ntp, default pool.ntp.org). The camera keeps its time in its own
 * clock driver (udate, /proc/udm/udate), not in Linux's clock, and only the app can set it (Sony's TimeUtil, in
 * Java). So the child sets Linux's clock to the camera's, at the driver's tick (to ~10 ms), and runs BusyBox's
 * "ntpd -d -q": that steps Linux's clock when it is more than 1 s off and leaves it alone otherwise (no slewing,
 * it quits either way); -d prints each reply's offset, also when it doesn't step. The quickest reply's offset is
 * the camera clock's error (to a few ms plus half the network's round trip); the answer goes to
 * /android/dev/a7hacks.nt for the app, which corrects the camera's clock from 0.1 s on (setting it is good to
 * ~15 ms), and logs its drift:
 *   ntp step +SECONDS SERVER MONO | ntp same +SECONDS SERVER MONO | ntp error WHAT
 * (SECONDS: what the camera's clock must move, MONO: CLOCK_MONOTONIC in ms when measured). No answer: two more
 * tries a minute apart, then not until the next connection. */
#include "a7ssh.h"

/* ---- the time (--ntp SERVER, a child of the loop once connected): see the top of this file ---- */
/* the camera's clock as UTC seconds: 1, or 0 unset / unreadable. /proc/udm/udate:
 *    [TIME]
 *     2026/11/22 14:5:3 [LOCAL TIME]
 *    [AREA]
 *     <TD>60 <DST>0 [VALID]
 * local = UTC + TD + DST (minutes); "[UTC]" instead of "[LOCAL TIME]": no area set */
static int udate(long long *utc) {
    char *b = readfile(UDATE, 0), *p = b ? strstr(b, "[TIME]") : 0;
    int Y, M, D, h, mi, se, td = 0, dst = 0, n = 0, r = 0;
    if (p && sscanf(p + 6, " %d/%d/%d %d:%d:%d %n", &Y, &M, &D, &h, &mi, &se, &n) == 6 && n) {
        p += 6 + n;
        char *a = strstr(p, "<TD>"), *s = strstr(p, "<DST>");
        int local = !strncmp(p, "[LOCAL TIME]", 12);
        if ((local && a && s && sscanf(a + 4, "%d", &td) == 1 && sscanf(s + 5, "%d", &dst) == 1) || !strncmp(p, "[UTC]", 5))
            r = Y >= 2014 && Y <= 2099 && M >= 1 && M <= 12 && D >= 1 && D <= 31 && h <= 23 && mi <= 59 && se <= 60;
    }
    free(b);
    if (!r) return 0;
    static const short cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    long long days = (long long)(Y - 1970) * 365 + (Y - 1969) / 4 + cum[M - 1] + D - 1 + (M > 2 && (Y & 3) == 0);
    *utc = days * 86400 + h * 3600 + mi * 60 + se - (td + dst) * 60LL;
    return 1;
}
static int ntpanswer(const char *fmt, ...) {
    char s[256];
    va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof s, fmt, ap); va_end(ap);
    writefile(NTPFILE ".t", s, 0644);
    rename(NTPFILE ".t", NTPFILE);
    int fd = open(LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { dprintf(fd, "a7ssh: %s", s); close(fd); }
    return strncmp(s, "ntp error", 9) ? 0 : 1;
}
int ntp(const char *server) {
    /* Linux's clock to the camera's, at its tick (it ticks over within a second; looked at every 2 ms) */
    long long t, t1;
    if (!udate(&t)) return ntpanswer("ntp error camera clock unset or unreadable\n");
    int i;
    for (i = 0; i < 600; i++) {
        msleep(2);
        if (!udate(&t1)) return ntpanswer("ntp error camera clock unreadable\n");
        if (t1 != t) break;
    }
    if (i == 600) return ntpanswer("ntp error camera clock stands still\n");
    struct timespec now = {(time_t)t1, 1000000};
    if (clock_settime(CLOCK_REALTIME, &now)) return ntpanswer("ntp error setting Linux's clock: %s\n", strerror(errno));
    /* ntpd -d: a line per reply, "ntpd: reply from IP: offset:+0.012345 delay:0.045678 ...", into a pipe; read
     * here (and copied to the log). In this process group (not spawn's own): the loop's kill(-group) on the way
     * down takes ntpd along. */
    int pf[2];
    if (pipe(pf)) return ntpanswer("ntp error pipe\n");
    pid_t p = fork();
    if (!p) {
        dup2(pf[1], 1); dup2(pf[1], 2);
        close(pf[0]); close(pf[1]);
        execl(APPLETS "/ntpd", "ntpd", "-d", "-q", "-n", "-p", server, (char *)0);
        _exit(127);
    }
    close(pf[1]);
    int lf = open(LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    FILE *f = fdopen(pf[0], "r");
    char line[512];
    double best = 0, bestdelay = 1e9;
    int replies = 0;
    while (f && fgets(line, sizeof line, f)) {
        if (lf >= 0) write(lf, line, strlen(line));
        char *o = strstr(line, " offset:"), *d = strstr(line, " delay:");
        if (!strstr(line, "reply from ") || !o || !d) continue;
        double off = strtod(o + 8, 0), del = strtod(d + 7, 0);
        replies++;
        if (del < bestdelay) { bestdelay = del; best = off; }  /* the quickest reply: the least uncertain */
    }
    if (f) fclose(f); else close(pf[0]);
    if (lf >= 0) close(lf);
    int ws;
    if (p < 0 || waitpid(p, &ws, 0) != p) return ntpanswer("ntp error no ntpd\n");
    struct timespec m;
    clock_gettime(CLOCK_MONOTONIC, &m);
    long long mono = m.tv_sec * 1000LL + m.tv_nsec / 1000000;
    if (!WIFEXITED(ws) || WEXITSTATUS(ws) || !replies) return ntpanswer("ntp error no answer from %s\n", server);
    /* every reply came before any step (-q quits right after it): the quickest one's offset is the camera
     * clock's error, stepped or not (the step only says ntpd agreed, past 1 s) */
    if (best > -0.1 && best < 0.1) return ntpanswer("ntp same %+.3f %s %lld\n", best, server, mono);
    return ntpanswer("ntp step %+.3f %s %lld\n", best, server, mono);
}
