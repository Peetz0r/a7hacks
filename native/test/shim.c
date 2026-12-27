/* The test build's syscall shim (-DA7TEST, see native/test/run.py): every sc()/sc6() of the helper comes here first.
 * It runs inside the fake camera that run.py makes (a chroot with the capture's /proc and /dev/mem, the
 * firmware's files) and fills in what a directory can't fake:
 *  - the page cache: a MAP_SHARED mapping of a file becomes a mapping of /dev/mem at the file's pages' physical
 *    addresses (those the camera's UI has them at, from the capture, else a fixed place per file that run.py
 *    filled with the file), so the helper, the UI's pages and /dev/mem all see the same bytes, as on the camera;
 *  - /proc/<own pid>/pagemap for those mappings (/test/selfpm), /proc/<pid>/mem of the capture's processes
 *    (through their pagemap; a page that isn't there is faulted in as the kernel does: the process's own copy of
 *    its file's bytes, or zeros, in a page of its own from FAULTS on, and the fake pagemap says so from then on),
 *    mlock, mincore (all present), drop_caches;
 *  - "poke SECS PID VA HEXBYTES" lines: those bytes into the process's memory when the fake clock reaches SECS
 *    (a switch-off: the shutdown screen's cave in Sony's UI asking for the picture); PID 0: VA is a physical address;
 *  - no second thread (sh_threads, which the shutdown screen's decoder asks first): one fake clock, one log, and
 *    a test that comes out the same each time (the loop then decodes the frames itself);
 *  - time: a fake clock that only moves when the helper looks at it (100 us) or sleeps (no real sleeping), and a
 *    SIGTERM when it reaches the stop time from /test/shim.conf, as the app's Restart sends;
 *  - the camera's clock, /proc/udm/udate: the captured one's text with the time going on from the captured
 *    time with the fake clock (realtime follows the same instant, in UTC);
 *  - with "lvflip" in /test/shim.conf: a running live view, the display's live view register (0xf3441220, which
 *    the OSD loop watches) flipping every 33 ms of the fake clock between the captured value and another;
 *  - "snap PA LEN" lines (run.py: the OSD buffers): those bytes of /dev/mem copied to /test/snap-PA when the stop
 *    time comes, just before the SIGTERM (what was on screen then: the loops put Sony's pixels back as they end);
 *  - "droppage PATH PAGE" lines (hex): that page of the file gets its own bytes again at each start (a step of a
 *    case: the kernel having dropped it while no patcher held it, next to pages still ours);
 *  - drop_caches: the file pages nobody has mapped (neither the UI, from the capture, nor the helper now) get the
 *    file's own bytes again, as the kernel drops clean page cache and reads it from flash anew;
 *  - FIGETBSZ and FIBMAP for the firmware's files ("fibmap PATH BLOCKSIZE INDEX COUNT" lines, the blocks in
 *    /test/fibmap: their real places in the partition images run.py puts at the devices' paths), so the restores
 *    read Sony's originals from the "flash" as on the camera;
 *  - the charge loop's world (charge.c; UsbControl's jack words in the UI's memory are "poke" lines): /dev/uipc,
 *    Sony's message queues: each message to the UI's input service logged as "jack N = S", Darwin's adjust requests
 *    answered as Darwin does (a step the same as the one before ignored, res 0x88; 0xa0 sets its charger register
 *    cache, which a peek of 0x20002838 reads back); /proc/interrupts with the USB controller's (227) and VBUS's (232)
 *    counts, moved by "irq SECS NUM ADD" lines; "suspend SECS DUR OLD NEW" lines: a switch-off of DUR seconds at
 *    SECS, as on the camera: every clock jumps DUR ahead (CLOCK_MONOTONIC too: the camera's counts the time switched
 *    off), av-cam's kernel thread OLD is replaced by NEW (its /proc directory renamed), Darwin's charger setting and
 *    last step are as after a switch-on; "darwinbusy SECS": Darwin's (av-cam's) next answer from SECS on is busy (res
 *    0x88), as when another request is in flight; "udc SECS 0|1": the USB controller's line has its name (the UI's
 *    USB gadget up) or not, from SECS (from the start: it has); "darwinmem ADDR VALUE" (hex): a word of Darwin's
 *    memory, for its peeks (0xce) and pokes (0xcf); "darwincross N": the Nth peek of those gets another one's answer;
 *  - "launcherhides SECS": Sony's launcher writes BLACK in its last_mode file at SECS (font.c waits for that);
 *  - writes to memory (/dev/mem, /proc/<pid>/mem), kill, settimeofday and ioctls go to /test/log in order,
 *    file pages as their file and offset.
 * /test/shim.conf, written by run.py: "stop SECONDS", "lvflip", "file PATH BASE SIZE" (hex), then "page PATH PAGE PA" lines
 * (hex, sorted by file, then page): the file pages the UI has, at their physical address. No libc: the helper may
 * have none. */
#define SH_FD 1024
#define SH_FILES 512
#define SH_PAGES 32768
#define SH_O_RDONLY 0
#define SH_O_RDWR 2
#define SH_O_CREAT 0100
#define SH_O_TRUNC 01000
#define SH_O_APPEND 02000

static int sh_init, sh_mem = -1, sh_log = -1, sh_spm = -1, sh_pid;
static unsigned char sh_kind[SH_FD];            /* 1 /dev/mem or /dev/stream, 2 /proc/<pid>/mem, 3 drop_caches, 4 alarm, 5 uipc */
static int sh_mpid[SH_FD];                      /* kind 2: whose */
static unsigned long long sh_moff[SH_FD];       /* kind 2: where */
static char sh_fpath[SH_FD][96];                /* the path each descriptor was opened with */
static char sh_files[SH_FILES][96]; static unsigned sh_fbase[SH_FILES], sh_fsize[SH_FILES]; static int sh_nfiles;
static unsigned short sh_pfile[SH_PAGES]; static unsigned sh_ppage[SH_PAGES], sh_ppa[SH_PAGES]; static int sh_npages;
static unsigned long sh_sec = 1000, sh_ns;            /* the fake monotonic clock (no 64-bit division here: no libc) */
static unsigned long sh_stop = 1060;
static int sh_stopped, sh_lvflip, sh_lvk;
static unsigned sh_lv0, sh_lvms;
static unsigned sh_snap[8], sh_snapn[8]; static int sh_nsnap;
static char sh_fm[SH_FILES][96]; static unsigned sh_fmbs[SH_FILES], sh_fmidx[SH_FILES], sh_fmn[SH_FILES];
static int sh_nfm, sh_fmfd = -1;
#define SH_MAPS 64
static unsigned long sh_mbase[SH_MAPS], sh_mlen[SH_MAPS]; static int sh_mfile[SH_MAPS], sh_nmap;   /* our file mappings */
#define SH_LVREG 0xf3441220u
static unsigned long sh_rt0 = 1795867200ul;    /* realtime at monotonic 0 (default 2026-11-28 12:00:00 UTC, + 1000 s
                                                   at the start); from the captured udate when there is one */
static char sh_ud[2048]; static int sh_udn, sh_udat = -1, sh_udend;   /* the captured udate; where its time is */
static long sh_ud0, sh_udoff;                   /* its local time (seconds since 1970), its offset (minutes) */

static int sh_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int sh_eq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int sh_pre(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static void sh_cpy(char *d, const char *s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static void sh_w(const char *s, int n) { if (sh_log >= 0) sc_real(4 /* write */, sh_log, (long)s, n, 0, 0); }
static void sh_s(const char *s) { sh_w(s, sh_len(s)); }
static void sh_x(unsigned long v, int digits) {
    char b[16]; for (int i = digits - 1; i >= 0; i--) { b[i] = "0123456789abcdef"[v & 15]; v >>= 4; } sh_w(b, digits);
}
static void sh_d(long v) {
    char b[24]; int n = 0; unsigned long u = v < 0 ? -(unsigned long)v : (unsigned long)v;
    do b[23 - n++] = '0' + u % 10; while (u /= 10);
    if (v < 0) b[23 - n++] = '-';
    sh_w(b + 24 - n, n);
}
static void sh_hex(const unsigned char *p, long n) { for (long i = 0; i < n; i++) sh_x(p[i], 2); }
static long sh_llseek(int f, unsigned long long off, int whence, unsigned long long *res) {
    return sc_real(140, f, (long)(off >> 32), (long)(off & 0xffffffffu), (long)res, whence);
}
static long sh_pread(int f, void *b, long n, unsigned long long off) {
    unsigned long long r; if (sh_llseek(f, off, 0, &r) < 0) return -5; return sc_real(3, f, (long)b, n, 0, 0);
}
static long sh_pwrite(int f, const void *b, long n, unsigned long long off) {
    unsigned long long r; if (sh_llseek(f, off, 0, &r) < 0) return -5; return sc_real(4, f, (long)b, n, 0, 0);
}
static unsigned long long sh_hexv(const char **p) {
    unsigned long long v = 0;
    for (;; (*p)++) {
        char c = **p;
        if (c >= '0' && c <= '9') v = v * 16 + c - '0';
        else if (c >= 'a' && c <= 'f') v = v * 16 + c - 'a' + 10;
        else break;
    }
    return v;
}
static void sh_word(const char **p, char *w, int n) {
    while (**p == ' ') (*p)++;
    int i = 0; while (**p && **p != ' ' && **p != '\n') { if (i < n - 1) w[i++] = **p; (*p)++; } w[i] = 0;
    while (**p == ' ') (*p)++;
}
/* days since 1970-01-01 of a date, and back (H. Hinnant's algorithms; divisions by constants only) */
static long sh_days(long y, unsigned m, unsigned d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static void sh_date(long z, long *y, unsigned *m, unsigned *d) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1; *m = mp < 10 ? mp + 3 : mp - 9; *y = (long)yoe + era * 400 + (*m <= 2);
}
static long sh_num(const char *s, int *i, int n) {
    long v = 0; int neg = *i < n && s[*i] == '-'; if (neg) (*i)++;
    while (*i < n && s[*i] >= '0' && s[*i] <= '9') v = v * 10 + s[(*i)++] - '0';
    return neg ? -v : v;
}
/* the captured /proc/udm/udate: "  Y/M/D h:m:s [LOCAL TIME]" and "<TD>min <DST>min" */
static void sh_udload(void) {
    int f = sc_real(5, (long)"/proc/udm/udate", SH_O_RDONLY, 0, 0, 0);
    if (f < 0) return;
    sh_udn = sc_real(3, f, (long)sh_ud, sizeof sh_ud, 0, 0);
    sc_real(6, f, 0, 0, 0, 0);
    if (sh_udn <= 0) { sh_udn = 0; return; }
    for (int i = 0; i + 4 < sh_udn; i++) {
        if (sh_udat < 0 && sh_ud[i] >= '0' && sh_ud[i] <= '9' && (i == 0 || sh_ud[i - 1] == ' ')) {
            int k = i; long y = sh_num(sh_ud, &k, sh_udn);
            if (k < sh_udn && sh_ud[k] == '/') {
                k++; long mo = sh_num(sh_ud, &k, sh_udn); k++; long d = sh_num(sh_ud, &k, sh_udn); k++;
                long h = sh_num(sh_ud, &k, sh_udn); k++; long mi = sh_num(sh_ud, &k, sh_udn); k++;
                long se = sh_num(sh_ud, &k, sh_udn);
                sh_ud0 = sh_days(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + se;
                sh_udat = i; sh_udend = k;
            }
        }
        if (sh_pre(sh_ud + i, "<TD>")) { int k = i + 4; sh_udoff += sh_num(sh_ud, &k, sh_udn); }
        if (sh_pre(sh_ud + i, "<DST>")) { int k = i + 5; sh_udoff += sh_num(sh_ud, &k, sh_udn); }
    }
    if (sh_udat >= 0) sh_rt0 = (unsigned long)(sh_ud0 - sh_udoff * 60 - 1000);
}
/* /test/udate: the captured text, its time now (by the fake clock) */
static int sh_udopen(void) {
    char t[2200]; int n = 0;
    long now = sh_ud0 + (long)sh_sec - 1000, y; unsigned mo, d;
    sh_date(now >= 0 ? now / 86400 : -1, &y, &mo, &d);
    long sod = now - (now >= 0 ? now / 86400 : -1) * 86400;
    for (int i = 0; i < sh_udat; i++) t[n++] = sh_ud[i];
    long v[6] = {y, mo, d, sod / 3600, sod / 60 % 60, sod % 60};
    static const char sep[6] = {'/', '/', ' ', ':', ':', 0};
    for (int k = 0; k < 6; k++) {
        char b[12]; int m = 0; unsigned long u = (unsigned long)v[k];
        do b[m++] = '0' + u % 10; while (u /= 10);
        while (m) t[n++] = b[--m];
        if (sep[k]) t[n++] = sep[k];
    }
    for (int i = sh_udend; i < sh_udn && n < (int)sizeof t; i++) t[n++] = sh_ud[i];
    int f = sc_real(5, (long)"/test/udate", 1 | SH_O_CREAT | SH_O_TRUNC, 0644, 0, 0);
    if (f >= 0) { sc_real(4, f, (long)t, n, 0, 0); sc_real(6, f, 0, 0, 0, 0); }
    return sc_real(5, (long)"/test/udate", SH_O_RDONLY, 0, 0, 0);
}
static int sh_file(const char *path) { for (int i = 0; i < sh_nfiles; i++) if (sh_eq(sh_files[i], path)) return i; return -1; }

static char sh_conf[2 << 20];
static void sh_droppage(const char *path, unsigned pg);
#define SH_POKES 32
static unsigned long sh_pokeat[SH_POKES]; static int sh_pokepid[SH_POKES], sh_poken[SH_POKES], sh_npokes, sh_poked[SH_POKES];
static unsigned sh_pokeva[SH_POKES]; static unsigned char sh_pokeb[SH_POKES][16];
int sh_threads(void) { return 0; }

/* ---- the charge loop's world (see the top) ---- */
#define SH_EVS 32
static unsigned long sh_evat[SH_EVS]; static int sh_evkind[SH_EVS], sh_eva[SH_EVS], sh_evb[SH_EVS], sh_evc[SH_EVS], sh_evdone[SH_EVS], sh_nev;
static unsigned sh_irq227, sh_irq232;
static unsigned char sh_dreg[3] = {0xb8, 0x02, 0x28};      /* Darwin's charger register cache (4, 5, 6) after a switch-on */
static unsigned sh_dlast = 0xffff;              /* Darwin's last step ("none yet") */
static unsigned sh_dma[8], sh_dmv[8]; static int sh_ndm, sh_dcross;    /* Darwin's memory; the peek to get wrong */
static int sh_dbusy;                            /* the next request gets "busy" */
static int sh_udcup = 1;                        /* the USB gadget up: line 227 has its name */
static unsigned long sh_ubase, sh_ulen = 0x10000, sh_upos;  /* the message pool (our own memory) */
static int sh_ppath(char *path, long pid, const char *tail);
static void sh_events(void) {
    for (int k = 0; k < sh_nev; k++) {
        if (sh_evdone[k] || sh_sec < sh_evat[k]) continue;
        sh_evdone[k] = 1;
        if (sh_evkind[k] == 3) { sh_dbusy = 1; continue; }
        if (sh_evkind[k] == 5) {
            int f = sc_real(5, (long)"/android/data/data/com.sony.scalar.dlsys.scalaralauncher/files/last_mode", 1 | SH_O_CREAT | SH_O_TRUNC, 0644, 0, 0);
            if (f >= 0) { sc_real(4, f, (long)"BLACK", 5, 0, 0); sc_real(6, f, 0, 0, 0, 0); }
            sh_s("launcher hidden\n"); continue;
        }
        if (sh_evkind[k] == 4) { sh_udcup = sh_eva[k]; sh_s("usb gadget "); sh_s(sh_udcup ? "up\n" : "down\n"); continue; }
        if (sh_evkind[k] == 1) {
            unsigned *c = sh_eva[k] == 227 ? &sh_irq227 : &sh_irq232;
            *c += (unsigned)sh_evb[k];
            sh_s("irq "); sh_d(sh_eva[k]); sh_s(" +"); sh_d(sh_evb[k]); sh_s(" = "); sh_d(*c); sh_s("\n");
        } else {
            sh_sec += (unsigned long)sh_eva[k];
            sh_dreg[0] = 0xb8; sh_dreg[1] = 0x02; sh_dreg[2] = 0x28; sh_dlast = 0xffff;
            char from[24], to[24];
            sh_ppath(from, sh_evb[k], ""); sh_ppath(to, sh_evc[k], "");
            long r = sc_real(38 /* rename */, (long)from, (long)to, 0, 0, 0);
            sh_s("suspend "); sh_d(sh_eva[k]); sh_s(" s: av-cam's thread "); sh_d(sh_evb[k]); sh_s(" -> "); sh_d(sh_evc[k]);
            sh_s(r ? " (rename failed)" : ""); sh_s(", Darwin: charger and step as after a switch-on\n");
        }
    }
}
static unsigned sh_rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }
/* an ioctl on /dev/uipc (the commands libosal_uipc uses, see native/helper/uipc.c) */
static long sh_uipc(unsigned long cmd, const unsigned *a) {
    switch (cmd) {
    case 0x80000010u: ((unsigned *)(unsigned long)a[1])[0] = (unsigned)sh_ulen; return 0;   /* the pool's size */
    case 0x8000000au: {                                                                      /* a message */
        unsigned *va = (unsigned *)(unsigned long)a[1], n = va[1];
        if (!sh_ubase) return -12;
        if (sh_upos + n + 32 > sh_ulen) sh_upos = 0;
        unsigned long m = sh_ubase + sh_upos + 16;
        sh_upos += (n + 32 + 15) & ~15u;
        *(unsigned *)(unsigned long)va[0] = (unsigned)m;
        return 0;
    }
    case 0x8000000bu: return 0;                                                              /* freed */
    case 0x80000004u: {                                                                      /* sent */
        const unsigned char *m = (const unsigned char *)(unsigned long)a[1];
        sh_s("uipc send "); sh_x(a[0], 8);
        if (a[0] == 0x007a0020u && (sh_rd32(m) & 0xfffffff0u) == 0x07000000u) {
            sh_s(" jack "); sh_d(sh_rd32(m) & 15); sh_s(" = "); sh_d(sh_rd32(m + 8));
        } else { sh_s(" "); sh_hex(m, 16); }
        sh_s(" (sender "); sh_x(sh_rd32(m - 4), 8); sh_s(")\n");
        return 0;
    }
    case 0x80000005u: {                                                                      /* sent, answered */
        unsigned char *m = (unsigned char *)(unsigned long)((const unsigned *)(unsigned long)a[1])[0];
        if (a[0] != 0x002804beu) { sh_s("uipc sync "); sh_x(a[0], 8); sh_s("\n"); return 0; }
        unsigned step = m[2] | m[3] << 8, code = m[0x1a] | m[0x1b] << 8, n = sh_rd32(m + 4) - 4;
        sh_s("darwin step "); sh_x(step, 4); sh_s(" code "); sh_x(code, 4); sh_s(" "); sh_hex(m + 0x1c, n < 16 ? n : 16);
        if (step == sh_dlast) { m[1] = 0x88; sh_s(": ignored, the same step as before\n"); return 0; }
        if (sh_dbusy) { sh_dbusy = 0; m[1] = 0x88; sh_s(": busy (another request in flight)\n"); return 0; }
        sh_dlast = step; m[1] = 1;
        for (int i = 0; i < 8; i++) m[0x10 + i] = 0;
        if ((code & 0xff) == 0xa0) {
            sh_dreg[0] = (sh_dreg[0] & 0xf8) | m[0x1c];
            sh_dreg[1] = (sh_dreg[1] & 0x30) | m[0x1d];
            sh_dreg[2] = (sh_dreg[2] & 0xf8) | m[0x1e];
        }
        if ((code & 0xff) == 0xce && sh_rd32(m + 0x1c) == 0x20002838u) { m[0x11] = sh_dreg[0]; m[0x12] = sh_dreg[1]; m[0x13] = sh_dreg[2]; }
        for (int i = 0; i < sh_ndm; i++) {
            if (sh_rd32(m + 0x1c) != sh_dma[i]) continue;
            if ((code & 0xff) == 0xcf) sh_dmv[i] = sh_rd32(m + 0x20);
            if ((code & 0xff) == 0xce) {
                unsigned v = sh_dcross && !--sh_dcross ? 0x03610361u : sh_dmv[i];
                for (int b = 0; b < 4; b++) m[0x10 + b] = (unsigned char)(v >> 8 * b);
            }
        }
        sh_s(" -> "); sh_hex(m + 0x10, 4); sh_s("\n");
        return 0;
    }
    }
    sh_s("uipc ioctl "); sh_x(cmd, 8); sh_s("?\n");
    return -22;
}
/* /proc/interrupts: the two lines the charge loop reads, with the counts as they are now */
static int sh_irqopen(void) {
    char t[400]; int n = 0;
    const char *parts[5] = {"           CPU0       CPU1       CPU2       CPU3       \n227: ",
                            "          0          0          0       GIC  f_usb20hdc_udc\n232: ",
                            "          0          0          0       GIC\n232: ",
                            "          0          0          0       GIC  fusb_usb_vbus\n", 0};
    unsigned v[2] = {sh_irq227, sh_irq232};
    for (int k = 0; k < 3; k++) {
        const char *part = k == 1 && !sh_udcup ? parts[2] : k == 2 ? parts[3] : parts[k];    /* (no name: no gadget) */
        for (const char *p = part; *p; p++) t[n++] = *p;
        if (k < 2) {
            char b[12]; int m = 0; unsigned u = v[k];
            do b[m++] = (char)('0' + u % 10); while (u /= 10);
            for (int i = m; i < 10; i++) t[n++] = ' ';
            while (m) t[n++] = b[--m];
        }
    }
    int f = sc_real(5, (long)"/test/interrupts", 1 | SH_O_CREAT | SH_O_TRUNC, 0644, 0, 0);
    if (f >= 0) { sc_real(4, f, (long)t, n, 0, 0); sc_real(6, f, 0, 0, 0, 0); }
    return sc_real(5, (long)"/test/interrupts", SH_O_RDONLY, 0, 0, 0);
}
static void sh_start(void) {
    char dropf[4][96]; unsigned dropp[4]; int ndrop = 0;
    sh_init = 1;
    sh_pid = sc_real(20 /* getpid */, 0, 0, 0, 0, 0);
    sh_mem = sc_real(5, (long)"/dev/mem", SH_O_RDWR, 0, 0, 0);
    sh_log = sc_real(5, (long)"/test/log", 1 | SH_O_CREAT | SH_O_APPEND, 0644, 0, 0);
    sh_spm = sc_real(5, (long)"/test/selfpm", SH_O_RDWR | SH_O_CREAT | SH_O_TRUNC, 0644, 0, 0);
    int f = sc_real(5, (long)"/test/shim.conf", SH_O_RDONLY, 0, 0, 0);
    long n = 0, r;
    if (f >= 0) { while (n < (long)sizeof sh_conf - 1 && (r = sc_real(3, f, (long)(sh_conf + n), sizeof sh_conf - 1 - n, 0, 0)) > 0) n += r; sc_real(6, f, 0, 0, 0, 0); }
    sh_conf[n] = 0;
    for (const char *p = sh_conf; *p; ) {
        char w[96], path[96];
        sh_word(&p, w, sizeof w);
        if (sh_eq(w, "lvflip")) sh_lvflip = 1;
        else if (sh_eq(w, "fibmap") && sh_nfm < SH_FILES) {
            sh_word(&p, path, sizeof path); sh_cpy(sh_fm[sh_nfm], path, 96);
            sh_fmbs[sh_nfm] = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            sh_fmidx[sh_nfm] = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            sh_fmn[sh_nfm++] = (unsigned)sh_hexv(&p);
        }
        else if (sh_eq(w, "snap") && sh_nsnap < 8) {
            sh_snap[sh_nsnap] = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            sh_snapn[sh_nsnap++] = (unsigned)sh_hexv(&p);
        }
        else if (sh_eq(w, "poke") && sh_npokes < SH_POKES) {
            int k = sh_npokes++;
            unsigned long s = 0; while (*p >= '0' && *p <= '9') s = s * 10 + (unsigned long)(*p++ - '0');
            sh_pokeat[k] = sh_sec + s; while (*p == ' ') p++;   /* (seconds from the start, as stop) */
            int pid = 0; while (*p >= '0' && *p <= '9') pid = pid * 10 + *p++ - '0';
            sh_pokepid[k] = pid; while (*p == ' ') p++;
            sh_pokeva[k] = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            int n = 0;
            while (n < 16 && p[0] && p[1] && p[0] != '\n' && p[0] != ' ') {     /* hex bytes, two digits each */
                char h[3] = {p[0], p[1], 0}; const char *hp = h;
                sh_pokeb[k][n++] = (unsigned char)sh_hexv(&hp); p += 2;
            }
            sh_poken[k] = n;
        }
        else if ((sh_eq(w, "irq") || sh_eq(w, "suspend") || sh_eq(w, "darwinbusy") || sh_eq(w, "udc")) && sh_nev < SH_EVS) {
            int k = sh_nev++, v[4] = {0, 0, 0, 0}, nv = sh_eq(w, "irq") ? 3 : sh_eq(w, "darwinbusy") ? 1 : sh_eq(w, "udc") ? 2 : 4;
            for (int i = 0; i < nv; i++) { while (*p == ' ') p++; while (*p >= '0' && *p <= '9') v[i] = v[i] * 10 + *p++ - '0'; }
            sh_evat[k] = sh_sec + (unsigned long)v[0];             /* (seconds from the start, as stop) */
            sh_evkind[k] = nv == 3 ? 1 : nv == 1 ? 3 : nv == 2 ? 4 : 2; sh_eva[k] = v[1]; sh_evb[k] = v[2]; sh_evc[k] = v[3];
        }
        else if (sh_eq(w, "launcherhides") && sh_nev < SH_EVS) {
            int k = sh_nev++; unsigned long s = 0; while (*p >= '0' && *p <= '9') s = s * 10 + (unsigned long)(*p++ - '0');
            sh_evat[k] = sh_sec + s; sh_evkind[k] = 5;
        }
        else if (sh_eq(w, "darwinmem") && sh_ndm < 8) {
            sh_dma[sh_ndm] = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            sh_dmv[sh_ndm++] = (unsigned)sh_hexv(&p);
        }
        else if (sh_eq(w, "darwincross")) sh_dcross = (int)sh_hexv(&p);
        else if (sh_eq(w, "droppage") && ndrop < 4) {
            sh_word(&p, dropf[ndrop], sizeof dropf[0]);
            dropp[ndrop++] = (unsigned)sh_hexv(&p);
        }
        else if (sh_eq(w, "stop")) { unsigned long s = 0; while (*p >= '0' && *p <= '9') s = s * 10 + *p++ - '0'; sh_stop = sh_sec + s; }
        else if (sh_eq(w, "file") && sh_nfiles < SH_FILES) {
            sh_word(&p, path, sizeof path); sh_cpy(sh_files[sh_nfiles], path, 96);
            sh_fbase[sh_nfiles] = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            sh_fsize[sh_nfiles] = (unsigned)sh_hexv(&p); sh_nfiles++;
        } else if (sh_eq(w, "page") && sh_npages < SH_PAGES) {
            sh_word(&p, path, sizeof path);
            int k = sh_file(path);
            unsigned pg = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
            unsigned pa = (unsigned)sh_hexv(&p);
            if (k >= 0) { sh_pfile[sh_npages] = k; sh_ppage[sh_npages] = pg; sh_ppa[sh_npages] = pa; sh_npages++; }
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    sh_udload();
    for (int i = 0; i < ndrop; i++) sh_droppage(dropf[i], dropp[i]);
    sh_fmfd = sc_real(5, (long)"/test/fibmap", SH_O_RDONLY, 0, 0, 0);
    if (sh_lvflip && sh_pread(sh_mem, &sh_lv0, 4, SH_LVREG) != 4) sh_lvflip = 0;
    sh_s("start pid "); sh_d(sh_pid); sh_s("\n");
}
/* the physical address of page pg of file k: the UI's, else the file's own place */
static unsigned sh_pa(int k, unsigned pg) {
    int lo = 0, hi = sh_npages - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (sh_pfile[m] < k || (sh_pfile[m] == k && sh_ppage[m] < pg)) lo = m + 1;
        else if (sh_pfile[m] == k && sh_ppage[m] == pg) return sh_ppa[m];
        else hi = m - 1;
    }
    return sh_fbase[k] + pg * 4096u;
}
/* a physical address for the log: a file's own place as the file and offset (its place is only run.py's choice) */
static void sh_where(unsigned long long pa) {
    for (int k = 0; k < sh_nfiles; k++)
        if (pa >= sh_fbase[k] && pa < sh_fbase[k] + ((sh_fsize[k] + 4095u) & ~4095u)) {
            sh_s(sh_files[k]); sh_s("+"); sh_x(pa - sh_fbase[k], 8); return;
        }
    sh_x(pa, 8);
}
static void sh_logmem(const char *what, unsigned long long pa, const unsigned char *b, long n) {
    sh_s(what); sh_s(" "); sh_where(pa); sh_s(" "); sh_d(n); sh_s(" "); sh_hex(b, n); sh_s("\n");
}
/* virtual address va of process pid -> physical, from its pagemap (the capture's); 0 if not there */
static int sh_ppath(char *path, long pid, const char *tail) {   /* "/proc/<pid><tail>" */
    const char *s = "/proc/"; int k = 0; char d[12]; int n = 0; unsigned long v = pid;
    while (*s) path[k++] = *s++;
    do d[n++] = '0' + v % 10; while (v /= 10);
    while (n) path[k++] = d[--n];
    while (*tail) path[k++] = *tail++;
    path[k] = 0;
    return k;
}
static unsigned sh_v2p(int pid, unsigned va) {
    char path[40]; sh_ppath(path, pid, "/pagemap");
    int f = sc_real(5, (long)path, SH_O_RDONLY, 0, 0, 0);
    if (f < 0) return 0;
    unsigned char e[8];
    long r = sh_pread(f, e, 8, (unsigned long long)(va >> 12) * 8);
    sc_real(6, f, 0, 0, 0, 0);
    if (r != 8 || !(e[7] & 0x80)) return 0;
    unsigned pfn = e[0] | e[1] << 8 | e[2] << 16 | (unsigned)e[3] << 24;
    return pfn << 12 | (va & 4095);
}
/* a page of process pid that isn't in RAM (the capture's pagemap): faulted in as the kernel does for /proc/PID/mem,
 * as the process's own copy (its file's bytes for a file mapping, zeros for an anonymous one), in a page of its own
 * from SH_FAULTS on (the next free one counted in /test/faults), its pagemap entry written: its physical address,
 * else 0 (not in a mapping) */
#define SH_FAULTS 0xbe000000u
static unsigned sh_fault(int pid, unsigned va) {
    static char m[16384];
    char path[40]; sh_ppath(path, pid, "/maps");
    int f = sc_real(5, (long)path, SH_O_RDONLY, 0, 0, 0);
    if (f < 0) return 0;
    long n = 0, r;
    while (n < (long)sizeof m - 1 && (r = sc_real(3, f, (long)(m + n), sizeof m - 1 - n, 0, 0)) > 0) n += r;
    sc_real(6, f, 0, 0, 0, 0);
    m[n] = 0;
    unsigned pg = va & ~4095u;
    for (const char *p = m; *p; ) {
        unsigned s = (unsigned)sh_hexv(&p); if (*p == '-') p++;
        unsigned e = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
        char perms[8]; sh_word(&p, perms, sizeof perms);
        unsigned off = (unsigned)sh_hexv(&p); while (*p == ' ') p++;
        char dev[16], ino[16], file[96]; sh_word(&p, dev, sizeof dev); sh_word(&p, ino, sizeof ino);
        file[0] = 0; if (*p == '/') sh_word(&p, file, sizeof file);
        while (*p && *p != '\n') p++;
        if (*p) p++;
        if (pg < s || pg >= e) continue;
        static unsigned char b[4096];
        for (int i = 0; i < 4096; i++) b[i] = 0;
        if (file[0]) {
            int h = sc_real(5, (long)file, SH_O_RDONLY, 0, 0, 0);
            if (h >= 0) { sh_pread(h, b, 4096, (unsigned long long)off + (pg - s)); sc_real(6, h, 0, 0, 0, 0); }
        }
        int c = sc_real(5, (long)"/test/faults", SH_O_RDWR | SH_O_CREAT, 0644, 0, 0);
        unsigned k = 0;
        if (c < 0) return 0;
        sh_pread(c, &k, 4, 0);
        unsigned pa = SH_FAULTS + k * 4096u;
        k++; sh_pwrite(c, &k, 4, 0); sc_real(6, c, 0, 0, 0, 0);
        sh_pwrite(sh_mem, b, 4096, pa);
        unsigned char ent[8] = {(unsigned char)(pa >> 12), (unsigned char)(pa >> 20), (unsigned char)(pa >> 28), 0, 0, 0, 0, 0x80};
        sh_ppath(path, pid, "/pagemap");
        int pm = sc_real(5, (long)path, SH_O_RDWR, 0, 0, 0);
        if (pm >= 0) { sh_pwrite(pm, ent, 8, (unsigned long long)(pg >> 12) * 8); sc_real(6, pm, 0, 0, 0, 0); }
        sh_s("fault "); sh_d(pid); sh_s(" "); sh_x(pg, 8); sh_s(" "); sh_s(file[0] ? file : "(anonymous)"); sh_s("\n");
        return pa | (va & 4095);
    }
    return 0;
}
/* /proc/<pid>/mem: read or write n bytes at va, page by page through /dev/mem */
static long sh_pmem(int pid, unsigned long long va, unsigned char *b, long n, int wr) {
    long done = 0;
    while (done < n) {
        unsigned a = (unsigned)(va + done), pa = sh_v2p(pid, a);
        if (!pa) pa = sh_fault(pid, a);
        long c = 4096 - (a & 4095); if (c > n - done) c = n - done;
        if (!pa) return done ? done : -5;      /* EIO, as the kernel for a page that isn't there */
        if (wr) { sh_s("pmem "); sh_d(pid); sh_s(" "); sh_x(a, 8); sh_s(" "); sh_d(c); sh_s(" "); sh_hex(b + done, c); sh_s("\n"); }
        long r = wr ? sh_pwrite(sh_mem, b + done, c, pa) : sh_pread(sh_mem, b + done, c, pa);
        if (r != c) return done ? done : -5;
        done += c;
    }
    return done;
}
static int sh_procpid(const char *p, const char *tail) {     /* "/proc/<pid><tail>": pid, else -1 */
    if (!sh_pre(p, "/proc/")) return -1;
    p += 6; int pid = 0, n = 0;
    if (sh_pre(p, "self")) { pid = sh_pid; p += 4; n = 1; }
    else while (*p >= '0' && *p <= '9') { pid = pid * 10 + *p++ - '0'; n++; }
    return n && sh_eq(p, tail) ? pid : -1;
}
static void sh_tick(unsigned long s, unsigned long ns) {
    sh_ns += ns; while (sh_ns >= 1000000000ul) { sh_ns -= 1000000000ul; sh_sec++; }
    sh_sec += s;
    sh_events();
    for (int k = 0; k < sh_npokes; k++)
        if (!sh_poked[k] && sh_sec >= sh_pokeat[k]) {
            sh_poked[k] = 1;
            sh_s("poke "); sh_d(sh_pokepid[k]); sh_s(" "); sh_x(sh_pokeva[k], 8); sh_s("\n");
            if (!sh_pokepid[k]) sh_pwrite(sh_mem, sh_pokeb[k], sh_poken[k], sh_pokeva[k]);
            else sh_pmem(sh_pokepid[k], sh_pokeva[k], sh_pokeb[k], sh_poken[k], 1);
        }
    if (sh_lvflip) {                            /* the live view: a new frame every 33 ms */
        unsigned ms = (unsigned)sh_sec * 1000u + (unsigned)sh_ns / 1000000u;
        if (ms - sh_lvms >= 33) {
            sh_lvms = ms; sh_lvk ^= 1;
            unsigned v = sh_lvk ? sh_lv0 ^ 0x00100000u : sh_lv0;
            sh_pwrite(sh_mem, &v, 4, SH_LVREG);
        }
    }
    if (!sh_stopped && sh_sec >= sh_stop) {
        sh_stopped = 1;
        sh_s("stop (SIGTERM)\n");
        for (int i = 0; i < sh_nsnap; i++) {      /* the screen as it is now */
            char path[32]; const char *pre = "/test/snap-"; int k = 0;
            while (*pre) path[k++] = *pre++;
            for (int b = 28; b >= 0; b -= 4) path[k++] = "0123456789abcdef"[sh_snap[i] >> b & 15];
            path[k] = 0;
            int f = sc_real(5, (long)path, 1 | SH_O_CREAT | SH_O_TRUNC, 0644, 0, 0);
            static unsigned char buf[65536];
            for (unsigned o = 0; f >= 0 && o < sh_snapn[i]; o += sizeof buf) {
                long c = sh_snapn[i] - o < sizeof buf ? (long)(sh_snapn[i] - o) : (long)sizeof buf;
                if (sh_pread(sh_mem, buf, c, sh_snap[i] + o) != c) break;
                sc_real(4, f, (long)buf, c, 0, 0);
            }
            if (f >= 0) sc_real(6, f, 0, 0, 0, 0);
        }
        sc_real(37 /* kill */, sh_pid, 15, 0, 0, 0);
    }
    if (sh_sec >= sh_stop + 600) { sh_s("stop: still running 600 s after SIGTERM\n"); sc_real(248 /* exit_group */, 99, 0, 0, 0, 0); }
}
static void sh_time(long *ts, int realtime) { ts[0] = (long)(sh_sec + (realtime ? sh_rt0 : 0)); ts[1] = (long)sh_ns; }

/* mmap2 of a file, MAP_SHARED: the file's pages from /dev/mem */
static long sh_mapfile(long addr, long len, long prot, long flags, int f, long pgoff) {
    int k = f >= 0 && f < SH_FD ? sh_file(sh_fpath[f]) : -1;
    if (k < 0 || addr) return sc6_real(192, addr, len, prot, flags, f, pgoff);
    long np = (len + 4095) / 4096;
    long base = sc6_real(192, 0, np * 4096, 0 /* PROT_NONE */, 0x22 /* MAP_PRIVATE | MAP_ANONYMOUS */, -1, 0);
    if ((unsigned long)base >= (unsigned long)-4095L) return base;
    for (long i = 0; i < np; ) {
        unsigned pa = sh_pa(k, pgoff + i); long run = 1;
        while (i + run < np && sh_pa(k, pgoff + i + run) == pa + run * 4096u) run++;
        long m = sc6_real(192, base + i * 4096, run * 4096, prot, 0x11 /* MAP_SHARED | MAP_FIXED */, sh_mem, pa >> 12);
        if ((unsigned long)m >= (unsigned long)-4095L) { sc_real(91, base, np * 4096, 0, 0, 0); return m; }
        for (long j = 0; j < run; j++) {                /* /proc/<self>/pagemap: present, file page, the frame */
            unsigned long long e = 1ull << 63 | 1ull << 61 | ((pa >> 12) + j);
            sh_pwrite(sh_spm, &e, 8, (unsigned long long)((base >> 12) + i + j) * 8);
        }
        i += run;
    }
    if (sh_nmap < SH_MAPS) { sh_mbase[sh_nmap] = (unsigned long)base; sh_mlen[sh_nmap] = (unsigned long)(np * 4096); sh_mfile[sh_nmap++] = k; }
    return base;
}
/* "droppage": page pg of the file at path back to the file's own bytes, wherever it is */
static void sh_droppage(const char *path, unsigned pg) {
    static unsigned char b[4096];
    int k = sh_file(path), f = k >= 0 ? sc_real(5, (long)path, SH_O_RDONLY, 0, 0, 0) : -1;
    if (f < 0) return;
    long r = sh_pread(f, b, 4096, (unsigned long long)pg * 4096);
    if (r < 0) r = 0;
    for (long i = r; i < 4096; i++) b[i] = 0;
    sh_pwrite(sh_mem, b, 4096, sh_pa(k, pg));
    sc_real(6, f, 0, 0, 0, 0);
    sh_s("droppage "); sh_s(path); sh_s(" "); sh_d((long)pg); sh_s("\n");
}
/* drop_caches: every file page that isn't mapped (by the UI: its pages are the "page" lines; by us: sh_mfile) back
 * to the file's own bytes (the fake camera's files are the flash) */
static void sh_drop(void) {
    static unsigned char b[4096];
    unsigned n = 0;
    for (int k = 0; k < sh_nfiles; k++) {
        int mapped = 0;
        for (int m = 0; m < sh_nmap; m++) if (sh_mfile[m] == k) mapped = 1;
        if (mapped) continue;
        int f = sc_real(5, (long)sh_files[k], SH_O_RDONLY, 0, 0, 0);
        if (f < 0) continue;
        for (unsigned pg = 0; pg * 4096u < sh_fsize[k]; pg++) {
            if (sh_pa(k, pg) != sh_fbase[k] + pg * 4096u) continue;    /* the UI's: mapped, stays */
            long r = sh_pread(f, b, 4096, (unsigned long long)pg * 4096);
            if (r < 0) r = 0;
            for (long i = r; i < 4096; i++) b[i] = 0;
            sh_pwrite(sh_mem, b, 4096, sh_fbase[k] + pg * 4096u);
            n++;
        }
        sc_real(6, f, 0, 0, 0, 0);
    }
    sh_s("drop_caches: "); sh_d((long)n); sh_s(" pages from the files\n");
}

long sc6(long n, long a, long b, long c, long d, long e, long f);
long sc(long n, long a, long b, long c, long d, long e) {
    if (!sh_init) sh_start();
    switch (n) {
    case 5: {                                   /* open */
        const char *p = (const char *)a; int r, kind = 0, pid = -1;
        if (sh_procpid(p, "/pagemap") == sh_pid) r = sc_real(5, (long)"/test/selfpm", SH_O_RDONLY, 0, 0, 0);
        else if ((pid = sh_procpid(p, "/mem")) >= 0) { r = sc_real(5, (long)"/test/null", SH_O_RDONLY | SH_O_CREAT, 0644, 0, 0); kind = 2; }
        else if (sh_eq(p, "/proc/sys/vm/drop_caches")) { r = sc_real(5, (long)"/test/null", SH_O_RDONLY | SH_O_CREAT, 0644, 0, 0); kind = 3; }
        else if (sh_eq(p, "/proc/udm/udate") && sh_udat >= 0) r = sh_udopen();
        else if (sh_eq(p, "/dev/alarm")) { r = sc_real(5, (long)"/test/null", SH_O_RDONLY | SH_O_CREAT, 0644, 0, 0); kind = 4; }
        else if (sh_eq(p, "/dev/uipc")) { r = sc_real(5, (long)"/test/null", SH_O_RDONLY | SH_O_CREAT, 0644, 0, 0); kind = 5; }
        else if (sh_eq(p, "/proc/interrupts")) r = sh_irqopen();
        else {
            r = sc_real(5, a, b, c, 0, 0);
            if (sh_eq(p, "/dev/mem") || sh_eq(p, "/dev/stream")) kind = 1;
        }
        if (r >= 0 && r < SH_FD) { sh_kind[r] = kind; sh_mpid[r] = pid; sh_moff[r] = 0; sh_cpy(sh_fpath[r], p, 96); }
        return r;
    }
    case 6: if (a >= 0 && a < SH_FD) { sh_kind[a] = 0; sh_fpath[a][0] = 0; } return sc_real(6, a, 0, 0, 0, 0);
    case 3:                                     /* read */
        if (a >= 0 && a < SH_FD && sh_kind[a] == 2) {
            long r = sh_pmem(sh_mpid[a], sh_moff[a], (unsigned char *)b, c, 0);
            if (r > 0) sh_moff[a] += r;
            return r;
        }
        break;
    case 4:                                     /* write */
        if (a >= 0 && a < SH_FD && sh_kind[a] == 2) {
            long r = sh_pmem(sh_mpid[a], sh_moff[a], (unsigned char *)b, c, 1);
            if (r > 0) sh_moff[a] += r;
            return r;
        }
        if (a >= 0 && a < SH_FD && sh_kind[a] == 3) { sh_s("drop_caches "); sh_w((const char *)b, c); sh_s("\n"); sh_drop(); return c; }
        if (a >= 0 && a < SH_FD && sh_kind[a] == 1) {
            unsigned long long pos; sh_llseek(a, 0, 1, &pos);
            sh_logmem(sh_eq(sh_fpath[a], "/dev/stream") ? "stream" : "mem", pos, (const unsigned char *)b, c);
        }
        break;
    case 140:                                   /* _llseek */
        if (a >= 0 && a < SH_FD && sh_kind[a] == 2) {
            unsigned long long off = (unsigned long long)(unsigned long)b << 32 | (unsigned long)c;
            if (e == 1) off += sh_moff[a];
            sh_moff[a] = off; if (d) *(unsigned long long *)d = off;
            return 0;
        }
        break;
    case 91:                                    /* munmap: one of our file mappings ends */
        for (int m = 0; m < sh_nmap; m++) if (sh_mbase[m] == (unsigned long)a) {
            sh_nmap--; sh_mbase[m] = sh_mbase[sh_nmap]; sh_mlen[m] = sh_mlen[sh_nmap]; sh_mfile[m] = sh_mfile[sh_nmap]; break;
        }
        break;
    case 150: return 0;                         /* mlock: the pages are /dev/mem's anyway */
    case 219: {                                 /* mincore: all there */
        unsigned char *v = (unsigned char *)c; for (long i = 0; i < (b + 4095) / 4096; i++) v[i] = 1; return 0;
    }
    case 162: {                                 /* nanosleep: no waiting, the clock moves on */
        const long *t = (const long *)a; sh_tick(t[0], t[1]); return 0;
    }
    case 263: {                                 /* clock_gettime */
        sh_tick(0, 100000); sh_time((long *)b, a == 0 /* CLOCK_REALTIME */);
        return 0;
    }
    case 78: {                                  /* gettimeofday */
        sh_tick(0, 100000); long ts[2]; sh_time(ts, 1);
        if (a) { ((long *)a)[0] = ts[0]; ((long *)a)[1] = ts[1] / 1000; }
        if (b) { ((int *)b)[0] = 0; ((int *)b)[1] = 0; }
        return 0;
    }
    case 79: {                                  /* settimeofday */
        sh_s("settimeofday "); sh_d(a ? ((const long *)a)[0] : -1); sh_s("\n"); return 0;
    }
    case 195: {                                 /* stat64 of /proc/<pid>/: its owner from /test/uid-<pid>, if there */
        long r = sc_real(195, a, b, 0, 0, 0);
        int pid = sh_procpid((const char *)a, "/");
        if (r == 0 && pid >= 0) {
            char path[32], t[12] = {0}; const char *q = "/test/uid-"; int k = 0;
            while (*q) path[k++] = *q++;
            for (const char *s = (const char *)a + 6; *s >= '0' && *s <= '9'; ) path[k++] = *s++;
            path[k] = 0;
            int f = sc_real(5, (long)path, SH_O_RDONLY, 0, 0, 0);
            if (f >= 0) {
                unsigned u = 0;
                sc_real(3, f, (long)t, sizeof t - 1, 0, 0); sc_real(6, f, 0, 0, 0, 0);
                for (const char *s = t; *s >= '0' && *s <= '9'; s++) u = u * 10 + (unsigned)(*s - '0');
                ((unsigned *)b)[6] = u;
            }
        }
        return r;
    }
    case 37:                                    /* kill: only ever ourselves; the others are logged */
        if (a == sh_pid || a == 0) break;
        sh_s("kill "); sh_d(a); sh_s(" "); sh_d(b); sh_s("\n");
        { char path[40]; sh_ppath(path, a, "");
          int f = sc_real(5, (long)path, 0200000 /* O_DIRECTORY */, 0, 0, 0);
          if (f < 0) return -3;                 /* ESRCH */
          sc_real(6, f, 0, 0, 0, 0); return 0; }
    case 54:                                    /* ioctl */
        if (a >= 0 && a < SH_FD && sh_kind[a] == 5) return sh_uipc((unsigned long)b, (const unsigned *)c);
        if ((b == 1 /* FIBMAP */ || b == 2 /* FIGETBSZ */) && a >= 0 && a < SH_FD) {
            int k = 0; while (k < sh_nfm && !sh_eq(sh_fm[k], sh_fpath[a])) k++;
            if (k < sh_nfm) {
                int *v = (int *)c;
                if (b == 2) { *v = (int)sh_fmbs[k]; return 0; }
                unsigned blk = 0;
                if (*v < 0 || (unsigned)*v >= sh_fmn[k] ||
                    sh_pread(sh_fmfd, &blk, 4, (unsigned long long)(sh_fmidx[k] + (unsigned)*v) * 4) != 4) return -22;
                *v = (int)blk; return 0;
            }
        }
        sh_s("ioctl "); sh_s(a >= 0 && a < SH_FD ? sh_fpath[a] : "?"); sh_s(" "); sh_x((unsigned long)b, 8); sh_s("\n");
        if (a >= 0 && a < SH_FD && sh_kind[a] == 4) return 0;
        return -25;                             /* ENOTTY (FIBMAP and the like: not in the fake camera) */
    }
    return sc_real(n, a, b, c, d, e);
}
long sc6(long n, long a, long b, long c, long d, long e, long f) {
    if (!sh_init) sh_start();
    if (n == 192 && (d & 0x0f) == 1 /* MAP_SHARED */ && e >= 0 && e < SH_FD && !sh_kind[e]) return sh_mapfile(a, b, c, d, e, f);
    if (n == 192 && e >= 0 && e < SH_FD && sh_kind[e] == 5) {         /* /dev/uipc's pool: memory of our own */
        long m = sc6_real(192, 0, b, 3, 0x22 /* MAP_PRIVATE | MAP_ANONYMOUS */, -1, 0);
        if ((unsigned long)m < 0xfffff000ul) { sh_ubase = (unsigned long)m; sh_ulen = (unsigned long)b; sh_upos = 0; }
        return m;
    }
    return sc6_real(n, a, b, c, d, e, f);
}
