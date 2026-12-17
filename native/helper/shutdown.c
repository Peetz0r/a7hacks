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
 * paged out, the camera's code was, and its UI got slow, 2026-12-16). sdms: each frame's time (ms), sdloop the
 * whole loop's; sdcur: the frame in the OSD now (640 x 480 RGBA4444, two pixels a word), sdcuri its number */
static const u32 *sdfr;
u32 sdn;
u32 sdms[SDMAXFR];
u32 sdloop;
const u32 *sdcur;
int sdcuri = -1;
int sdgif;                                 /* SDPIC holds a GIF */
int sdfd = -1;                             /* the UI's /proc/PID/mem while ours is in */
u32 sdbase;
static u32 sdcode;
static u32 sdcodeend;
static int sddata;
static u32 fnv32(const u8 *b, u32 n) { u32 h = 0x811c9dc5u; for (u32 i = 0; i < n; i++) h = (h ^ b[i]) * 0x01000193u; return h; }
static int sameb(const u8 *a, const u8 *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
/* N bytes at A in the UI's memory (sdfd), read or written; 0 done */
int sdrw(u32 a, void *b, int n, int wr) {
    unsigned long long res;
    if (sc(SYS_LLSEEK, sdfd, 0, (long)a, (long)&res, 0) < 0) return -1;
    return sc(wr ? SYS_WRITE : SYS_READ, sdfd, (long)b, n, 0, 0) == n ? 0 : -1;
}
/* libObj.so's code mapping in the UI (the first executable one) and whether SD_DATA is in a writable one */
static void sdline(const char *p, const char *end) {
    u32 s, e;
    if (!(p = hexp(p, end, &s)) || p >= end || *p++ != '-') return;
    if (!(p = hexp(p, end, &e)) || p >= end || *p++ != ' ') return;
    if (end - p < 5 || p[4] != ' ') return;
    char w = p[1], x = p[2];
    int n = 0; const char *q = end; while (q > p && q[-1] != ' ') { q--; n++; }
    if (!sdcode && x == 'x' && n >= 10 && starts(end - 10, 10, "/libObj.so")) { sdcode = s; sdcodeend = e; }
    if (sdcode && w == 'w' && s <= sdcode + SD_DATA && sdcode + SD_DATA + 8 <= e) sddata = 1;
}
static int sdmaps(int pid) {
    char path[40]; procpath(path, pid, "maps");
    sdcode = sdcodeend = 0; sddata = 0;
    int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    if (f < 0) return -1;
    int have = 0;
    for (;;) {
        int r = sc(SYS_READ, f, (long)(mbuf + have), (int)sizeof mbuf - have, 0, 0);
        if (r <= 0) break;
        have += r;
        int st = 0;
        for (int i = 0; i < have; i++) if (mbuf[i] == '\n') { sdline(mbuf + st, mbuf + i); st = i + 1; }
        for (int i = st; i < have; i++) mbuf[i - st] = mbuf[i];
        have -= st;
        if (have == (int)sizeof mbuf) have = 0;
    }
    if (have) sdline(mbuf, mbuf + have);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    return 0;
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
    sdgif = m[3] == 'G';
    if (!sdgif) { sdfr = (const u32 *)(mp + 4); sdn = 1; sdms[0] = sdloop = 1000; sdcur = sdfr; sdcuri = 0; return 1; }
    gd = (const u8 *)(mp + 4); gn = (u32)size - 4;
    return gscan();
}
/* frame I into sdcur (a GIF: decoded on from the one shown, from the start when it went round) */
void sdgo(int i) {
    if (!sdgif) return;
    if (sdcuri < 0 || i < sdcuri) { greset(); sdcuri = -1; }
    while (sdcuri < i) { if (!gstep()) break; sdcuri++; }
    if (sdcuri < 0) sdcuri = 0;
    if (gdirect) sdcur = sdcvw;                  /* the picture is the frame */
    else { grender(); sdcur = sdraw; }
}
/* ours in, in UI process PID: "ready", "nopicture" (nothing written), or "error-WHAT" (nothing written, or only
 * what was ours already) */
const char *sdin(int pid) {
    if (!sdload()) return "nopicture";
    if (sdmaps(pid) < 0 || !sdcode || sdcodeend < sdcode + SD_CAVE + sizeof sdcave || !sddata) return "error-maps";
    char path[40]; procpath(path, pid, "mem");
    sdfd = sc(SYS_OPEN, (long)path, 2 /* O_RDWR */, 0, 0, 0);
    if (sdfd < 0) return "error-mem";
    sdbase = sdcode;
    static u8 f[SD_FUNCN]; u8 g[32], c[sizeof sdcave];
    const char *e = 0;
    int ours = 0, in = 0;
    if (sdrw(sdbase + SD_FUNC, f, SD_FUNCN, 0) || sdrw(sdbase + SD_ORIG, g, 32, 0) || sdrw(sdbase + SD_CAVE, c, sizeof c, 0)) e = "error-read";
    if (!e) {
        u8 *site = f + (SD_SITE - SD_FUNC);
        ours = sameb(site, sdour, 4);
        if (!ours && !sameb(site, sdbl, 4)) e = "error-call";
        for (int i = 0; i < 4; i++) site[i] = sdbl[i];
        in = sameb(c, sdcave, sizeof c);
        if (!e && (fnv32(f, SD_FUNCN) != SD_FNVFUNC || fnv32(g, 32) != SD_FNVORIG)) e = "error-libObj";
        if (!e && !in && (ours || fnv32(c, sizeof c) != SD_FNVCAVE)) e = "error-cave";
    }
    u32 z[2] = {0, 0};
    if (!e && !in && (sdrw(sdbase + SD_CAVE, (void *)sdcave, sizeof sdcave, 1) || sdrw(sdbase + SD_CAVE, c, sizeof c, 0) || !sameb(c, sdcave, sizeof c))) e = "error-write";
    if (!e && sdrw(sdbase + SD_DATA, z, 8, 1)) e = "error-write";
    u8 b[4];
    if (!e && !ours && (sdrw(sdbase + SD_SITE, (void *)sdour, 4, 1) || sdrw(sdbase + SD_SITE, b, 4, 0) || !sameb(b, sdour, 4))) e = "error-write";
    if (e) { sc(SYS_CLOSE, sdfd, 0, 0, 0, 0); sdfd = -1; return e; }
    return "ready";
}
/* Sony's call back (the cave stays: unused) */
void sdout(void) {
    if (sdfd < 0) return;
    u8 b[4];
    if (sdrw(sdbase + SD_SITE, b, 4, 0) == 0 && sameb(b, sdour, 4)) sdrw(sdbase + SD_SITE, (void *)sdbl, 4, 1);
    sc(SYS_CLOSE, sdfd, 0, 0, 0, 0);
    sdfd = -1;
}
/* where the picture isn't opaque it goes over Sony's OSD as it was when the hold began (sdsnap; Sony's UI doesn't
 * draw during the hold): sdcomp, the frame as painted */
u32 sdsnap[OSDW * OSDH / 2];
u32 sdcomp[OSDW * OSDH / 2];
void sdcompose(void) {
    for (u32 i = 0; i < OSDW * OSDH / 2; i++) {
        u32 w = sdcur[i];
        if ((w & 0x000f000fu) == 0x000f000fu) { sdcomp[i] = w; continue; }       /* both opaque: as is */
        u32 n = 0;
        for (int h = 0; h < 32; h += 16) {
            u16 f = (u16)(w >> h), d = (u16)(sdsnap[i] >> h);
            n |= (u32)((f & 15) == 15 ? f : !(f & 15) ? d : overf(f, d)) << h;
        }
        sdcomp[i] = n;
    }
}
void cpw(volatile u32 *d, const volatile u32 *s, u32 n) { for (u32 i = 0; i < n; i++) d[i] = s[i]; }
void cpb(volatile u32 *d, const volatile u32 *s, u32 n) {    /* n: a multiple of 8 */
    __asm__ volatile("1: ldmia %1!, {r3, r4, r5, r6, r7, r8, r9, r10}\n\tstmia %0!, {r3, r4, r5, r6, r7, r8, r9, r10}\n\tsubs %2, %2, #8\n\tbne 1b"
        : "+r"(d), "+r"(s), "+r"(n) : : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "memory", "cc");
}
/* Sony painted over it? ~64 words, in rows 160..319 only: our clock and toasts are above and below (taking them
 * for Sony's made the two repaint each other in turn: the clock flickered) */
int sddamaged(const volatile u16 *ob) {
    const volatile u32 *o = (const volatile u32 *)ob;
    for (u32 i = 160 * OSDW / 2; i < 320 * OSDW / 2; i += 797) if (o[i] != sdcomp[i]) return 1;
    return 0;
}
static const u32 sdzero[OSDW / 2];
void sdclear(volatile u16 *ob) { volatile u32 *o = (volatile u32 *)ob; for (u32 y = 0; y < OSDH; y++) cpb(o + y * (OSDW / 2), sdzero, OSDW / 2); }

/* ---- the shutdown screen's decoder thread ----
 * A GIF frame costs ~42 ms to decode and ~15-35 ms to blend and paint (in live view, 2026-12-16): one after the other
 * that's ~13 fps. So a thread of ours (on another of the 4 cores) decodes, always one frame ahead, and hands each
 * frame over in sdslot; the loop blends and paints it meanwhile. sdq: the frame waiting there (-1: none; the loop
 * takes it and sets -1), sdqg the generation it belongs to (a reset at the end of a hold: the thread starts again
 * at frame 0, which is ready long before the next switch-off). The thread waits on a futex (sdqseq) when there is
 * nothing to do. */
#define SYS_CLONE 120
#define SYS_FUTEX 240
u32 sdslot[OSDW * OSDH / 2];
static volatile int sdq = -1;
static volatile int sdqquit;
static volatile int sdqgone;
volatile int sdthr;
static volatile u32 sdqseq;
volatile u32 sdgen;
static volatile u32 sdqg;
static u8 sdstack[65536] __attribute__((aligned(16)));
static void dmb(void) { __asm__ volatile("dmb" ::: "memory"); }
void sdpoke(void) { dmb(); sdqseq++; sc(SYS_FUTEX, (long)&sdqseq, 1 | 128 /* FUTEX_WAKE_PRIVATE */, 1, 0, 0); }
static void sdthread(void) {
    int k = -1, pend = 0;                         /* the frame on sdcv; it is decoded but not handed over yet */
    u32 g = sdgen;
    for (;;) {
        u32 seen = sdqseq;
        dmb();
        if (sdqquit) break;
        if (g != sdgen) { g = sdgen; greset(); k = -1; pend = 0; continue; }    /* back to frame 0 */
        if (!pend) {                              /* the next frame (after the last: from the start again) */
            if (k + 1 >= (int)sdn) { greset(); k = -1; }
            if (!gstep()) { greset(); k = -1; if (!gstep()) { sc(SYS_FUTEX, (long)&sdqseq, 0 | 128, seen, 0, 0); continue; } }
            k++; pend = 1;
            continue;
        }
        if (sdq >= 0) { sc(SYS_FUTEX, (long)&sdqseq, 0 | 128 /* FUTEX_WAIT_PRIVATE */, seen, 0, 0); continue; }
        if (gdirect) cpb(sdslot, sdcvw, OSDW * OSDH / 2);
        else { grender(); cpb(sdslot, sdraw, OSDW * OSDH / 2); }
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
int sdspawn(void) {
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
    if (sdqg != sdgen) { sdq = -1; sdpoke(); return -1; }
    return q;
}
void sdtaken(void) { sdq = -1; sdpoke(); }   /* (after it was blended: sdcomp has it now) */
void sdstop(void) {
    if (!sdthr) return;
    sdqquit = 1; sdpoke();
    for (int i = 0; i < 200 && !sdqgone; i++) { long ts[2] = {0, 5000000}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
    sdthr = 0;
}
