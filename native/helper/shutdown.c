/* shutdown.c: the shutdown screen: the cave in the UI that holds the switch-off, the picture, its decoder thread. */
#include "a7hacks.h"

/* ---- the shutdown screen (A7HACKS.INI shutdown; the OSD loop does it) ----
 * At a switch-off, a picture of the owner's (SHUTDOWN.GIF, animated, or SHUTDOWN.PNG, which the app makes into
 * SDPIC: ShutdownPicture; an animation loops) for
 * `shutdown` seconds, then the camera goes off as usual. Sony's UI is held meanwhile, by a cave of ours
 * (native/shutdown.S, 88 bytes) in the unused tail of libObj.so's code mapping in the UI process (im.elf), called
 * from M_ROOT's ActionHandleToPowerOffEvent (libObj 0x5b12e0) in place of its call at 0x5b1328 (bl 0x387aec), which
 * comes before the off reason goes anywhere (the "setCautionOffFactor()" line in Sony's print buffer, the display's
 * blanking). For factors 7, 8, 9 (OFF_BY_KEY: the power switch; OFF_BY_APO1/2: auto power-off; never a battery,
 * heat or error one) it sets req (the factor) and ack = 0, two words in libObj's unused .bss tail (0xff33c0), and
 * looks at ack every 10-20 ms: 1 = we show, wait on (at most ~600 rounds); 2 = go on; still 0 after ~10 rounds =
 * nobody there (so a switch-off without this loop is ~0.1-0.2 s later). Written through /proc/PID/mem (the UI's own
 * copy of those pages, not the page cache), and only when the UI's memory holds what we expect (FNV-1a of the
 * action, the start of the function it calls, and the cave's place: SD_FNV*); the call goes back to Sony's when the
 * loop ends. Measured 2026-12-14 (test tools, LCD and EVF): during the hold the display runs on and Sony's UI doesn't
 * draw; after it, Sony's own switch-off turns the display's layers off (0xf3440144 bits 0-1) ~0.3 s later. So the
 * picture stays until then, and both buffers are cleared to transparent after (nothing left for the next
 * switch-on). Where the picture isn't opaque (PNG or GIF transparency) it is blended over Sony's OSD as it was when
 * the hold began (sdsnapshot, sdcompose). Our clock and toasts go on over the picture (Peter likes the clock there). */
#define SD_FUNC 0x5b12e0u                         /* libObj.so 4.01 */
#define SD_FUNCN 0x134u
#define SD_SITE 0x5b1328u
#define SD_ORIG 0x387aecu
#define SD_CAVE 0xed62a0u
#define SD_FNVFUNC 0xc55facafu                    /* the action with Sony's call in it */
#define SD_FNVORIG 0x3716a8e8u                    /* 32 bytes at 0x387aec */
#define SD_FNVCAVE 0xa9f1b3c8u                    /* the cave's 88 bytes as the file has them (a copy of .data's start) */
static const u8 sdbl[4] = {0xd6, 0xf5, 0xe0, 0xfb};
static const u8 sdour[4] = {0x24, 0xf1, 0xba, 0xdf};   /* bl 0x387aec, bl cave */
/* native/shutdown.S, linked at 0xed62a0 (see there) */
static const u8 sdcave[88] = {
    0xbf, 0xb5, 0x62, 0x68, 0x12, 0x4b, 0x01, 0x20, 0x90, 0x40, 0x18, 0x42, 0x17, 0xd0, 0x11, 0x4d, 0x7d, 0x44,
    0x00, 0x21, 0x69, 0x60, 0x2a, 0x60, 0x00, 0x23, 0x0b, 0xa0, 0x00, 0x21, 0xa2, 0x27, 0x00, 0xdf, 0x01, 0x33,
    0x69, 0x68, 0x02, 0x29, 0x07, 0xd0, 0x00, 0x29, 0x02, 0xd1, 0x0a, 0x2b, 0x03, 0xd2, 0xf2, 0xe7, 0xb3, 0xf5,
    0x16, 0x7f, 0xef, 0xd3, 0x00, 0x21, 0x29, 0x60, 0xbd, 0xe8, 0xbf, 0x40, 0xb1, 0xf4, 0x03, 0x9c, 0x00, 0xbf,
    0x00, 0x00, 0x00, 0x00, 0x80, 0x96, 0x98, 0x00, 0x80, 0x03, 0x00, 0x00, 0x0c, 0xd1, 0x11, 0x00};
/* the picture (SDPIC, mapped): one 640 x 480 RGBA4444 frame (SHUTDOWN.PNG), or SHUTDOWN.GIF itself, decoded here
 * frame by frame when each is due (all its frames made beforehand took 24 MB of RAM for 40 of them: tmpfs can't be
 * paged out, the camera's code was, and its UI got slow, 2026-12-16). sdf.ms: each frame's time (ms), sd.loop the
 * whole loop's; sd.cur: the frame in the OSD now (640 x 480 RGBA4444, two pixels a word), sd.curi its number */
static const u32 *sdfr;
struct sdstate sd = {.curi = -1, .fd = -1};
struct sdframes sdf;
static u32 sdcode;
static u32 sdcodeend;
static int sddata;
/* N bytes at A in the UI's memory (sd.fd), read or written; 0 done */
int sdrw(u32 a, void *b, int n, int wr) {
    unsigned long long res;
    if (sc(SYS_LLSEEK, sd.fd, 0, (long)a, (long)&res, 0) < 0) return -1;
    return sc(wr ? SYS_WRITE : SYS_READ, sd.fd, (long)b, n, 0, 0) == n ? 0 : -1;
}
/* libObj.so's code mapping in the UI (the first executable one) and whether SD_DATA is in a writable one */
static void sdline(const struct mapline *m) {
    const char *p = m->path; int n = m->n;
    if (!sdcode && m->x == 'x' && n >= 10 && starts(p + n - 10, 10, "/libObj.so")) { sdcode = m->s; sdcodeend = m->e; }
    if (sdcode && m->w == 'w' && m->s <= sdcode + SD_DATA && sdcode + SD_DATA + 8 <= m->e) sddata = 1;
}
static int sdmaps(int pid) {
    sdcode = sdcodeend = 0; sddata = 0;
    return eachmap(pid, sdline);
}
/* the picture from SDPIC (ShutdownPicture): "A7SD" and one 640 x 480 RGBA4444 frame, or "A7SG" and SHUTDOWN.GIF as
 * it is; mapped, read only; 1 there */
int sdload(void) {
    int f = sc(SYS_OPEN, (long)SDPIC, 0, 0, 0, 0);
    if (f < 0) return 0;
    u8 m[4];
    long size = 0;
    int ok = sc(SYS_READ, f, (long)m, 4, 0, 0) == 4 && m[0] == 'A' && m[1] == '7' && m[2] == 'S' && (m[3] == 'D' || m[3] == 'G');
    if (ok) size = sc(19 /* lseek */, f, 0, 2 /* SEEK_END */, 0, 0);
    if (ok && m[3] == 'D' && size != 4 + OSDLEN) ok = 0;
    if (ok && m[3] == 'G' && (size < 4 + 13 || size > 16 << 20)) ok = 0;
    long mp = ok ? sc6(SYS_MMAP2, 0, size, 1 /* PROT_READ */, 2 /* MAP_PRIVATE */, f, 0) : -1;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (!ok || (unsigned long)mp >= 0xfffff000ul) return 0;
    u32 sum = 0; const volatile u8 *b = (const volatile u8 *)mp;   /* every page there: read through once */
    for (long i = 0; i < size; i += 4096) sum += b[i];
    (void)sum;
    /* our own frame buffers' pages too, now and not at the first switch-off (where the faults for them made the
     * first frames take ~twice as long, 2026-12-18): ~1.2 MB, which that switch-off would take anyway */
    for (u32 i = 0; i < OSDW * OSDH / 2; i += 1024) { ((volatile u32 *)sdf.snap)[i] = 0; ((volatile u32 *)sdf.comp)[i] = 0; }
    sd.gif = m[3] == 'G';
    if (!sd.gif) { sdfr = (const u32 *)(mp + 4); sd.n = 1; sdf.ms[0] = sd.loop = 1000; sd.cur = sdfr; sd.curi = 0; return 1; }
    gif.d = (const u8 *)(mp + 4); gif.n = (u32)size - 4;
    return gscan();
}
/* frame I into sd.cur (a GIF: decoded on from the one shown, from the start when it went round) */
void sdgo(int i) {
    if (!sd.gif) return;
    if (sd.curi < 0 || i < sd.curi) { greset(); sd.curi = -1; }
    while (sd.curi < i) { if (!gstep()) break; sd.curi++; }
    if (sd.curi < 0) sd.curi = 0;
    if (gif.direct) sd.cur = gif.cvw;                  /* the picture is the frame */
    else { grender(); sd.cur = gif.raw; }
}
/* ours in, in UI process PID: "ready", "nopicture" (nothing written), or "error-WHAT" (nothing written, or only
 * what was ours already) */
const char *sdin(int pid) {
    if (!sdload()) return "nopicture";
    if (sdmaps(pid) < 0 || !sdcode || sdcodeend < sdcode + SD_CAVE + sizeof sdcave || !sddata) return "error-maps";
    char path[40]; procpath(path, pid, "mem");
    sd.fd = sc(SYS_OPEN, (long)path, 2 /* O_RDWR */, 0, 0, 0);
    if (sd.fd < 0) return "error-mem";
    sd.base = sdcode;
    static u8 f[SD_FUNCN]; u8 g[32], c[sizeof sdcave];
    const char *e = 0;
    int ours = 0, in = 0;
    if (sdrw(sd.base + SD_FUNC, f, SD_FUNCN, 0) || sdrw(sd.base + SD_ORIG, g, 32, 0) || sdrw(sd.base + SD_CAVE, c, sizeof c, 0)) e = "error-read";
    if (!e) {
        u8 *site = f + (SD_SITE - SD_FUNC);
        ours = same(site, sdour, 4);
        if (!ours && !same(site, sdbl, 4)) e = "error-call";
        for (int i = 0; i < 4; i++) site[i] = sdbl[i];
        in = same(c, sdcave, sizeof c);
        if (!e && (fnv(f, SD_FUNCN) != SD_FNVFUNC || fnv(g, 32) != SD_FNVORIG)) e = "error-libObj";
        if (!e && !in && (ours || fnv(c, sizeof c) != SD_FNVCAVE)) e = "error-cave";
    }
    u32 z[2] = {0, 0};
    if (!e && !in && (sdrw(sd.base + SD_CAVE, (void *)sdcave, sizeof sdcave, 1) || sdrw(sd.base + SD_CAVE, c, sizeof c, 0) || !same(c, sdcave, sizeof c))) e = "error-write";
    if (!e && sdrw(sd.base + SD_DATA, z, 8, 1)) e = "error-write";
    u8 b[4];
    if (!e && !ours && (sdrw(sd.base + SD_SITE, (void *)sdour, 4, 1) || sdrw(sd.base + SD_SITE, b, 4, 0) || !same(b, sdour, 4))) e = "error-write";
    if (e) { sc(SYS_CLOSE, sd.fd, 0, 0, 0, 0); sd.fd = -1; return e; }
    return "ready";
}
/* Sony's call back (the cave stays: unused) */
void sdout(void) {
    if (sd.fd < 0) return;
    u8 b[4];
    if (sdrw(sd.base + SD_SITE, b, 4, 0) == 0 && same(b, sdour, 4)) sdrw(sd.base + SD_SITE, (void *)sdbl, 4, 1);
    sc(SYS_CLOSE, sd.fd, 0, 0, 0, 0);
    sd.fd = -1;
}
/* one word of a frame that isn't two opaque pixels (W) over Sony's OSD (S): an opaque pixel as it is, a transparent
 * one Sony's, and only one in between (SHUTDOWN.PNG's soft edges) blended. Alpha 0 or 15 in both: a mask (alpha *
 * 0x1111: 0 or 0xffff) and no branch per pixel: a dissolve's pixels are opaque or not at random, and the branches
 * that guessed wrong cost such a frame 7 to 25% (camera, live view, 2026-12-18; most of the rest is reading S) */
static inline u32 sdmix(u32 w, u32 s) {
    u32 a = w & 0x000f000fu;
    if (!((a + 0x00010001u) & 0x000e000eu)) { u32 m = a * 0x1111u; return (w & m) | (s & ~m); }
    u32 n = 0;
    for (int h = 0; h < 32; h += 16) {
        u16 f = (u16)(w >> h), d = (u16)(s >> h);
        n |= (u32)((f & 15) == 15 ? f : !(f & 15) ? d : overf(f, d)) << h;
    }
    return n;
}
/* which 32 pixels of sdf.snap are all 0: Sony's OSD is mostly empty (live view with the grid: 68% of them,
 * 2026-12-18; whole rows only 16 of 480), and there a frame's transparent pixels are simply 0 */
void sdclearmap(void) {
    for (u32 c = 0; c < OSDW * OSDH / 32; c++) {
        u32 o = 0;
        for (u32 i = c * 16; i < c * 16 + 16; i++) o |= sdf.snap[i];
        sdf.clear[c] = !o;
    }
}
/* where the picture isn't opaque it goes over Sony's OSD as it was when the hold began (sdf.snap; Sony's UI doesn't
 * draw during the hold): row Y of sdf.comp, the frame as painted. Where sdf.snap is all 0 (sdf.clear), it isn't
 * read: reading it was most of what a frame not all opaque (a dissolve) cost more than an opaque one */
void sdblendrow(u32 y) {
    const u32 *c = sd.cur;
    for (u32 i = y * (OSDW / 2), e = i + OSDW / 2; i < e; i += 16) {
        if (sdf.clear[i / 16]) { for (u32 k = i; k < i + 16; k++) sdf.comp[k] = sdmix(c[k], 0); continue; }
        for (u32 k = i; k < i + 16; k++) {
            u32 w = c[k];
            sdf.comp[k] = (w & 0x000f000fu) == 0x000f000fu ? w : sdmix(w, sdf.snap[k]);   /* both opaque: as is */
        }
    }
}
void sdcompose(void) { for (u32 y = 0; y < OSDH; y++) sdblendrow(y); }
void cpw(volatile u32 *d, const volatile u32 *s, u32 n) { for (u32 i = 0; i < n; i++) d[i] = s[i]; }
void cpb(volatile u32 *d, const volatile u32 *s, u32 n) {    /* n: a multiple of 8 */
    __asm__ volatile("1: ldmia %1!, {r3, r4, r5, r6, r7, r8, r9, r10}\n\tstmia %0!, {r3, r4, r5, r6, r7, r8, r9, r10}\n\tsubs %2, %2, #8\n\tbne 1b"
        : "+r"(d), "+r"(s), "+r"(n) : : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "memory", "cc");
}
/* Sony painted over it? ~64 words, in rows 160..319 only: our clock and toasts are above and below (taking them
 * for Sony's made the two repaint each other in turn: the clock flickered). WHOLE: every row's band, for an Android app
 * (no clock or toast of ours over those), which may draw only a part, and may still be drawing while we paint */
int sddamaged(const volatile u16 *ob, int whole) {
    const volatile u32 *o = (const volatile u32 *)ob;
    for (u32 i = whole ? 0 : 160 * OSDW / 2, e = (whole ? OSDH : 320) * OSDW / 2; i < e; i += 797) if (o[i] != sdf.comp[i]) return 1;
    return 0;
}
static const u32 sdzero[OSDW / 2];
void sdclear(volatile u16 *ob) { volatile u32 *o = (volatile u32 *)ob; for (u32 y = 0; y < OSDH; y++) cpb(o + y * (OSDW / 2), sdzero, OSDW / 2); }

/* ---- the shutdown screen's decoder thread ----
 * A GIF frame costs ~42 ms to decode and ~15-35 ms to blend and paint (in live view, 2026-12-16): one after the other
 * that's ~13 fps. So a thread of ours (on another of the 4 cores) decodes, always one frame ahead, and hands each
 * frame over in sdf.slot; the loop blends and paints it meanwhile. sdq: the frame waiting there (-1: none; the loop
 * takes it and sets -1), sdqg the generation it belongs to (a reset at the end of a hold: the thread starts again
 * at frame 0, which is ready long before the next switch-off). The thread waits on a futex (sdqseq) when there is
 * nothing to do. */
#define SYS_CLONE 120
#define SYS_FUTEX 240
static volatile int sdq = -1;
static volatile int sdqquit;
static volatile int sdqgone;
static volatile u32 sdqseq;
static volatile u32 sdqg;
static u8 sdstack[65536] __attribute__((aligned(16)));
static void dmb(void) { __asm__ volatile("dmb" ::: "memory"); }
void sdpoke(void) { dmb(); sdqseq++; sc(SYS_FUTEX, (long)&sdqseq, 1 | 128 /* FUTEX_WAKE_PRIVATE */, 1, 0, 0); }
static void sdthread(void) {
    int k = -1, pend = 0;                         /* the frame on sdcv; it is decoded but not handed over yet */
    u32 g = sd.gen;
    for (;;) {
        u32 seen = sdqseq;
        dmb();
        if (sdqquit) break;
        if (g != sd.gen) { g = sd.gen; greset(); k = -1; pend = 0; continue; }    /* back to frame 0 */
        if (!pend) {                              /* the next frame (after the last: from the start again) */
            if (k + 1 >= (int)sd.n) { greset(); k = -1; }
            if (!gstep()) { greset(); k = -1; if (!gstep()) { sc(SYS_FUTEX, (long)&sdqseq, 0 | 128, seen, 0, 0); continue; } }
            k++; pend = 1;
            continue;
        }
        if (sdq >= 0) { sc(SYS_FUTEX, (long)&sdqseq, 0 | 128 /* FUTEX_WAIT_PRIVATE */, seen, 0, 0); continue; }
        if (gif.direct) cpb(sdf.slot, gif.cvw, OSDW * OSDH / 2);
        else { grender(); cpb(sdf.slot, gif.raw, OSDW * OSDH / 2); }
        sdqg = g;
        dmb();
        sdq = k; pend = 0;
    }
    dmb();
    sdqgone = 1;
}
void sdthreadentry(void) __attribute__((used, noreturn));
void sdthreadentry(void) { sdthread(); for (;;) sc(SYS_EXIT, 0, 0, 0, 0, 0); }   /* (this thread only) */
/* the thread started: 1 */
#ifdef A7TEST
int sh_threads(void);                     /* the test shim: no second thread there (see native/test/shim.c) */
#endif
int sdspawn(void) {
#ifdef A7TEST
    if (!sh_threads()) return 0;
#endif
    register long r0 __asm__("r0") = 0x100 | 0x200 | 0x400 | 0x800 | 0x10000 | 0x40000;   /* VM FS FILES SIGHAND THREAD SYSVSEM */
    register long r1 __asm__("r1") = (long)(sdstack + sizeof sdstack);
    register long r2 __asm__("r2") = 0, r3 __asm__("r3") = 0, r4 __asm__("r4") = 0;
    register long r7 __asm__("r7") = SYS_CLONE;
    __asm__ volatile("svc 0\n\tcmp r0, #0\n\tbne 1f\n\tbl sdthreadentry\n1:"
        : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r7) : "memory", "lr", "cc");
    return r0 > 0;
}
/* the frame waiting for the loop, if it belongs to now (a stale one is thrown away): its number, else -1 */
int sdready(void) {
    int q = sdq;
    dmb();
    if (q < 0) return -1;
    if (sdqg != sd.gen) { sdq = -1; sdpoke(); return -1; }
    return q;
}
void sdtaken(void) { sdq = -1; sdpoke(); }   /* (after it was blended: sdf.comp has it now) */
void sdstop(void) {
    if (!sd.thr) return;
    sdqquit = 1; sdpoke();
    for (int i = 0; i < 200 && !sdqgone; i++) { long ts[2] = {0, 5000000}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
    sd.thr = 0;
}

/* ---- the Android app in front, stopped while the picture is up ----
 * The cave holds only Sony's switch-off, not its window server: that goes on taking Android's frames, and each one
 * flips the OSD to the buffer without the picture (the hardware monitor: 8 a second all through the hold, the picture
 * flickered; live view and an app that doesn't redraw: none; --reg-log, 2026-12-25). So the app in front (one of
 * Android's app uids with oom_adj 0; an app behind Sony's own screens has a higher one) gets SIGSTOP when the hold
 * begins and SIGCONT when it ends: Sony's switch-off waits for the app (stopped, the display was still on 5 s later;
 * going again, off in ~0.3 s). Its few frames in between are painted over (osd.c). SurfaceFlinger isn't stopped: it shares a lock with
 * Sony's window server.
 * The app must never stay stopped, and it can be ours, which is what restarts this loop: so a guard, a process of its
 * own, holds the other end of a pipe and sends the SIGCONT when this process is gone, however that came (or after
 * SDGUARDMS). No guard, no stop: a flicker is better than a frozen app. */
#define SYS_FORK 2
#define SYS_PIPE 42
#define SYS_WAIT4 114
#define SYS_POLL 168
#define SYS_STAT64 195
#define SDPAUSED 4
#define SDGUARDMS 70000                           /* (the longest shutdown there is: 60 s) */
#define APPUID 10000u                             /* Android's first app uid; below: the system's */
static int sdpid[SDPAUSED], sdnpid, sdgfd = -1, sdgpid;
/* the apps in front into PID (at most MAX): how many */
static int sdfront(int *pid, int max) {
    static int all[MAXPIDS];
    int n = numdir("/proc", all, MAXPIDS), k = 0;
    for (int i = 0; i < n && k < max; i++) {
        char path[40], b[8];
        u32 st[26];                               /* struct stat64: 104 bytes, st_uid at 24 */
        procpath(path, all[i], "");
        if (sc(SYS_STAT64, (long)path, (long)st, 0, 0, 0) != 0 || st[6] < APPUID) continue;
        procpath(path, all[i], "oom_adj");
        int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
        if (f < 0) continue;
        int r = sc(SYS_READ, f, (long)b, sizeof b, 0, 0);
        sc(SYS_CLOSE, f, 0, 0, 0, 0);
        if (r >= 1 && b[0] == '0') pid[k++] = all[i];
    }
    return k;
}
static void sdcont(const int *pid, int n) { for (int i = 0; i < n; i++) sc(SYS_KILL, pid[i], 18 /* SIGCONT */, 0, 0, 0); }
/* the guard for PID[N]: 1 it's there (it goes when sdresume closes the pipe, or this process ends) */
int sdguard(const int *pid, int n) {
    int p[2];
    if (sc(SYS_PIPE, (long)p, 0, 0, 0, 0) != 0) return 0;
    long g = sc(SYS_FORK, 0, 0, 0, 0, 0);
    if (g == 0) {
        struct { int fd; short events, revents; } w = {p[0], 1 /* POLLIN; POLLHUP comes anyway */, 0};
        sc(SYS_CLOSE, p[1], 0, 0, 0, 0);
        sc(SYS_POLL, (long)&w, 1, SDGUARDMS, 0, 0);
        sdcont(pid, n);
        for (;;) sc(SYS_EXIT, 0, 0, 0, 0, 0);
    }
    sc(SYS_CLOSE, p[0], 0, 0, 0, 0);
    if (g < 0) { sc(SYS_CLOSE, p[1], 0, 0, 0, 0); return 0; }
    sdgfd = p[1]; sdgpid = (int)g;
    return 1;
}
/* stops the apps in front, their pids into PID (at most MAX): how many */
int sdpause(int *pid, int max) {
    sdresume();
    int n = sdfront(sdpid, max < SDPAUSED ? max : SDPAUSED);
    if (!n) return 0;
#ifdef A7TEST
    if (sh_threads())                             /* (nor a second process there) */
#endif
    if (!sdguard(sdpid, n)) return 0;
    sdnpid = n;
    for (int i = 0; i < n; i++) { sc(SYS_KILL, sdpid[i], 19 /* SIGSTOP */, 0, 0, 0); pid[i] = sdpid[i]; }
    return n;
}
void sdresume(void) {
    sdcont(sdpid, sdnpid);
    sdnpid = 0;
    if (sdgfd < 0) return;
    sc(SYS_CLOSE, sdgfd, 0, 0, 0, 0); sdgfd = -1;
    sc(SYS_WAIT4, sdgpid, 0, 0, 0, 0);
}
