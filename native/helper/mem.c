/* mem.c: memory: /dev/mem (physical), other processes' memory through their pagemap, their mappings from
 * /proc/PID/maps, and finding the camera's UI process. */
#include "a7hacks.h"

int fd = -1;
int pread_(u32 a, u8 *buf, int n) {
    unsigned long long res;
    if (sc(SYS_LLSEEK, fd, 0, a, (long)&res, 0) < 0) return -1;      /* _llseek(fd, 0, a) */
    return sc(SYS_READ, fd, (long)buf, n, 0, 0) == n ? 0 : -1;
}
int pwrite_(u32 a, const u8 *buf, int n) {
    unsigned long long res;
    if (sc(SYS_LLSEEK, fd, 0, a, (long)&res, 0) < 0) return -1;
    return sc(SYS_WRITE, fd, (long)buf, n, 0, 0) == n ? 0 : -1;
}
u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
void wr32(u8 *p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* "/proc/<pid>/<name>" */
void procpath(char *b, int pid, const char *name) {
    const char *p = "/proc/"; int k = 0;
    while (*p) b[k++] = *p++;
    char d[12]; int i = 11; d[i] = 0; u32 x = (u32)pid;
    do { d[--i] = '0' + x % 10; x /= 10; } while (x && i > 0);
    while (d[i]) b[k++] = d[i++];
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

u32 rs[MAXRNG];
u32 rend[MAXRNG];
int nrng;
int isui;
int heaponly;
int heapk;     /* heaponly: take only the process's own data (see the font cache); heapk: its [heap] */
u32 stpa[MAXSTREAM];
u32 stlen[MAXSTREAM];   /* wantstream: the process's /dev/stream mappings (physical, length) */
int nst;
int wantstream;
const char *hexp(const char *p, const char *end, u32 *v) {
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
int fuin;                        /* fucase: ours is in (status l) */
/* "start-end perms offset dev inode   path" */
static void maps_line(const char *p, const char *end) {
    u32 s, e;
    if (!(p = hexp(p, end, &s)) || p >= end || *p++ != '-') return;
    if (!(p = hexp(p, end, &e)) || p >= end || *p++ != ' ') return;
    if (end - p < 5 || p[4] != ' ') return;
    char r = p[0], w = p[1], x = p[2]; p += 4;
    u32 pgo = 0;
    { const char *q = p; while (q < end && *q == ' ') q++; if (!hexp(q, end, &pgo)) pgo = 0; }
    for (int f = 0; f < 3; f++) { while (p < end && *p == ' ') p++; while (p < end && *p != ' ') p++; }
    while (p < end && *p == ' ') p++;
    int n = (int)(end - p);
    if (wantstream && n == 11 && starts(p, n, "/dev/stream") && nst < MAXSTREAM) { stpa[nst] = pgo; stlen[nst] = e - s; nst++; }
    /* the UI runs libObj.so (mapped executable); our font patcher maps one page of it too (read only, for the
     * peaking colour), and must not count: its memory holds our own label texts */
    if (x == 'x' && n >= 10 && starts(end - 10, 10, "/libObj.so")) isui = 1;
    if (x == 'x' && pgo == 0 && n >= 18 && starts(end - 18, 18, "/libInfraFuFsys.so")) futext = s;
    if (x == 'x' && pgo == 0 && n >= 15 && starts(end - 15, 15, "/libc-2.11.2.so")) libctext = s;
    if (r != 'r' || e <= s) return;
    if (heaponly == 2 && n && starts(p, n, "/dev/")) {     /* M a: driver memory too (only pages in RAM get read) */
        if (nrng < MAXRNG) { rs[nrng] = s; rend[nrng] = e; nrng++; }
        return;
    }
    if (heaponly) {                /* writable and not a file: the [heap] and anonymous mappings */
        if (w != 'w' || (n && !starts(p, n, "[heap]"))) return;
        if (n && nrng < MAXRNG) heapk = nrng;
    }
    /* device mappings could be anything, and reading them could have side effects */
    if (starts(p, n, "/dev/") && !starts(p, n, "/dev/zero") && !starts(p, n, "/dev/shm/")) return;
    if (starts(p, n, "[vectors]")) return;
    if (nrng < MAXRNG) { rs[nrng] = s; rend[nrng] = e; nrng++; }
}
char mbuf[8192];
/* fills rs/rend/nrng and isui from /proc/PID/maps; -1 if it can't be read */
int readmaps(int pid) {
    char path[40]; procpath(path, pid, "maps");
    nrng = 0; isui = 0; heapk = -1; futext = libctext = 0;
    int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    if (f < 0) return -1;
    int have = 0;
    for (;;) {
        int r = sc(SYS_READ, f, (long)(mbuf + have), (int)sizeof mbuf - have, 0, 0);
        if (r <= 0) break;
        have += r;
        int st = 0;
        for (int i = 0; i < have; i++) if (mbuf[i] == '\n') { maps_line(mbuf + st, mbuf + i); st = i + 1; }
        for (int i = st; i < have; i++) mbuf[i - st] = mbuf[i];
        have -= st;
        if (have == (int)sizeof mbuf) have = 0;       /* a line this long isn't one we want */
    }
    if (have) maps_line(mbuf, mbuf + have);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    return 0;
}

u8 pg[32 + 4096 + 32];  /* the page being searched, with up to LREC-1 bytes of its neighbours on each side */
u8 pme[8 * 512];
u32 scanned;            /* pages looked at by the last search */

int plist[MAXP];
int np_;
char dbuf[4096];
void findprocs(int all) {
    if (!all) {                    /* the one(s) from last time, if they're still there */
        int keep = 0;
        for (int i = 0; i < np_; i++) if (readmaps(plist[i]) == 0 && isui) plist[keep++] = plist[i];
        np_ = keep;
        if (np_) return;
    }
    np_ = 0;
    int d = sc(SYS_OPEN, (long)"/proc", 0, 0, 0, 0);
    if (d < 0) return;
    int me = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    for (;;) {
        int n = sc(SYS_GETDENTS64, d, (long)dbuf, sizeof dbuf, 0, 0);
        if (n <= 0) break;
        for (int o = 0; o + 19 < n; ) {
            int reclen = (u8)dbuf[o + 16] | (u8)dbuf[o + 17] << 8;
            const char *name = dbuf + o + 19;
            int pid = 0, ok = *name != 0;
            for (const char *c = name; *c; c++) { if (*c < '0' || *c > '9') { ok = 0; break; } pid = pid * 10 + (*c - '0'); }
            if (ok && pid != me && np_ < MAXP && readmaps(pid) == 0 && (all ? nrng > 0 : isui)) plist[np_++] = pid;
            if (reclen <= 0) break;
            o += reclen;
        }
    }
    sc(SYS_CLOSE, d, 0, 0, 0, 0);
}
