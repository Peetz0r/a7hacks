/* mem.c: memory: /dev/mem (physical), other processes' memory through their pagemap, their mappings from
 * /proc/PID/maps, and finding the camera's UI process. */
#include "a7hacks.h"

int memfd = -1;
int pread_(u32 a, u8 *buf, int n) {
    unsigned long long res;
    if (sc(SYS_LLSEEK, memfd, 0, a, (long)&res, 0) < 0) return -1;      /* _llseek(memfd, 0, a) */
    return sc(SYS_READ, memfd, (long)buf, n, 0, 0) == n ? 0 : -1;
}
int pwrite_(u32 a, const u8 *buf, int n) {
    unsigned long long res;
    if (sc(SYS_LLSEEK, memfd, 0, a, (long)&res, 0) < 0) return -1;
    return sc(SYS_WRITE, memfd, (long)buf, n, 0, 0) == n ? 0 : -1;
}

/* "/proc/<pid>/<name>" */
void procpath(char *b, int pid, const char *name) {
    const char *p = "/proc/"; int k = 0;
    while (*p) b[k++] = *p++;
    char d[12];
    for (const char *s = dstr((u32)pid, d); *s; ) b[k++] = *s++;
    b[k++] = '/';
    while (*name) b[k++] = *name++;
    b[k] = 0;
}

/* /proc/<pid>/pagemap (one 64-bit entry per virtual page), kept open for the last process asked about */
static int pm_fd = -1;
static int pm_pid = -1;
int pm_open(int pid) {
    if (pid == pm_pid && pm_fd >= 0) return pm_fd;
    if (pm_fd >= 0) sc(SYS_CLOSE, pm_fd, 0, 0, 0, 0);
    char path[40]; procpath(path, pid, "pagemap");
    pm_fd = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    pm_pid = pm_fd >= 0 ? pid : -1;
    return pm_fd;
}
/* physical address from a pagemap entry; 0 if the page isn't present or isn't in RAM */
u32 pm_phys(const u8 *e, u32 va) {
    if (!(e[7] & 0x80)) return 0;                     /* bit 63: present */
    u32 lo = rd32(e), hi = rd32(e + 4) & 0x007fffff;  /* bits 0..54: page frame number */
    if (hi || lo >= 0x100000) return 0;
    u32 pa = lo << 12 | (va & 0xfff);
    if ((u32)(pa - RAM_LO) >= RAM_SIZE) return 0;
    return pa;
}
/* 1 = *pa set, 0 = page not there, -1 = can't look up the process's pages */
int v2p(int pid, u32 va, u32 *pa) {
    int f = pm_open(pid); if (f < 0) return -1;
    unsigned long long res; u8 e[8];
    if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) < 0) return -1;
    if (sc(SYS_READ, f, (long)e, 8, 0, 0) != 8) return -1;
    *pa = pm_phys(e, va);
    return *pa ? 1 : 0;
}
/* reads (wr = 0) or writes n bytes at virtual address va of process pid, page by page:
 * 1 = done, 0 = a page isn't there, -1 = can't look up the process's pages, -2 = /dev/mem failed */
int vrw(int pid, u32 va, u8 *b, int n, int wr) {
    while (n > 0) {
        int k = 4096 - (int)(va & 0xfff); if (k > n) k = n;
        u32 pa; int r = v2p(pid, va, &pa); if (r <= 0) return r;
        if ((wr ? pwrite_(pa, b, k) : pread_(pa, b, k)) < 0) return -2;
        va += k; b += k; n -= k;
    }
    return 1;
}

/* readmaps: the mappings of the last process read */
u32 mstart[MAXRNG];
u32 mend[MAXRNG];
int nmaps;
int isui;
int heaponly;
int heapmap;     /* heaponly: take only the process's own data (see the font cache); heapmap: its [heap] */
u32 streampa[MAXSTREAM];
u32 streamlen[MAXSTREAM];   /* wantstream: the process's /dev/stream mappings (physical, length) */
int nstreams;
int wantstream;

static const char *hexp(const char *p, const char *end, u32 *v) {
    u32 x = 0; int n = 0;
    while (p < end && hexv(*p) >= 0) { if (++n > 8) return 0; x = x << 4 | (u32)hexv(*p); p++; }
    *v = x; return n ? p : 0;
}
int starts(const char *p, int n, const char *s) {
    for (int k = 0; s[k]; k++) if (k >= n || p[k] != s[k]) return 0;
    return 1;
}
/* the text (executable, from file offset 0) of FuFsys and libc in the last process read (see fucase) */
u32 futext;
u32 libctext;
/* the lines of /proc/PID/maps, "start-end perms offset dev inode   path", taken apart: calls LINE for each mapping
 * of process PID; 0, or -1 if its maps can't be read */
static char mbuf[8192];
static void mapsplit(const char *p, const char *end, void (*line)(const struct mapline *)) {
    struct mapline m;
    if (!(p = hexp(p, end, &m.s)) || p >= end || *p++ != '-') return;
    if (!(p = hexp(p, end, &m.e)) || p >= end || *p++ != ' ') return;
    if (end - p < 5 || p[4] != ' ') return;
    m.r = p[0]; m.w = p[1]; m.x = p[2]; p += 4;
    m.off = 0;
    { const char *q = p; while (q < end && *q == ' ') q++; if (!hexp(q, end, &m.off)) m.off = 0; }
    for (int f = 0; f < 3; f++) { while (p < end && *p == ' ') p++; while (p < end && *p != ' ') p++; }
    while (p < end && *p == ' ') p++;
    m.path = p; m.n = (int)(end - p);
    line(&m);
}
int eachmap(int pid, void (*line)(const struct mapline *)) {
    char path[40]; procpath(path, pid, "maps");
    int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    if (f < 0) return -1;
    int have = 0;
    for (;;) {
        int r = sc(SYS_READ, f, (long)(mbuf + have), (int)sizeof mbuf - have, 0, 0);
        if (r <= 0) break;
        have += r;
        int st = 0;
        for (int i = 0; i < have; i++) if (mbuf[i] == '\n') { mapsplit(mbuf + st, mbuf + i, line); st = i + 1; }
        for (int i = st; i < have; i++) mbuf[i - st] = mbuf[i];
        have -= st;
        if (have == (int)sizeof mbuf) have = 0;       /* a line this long isn't one we want */
    }
    if (have) mapsplit(mbuf, mbuf + have, line);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    return 0;
}
static void maps_line(const struct mapline *m) {
    const char *p = m->path; int n = m->n; u32 s = m->s, e = m->e;
    if (wantstream && n == 11 && starts(p, n, "/dev/stream") && nstreams < MAXSTREAM) { streampa[nstreams] = m->off; streamlen[nstreams] = e - s; nstreams++; }
    /* the UI runs libObj.so (mapped executable); our font patcher maps one page of it too (read only, for the
     * peaking colour), and must not count: its memory holds our own label texts */
    if (m->x == 'x' && n >= 10 && starts(p + n - 10, 10, "/libObj.so")) isui = 1;
    if (m->x == 'x' && m->off == 0 && n >= 18 && starts(p + n - 18, 18, "/libInfraFuFsys.so")) futext = s;
    if (m->x == 'x' && m->off == 0 && n >= 15 && starts(p + n - 15, 15, "/libc-2.11.2.so")) libctext = s;
    if (m->r != 'r' || e <= s) return;
    if (heaponly == 2 && n && starts(p, n, "/dev/")) {     /* M a: driver memory too (only pages in RAM get read) */
        if (nmaps < MAXRNG) { mstart[nmaps] = s; mend[nmaps] = e; nmaps++; }
        return;
    }
    if (heaponly) {                /* writable and not a file: the [heap] and anonymous mappings */
        if (m->w != 'w' || (n && !starts(p, n, "[heap]"))) return;
        if (n && nmaps < MAXRNG) heapmap = nmaps;
    }
    /* device mappings could be anything, and reading them could have side effects */
    if (starts(p, n, "/dev/") && !starts(p, n, "/dev/zero") && !starts(p, n, "/dev/shm/")) return;
    if (starts(p, n, "[vectors]")) return;
    if (nmaps < MAXRNG) { mstart[nmaps] = s; mend[nmaps] = e; nmaps++; }
}
/* fills mstart/mend/nmaps and isui from /proc/PID/maps; -1 if it can't be read */
int readmaps(int pid) {
    nmaps = 0; isui = 0; heapmap = -1; futext = libctext = 0;
    return eachmap(pid, maps_line);
}

u8 spage[32 + 4096 + 32];  /* the page being searched, with up to LREC-1 bytes of its neighbours on each side */
u8 pmbuf[8 * 512];
u32 scanned;            /* pages looked at by the last search */

int pids[MAXP];                  /* findprocs */
int npids;

/* the entries of directory DIR that are numbers (/proc: the processes; /proc/PID/fd: its open files), into NUM (at
 * most MAX): how many */
static char dbuf[4096];
int numdir(const char *dir, int *num, int max) {
    int d = sc(SYS_OPEN, (long)dir, 0, 0, 0, 0), k = 0;
    if (d < 0) return 0;
    for (;;) {
        int n = sc(SYS_GETDENTS64, d, (long)dbuf, sizeof dbuf, 0, 0);
        if (n <= 0) break;
        for (int o = 0; o + 19 < n; ) {
            int reclen = (u8)dbuf[o + 16] | (u8)dbuf[o + 17] << 8;
            const char *name = dbuf + o + 19;
            int p = 0, ok = *name != 0;
            for (const char *c = name; *c; c++) { if (*c < '0' || *c > '9') { ok = 0; break; } p = p * 10 + (*c - '0'); }
            if (ok && k < max) num[k++] = p;
            if (reclen <= 0) break;
            o += reclen;
        }
    }
    sc(SYS_CLOSE, d, 0, 0, 0, 0);
    return k;
}
void findprocs(int all) {
    if (!all) {                    /* the one(s) from last time, if they're still there */
        int keep = 0;
        for (int i = 0; i < npids; i++) if (readmaps(pids[i]) == 0 && isui) pids[keep++] = pids[i];
        npids = keep;
        if (npids) return;
    }
    npids = 0;
    static int all_[MAXPIDS];
    int n = numdir("/proc", all_, MAXPIDS), me = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        int pid = all_[i];
        if (pid != me && npids < MAXP && readmaps(pid) == 0 && (all ? nmaps > 0 : isui)) pids[npids++] = pid;
    }
}
/* the block device of the file system mounted at MNT ("/usr"), opened read only: its descriptor, or -1 */
int mountdev(const char *mnt) {
    static char t[4096];
    int f = sc(SYS_OPEN, (long)"/proc/mounts", 0, 0, 0, 0);
    if (f < 0) return -1;
    int n = 0, r;
    while (n < (int)sizeof t - 1 && (r = sc(SYS_READ, f, (long)(t + n), (long)sizeof t - 1 - n, 0, 0)) > 0) n += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    int m = 0; while (mnt[m]) m++;
    for (int i = 0; i < n; ) {                         /* the line "DEVICE MNT ..." */
        int e = i; while (e < n && t[e] != '\n') e++;
        int sp = i; while (sp < e && t[sp] != ' ') sp++;
        if (t[i] == '/' && e - sp > m + 1 && same(t + sp + 1, mnt, m) && t[sp + 1 + m] == ' ') {
            t[sp] = 0;
            return sc(SYS_OPEN, (long)(t + i), 0, 0, 0, 0);
        }
        i = e + 1;
    }
    return -1;
}

/* av-cam's kernel thread AVTHREAD (a7hacks.h): made anew at every switch-on and at no other time, so its pid and
 * start time mark the last switch-on (the clocks don't: they all count the time switched off). Whether process PID
 * is that thread (its /proc/PID/comm): */
int isav(int pid) {
    char path[40], c[20];
    procpath(path, pid, "comm");
    int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    if (f < 0) return 0;
    long n = sc(SYS_READ, f, (long)c, sizeof c - 1, 0, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    int k = 0; while (AVTHREAD[k]) k++;
    return n == k + 1 && same(c, AVTHREAD, k) && c[k] == '\n';
}
/* av-cam's thread AVTHREAD's pid, from /proc; 0 if there is none (switched off, or not yet on) */
int avfind(void) {
    static int pids[MAXPIDS];
    int n = numdir("/proc", pids, MAXPIDS);
    for (int i = 0; i < n; i++) if (isav(pids[i])) return pids[i];
    return 0;
}
