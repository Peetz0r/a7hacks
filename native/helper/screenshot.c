/* screenshot.c: --screenshot (Sony's own screen as PNGs), and reading the live view and the shown OSD buffer. */
#include "a7hacks.h"

/* --screenshot [osd.png lv.png] both.png: Sony's own screen as PNGs. both.png always; osd.png and
 * lv.png when three names are given.
 * osd.png (RGBA, 640x480) is the OSD the UI (im.elf) draws over the live view, with its transparency (Android
 * too, when an app is in front: it reaches the panel through the same buffers). The UI draws it into two buffers
 * in /dev/stream, double buffered: its two mappings of exactly 640x480 x 16 bits, RGBA4444, rows top down. The one
 * on screen is in the display register DREG_OSD (found and checked 2026-11-27: a mark in the other one doesn't
 * show); the UI flips only when it redraws, so that one is copied in one go (~35 ms) and the register read again:
 * if it flipped meanwhile, the new one is copied (at most 10 tries). If
 * it names neither buffer, the old way: both are compared (for up to a second, 50 ms apart) until they agree; if they
 * never do (something blinking), the first one is written anyway and the answer says so.
 * lv.png (RGB, 640x426) is the live view: no Linux process maps it. The image processor writes it, double
 * buffered, as UYVY (4:2:2, full range) at fixed physical addresses in the /dev/stream pool (LVA, LVB; found
 * 2026-11-26 by watching which memory changes, see --memory-changes). The panel itself shows another, compressed
 * copy (2 buffers on the LCD at 30 frames a second, 3 in the EVF at 60), named by DREG_LV; each UYVY frame is
 * written ~10 ms before the panel flips to its compressed twin (--lv-timing), so at a flip the UYVY buffer written
 * last is the frame on screen, and that one is copied (lvshown). Without flips (playback, menus): lvgrab.
 * both.png (RGB, 640x480) is the OSD over the live view, the way the panel shows it: the live view at the top on
 * the LCD, 27 rows down in the EVF (told by the display's output size, 0xf3440434: 1024 wide); black behind the OSD when the
 * live view isn't running (playback, Android). Peaking and zebra are in neither buffer (the display hardware adds them), so no PNG has them.
 * Read only: /dev/mem and /dev/stream are opened read only, and only those buffers, in RAM, are read. The PNGs
 * are written row by row (deflate's "stored" blocks, uncompressed), so only the live view and the OSD copy need a buffer. */
#define LVEVF 27                 /* the live view's first row on the EVF's screen */
#define DREG_PAGE 0xf3441000u    /* display registers (read uncached, never written here) */
#define DREG_LV 0x220            /* the compressed live view buffer the panel shows */
#define DREG_OSD 0x320           /* the OSD buffer the panel shows */
static u32 crctab[256];
static u32 crc(u32 c, const u8 *p, int n) {
    if (!crctab[1]) for (u32 i = 0; i < 256; i++) { u32 v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xedb88320u ^ v >> 1 : v >> 1; crctab[i] = v; }
    c = ~c; for (int i = 0; i < n; i++) c = crctab[(c ^ p[i]) & 255] ^ c >> 8; return ~c;
}
static void be32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
/* one PNG chunk: length, type, data, CRC of type and data; 0 if written */
static int chunk(int o, const char *type, const u8 *d, int n) {
    u8 h[8]; be32(h, (u32)n); for (int i = 0; i < 4; i++) h[4 + i] = (u8)type[i];
    u8 t[4]; be32(t, crc(crc(0, h + 4, 4), d, n));
    return sc(SYS_WRITE, o, (long)h, 8, 0, 0) == 8 && (!n || sc(SYS_WRITE, o, (long)d, n, 0, 0) == n) &&
           sc(SYS_WRITE, o, (long)t, 4, 0, 0) == 4 ? 0 : -1;
}
/* a PNG written row by row: pngopen, then for each row its pixels at prow + PROWPIX and pngrow, then pngclose.
 * One IDAT per row: (the zlib header,) a stored block of the row (filter byte 0, then the pixels), (the Adler-32). */
#define PROWPIX 8
u8 rowa[OSDW * 2];
static u8 rowb[OSDW * 2];
static u8 prow[PROWPIX + OSDW * 4 + 4];
static u32 pngy;
static u32 pngh;
static u32 ad1;
static u32 ad2;
static int pngopen(const char *path, u32 w, u32 h, int rgba) {
    int o = sc(SYS_OPEN, (long)path, 01 | 0100 | 01000, 0644, 0, 0);
    if (o < 0) return -1;
    static const u8 sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    u8 ih[13]; be32(ih, w); be32(ih + 4, h); ih[8] = 8; ih[9] = rgba ? 6 : 2; ih[10] = ih[11] = ih[12] = 0;
    if (sc(SYS_WRITE, o, (long)sig, 8, 0, 0) != 8 || chunk(o, "IHDR", ih, 13) < 0) { sc(SYS_CLOSE, o, 0, 0, 0, 0); return -1; }
    pngy = 0; pngh = h; ad1 = 1; ad2 = 0;
    return o;
}
static int pngrow(int o, int n) {                /* n: the row's pixel bytes, at prow + PROWPIX */
    u8 *p = prow + PROWPIX - 6;
    int len = 1 + n, last = pngy == pngh - 1;
    p[0] = (u8)last; p[1] = (u8)len; p[2] = (u8)(len >> 8); p[3] = (u8)~len; p[4] = (u8)(~len >> 8); p[5] = 0;
    if (!pngy) { p -= 2; p[0] = 0x78; p[1] = 0x01; }
    for (u8 *c = prow + PROWPIX - 1; c < prow + PROWPIX + n; c++) { ad1 = (ad1 + *c) % 65521; ad2 = (ad2 + ad1) % 65521; }
    int m = (int)(prow + PROWPIX + n - p);
    if (last) { be32(p + m, ad2 << 16 | ad1); m += 4; }
    pngy++;
    return chunk(o, "IDAT", p, m);
}
static int pngclose(int o, int bad) {
    if (!bad && chunk(o, "IEND", 0, 0) < 0) bad = 1;
    sc(SYS_CLOSE, o, 0, 0, 0, 0);
    return bad ? -1 : 0;
}
/* the pixels in which the two buffers differ (read now); -1 if they can't be read */
static int osddiff(u32 a, u32 b) {
    int n = 0;
    for (int y = 0; y < OSDH; y++) {
        if (pread_(a + y * OSDW * 2, rowa, OSDW * 2) < 0 || pread_(b + y * OSDW * 2, rowb, OSDW * 2) < 0) return -1;
        for (int x = 0; x < OSDW * 2; x += 2) if (rowa[x] != rowb[x] || rowa[x + 1] != rowb[x + 1]) n++;
    }
    return n;
}
static u8 lvbuf[LVLEN] __attribute__((aligned(4)));
/* the live view into lvbuf: 1 a whole frame, 2 a frame but the live view isn't running (no buffer changed in
 * 300 ms), 0 no whole frame, -1 can't map, -2 doesn't look written. The camera writes the two buffers in turn (30
 * frames a second, so each one is rewritten every ~66 ms and holds still for ~33 ms of that), and a read through
 * an uncached mapping takes ~70 ms: too slow. So one word in the middle of the other buffer is watched (uncached):
 * when it changes, the camera is writing that one and this one is whole; it's copied right then through a cached
 * mapping of /dev/mem (~18 ms; only read, so its cache lines stay clean and are never written back), and the copy
 * only counts when 64 words spread over the frame, read uncached, still match it (that also catches stale cache
 * lines). Two tries: A, then B. */
static int lvgrab(void) {
    u32 base = LVA & ~0xfffu, len = (LVB + LVLEN - base + 0xfff) & ~0xfffu;
    long m[2] = {-1, -1};
    for (int k = 0; k < 2; k++) {               /* 0 uncached (/dev/stream maps uncached), 1 cached (/dev/mem without O_SYNC) */
        int sfd = sc(SYS_OPEN, (long)(k ? "/dev/mem" : "/dev/stream"), k ? 0 : 0x101000 /* O_RDONLY (| O_SYNC) */, 0, 0, 0);
        if (sfd >= 0) { m[k] = sc6(SYS_MMAP2, 0, len, 1 /* PROT_READ */, 1 /* MAP_SHARED */, sfd, (long)(base >> 12)); sc(SYS_CLOSE, sfd, 0, 0, 0, 0); }
    }
    int r = -1;
    if ((unsigned long)m[0] < (unsigned long)-4095L && (unsigned long)m[1] < (unsigned long)-4095L) {
        const volatile u32 *u[2] = {(const volatile u32 *)(m[0] + (LVA - base)), (const volatile u32 *)(m[0] + (LVB - base))};
        const u32 *c[2] = {(const u32 *)(m[1] + (LVA - base)), (const u32 *)(m[1] + (LVB - base))};
        u32 aa = 0;
        for (u32 i = 0; i < 1024; i++) { u32 w = u[0][i]; for (int b = 0; b < 32; b += 8) if ((w >> b & 255) == 0xaa) aa++; }
        r = aa >= 4096 / 3 ? -2 : 0;
        for (int t = 0; t < 2 && !r; t++) {
            const volatile u32 *other = u[!t] + LVLEN / 8;
            u32 v = *other, t0 = usnow(), moved = 0;
            while (usnow() - t0 < 300000) if (*other != v) { moved = 1; break; }
            const u32 *src = c[t];
            u32 *dst = (u32 *)lvbuf;
            for (u32 i = 0; i < LVLEN / 4; i++) dst[i] = src[i];
            int ok = 1;
            for (u32 i = 0; i < 64; i++) { u32 k = i * (LVLEN / 4 / 64) + i; if (u[t][k] != dst[k]) ok = 0; }
            if (ok) r = moved ? 1 : 2;
        }
    }
    for (int k = 0; k < 2; k++) if ((unsigned long)m[k] < (unsigned long)-4095L) sc(SYS_MUNMAP, m[k], len, 0, 0, 0);
    return r;
}
/* The live view frame that's on screen into lvbuf: 1 done, 0 no whole frame in 500 ms, -1 can't map, 3 the panel
 * didn't flip in 300 ms (no live view: use lvgrab). At each flip of DREG_LV, the UYVY buffer whose middle word
 * changed last is the frame now shown: copied through a cached mapping of /dev/mem, kept when its middle word is
 * still the same afterwards and 64 words spread over it, read uncached, match the copy (the EVF rewrites LVB ~7 ms
 * after its flip: then the next flip is tried). *fast: the panel flips more often than every 25 ms (the EVF). */
static int lvshown(int *fast) {
    u32 base = LVA & ~0xfffu, len = (LVB + LVLEN - base + 0xfff) & ~0xfffu;
    long m[2] = {-1, -1}, rm = -1;
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f >= 0) {
        m[0] = sc6(SYS_MMAP2, 0, len, 1, 1, f, (long)(base >> 12));
        rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, f, (long)(DREG_PAGE >> 12));
        sc(SYS_CLOSE, f, 0, 0, 0, 0);
    }
    f = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);          /* cached, for the copy */
    if (f >= 0) { m[1] = sc6(SYS_MMAP2, 0, len, 1, 1, f, (long)(base >> 12)); sc(SYS_CLOSE, f, 0, 0, 0, 0); }
    int r = -1; *fast = 0;
    if ((unsigned long)m[0] < (unsigned long)-4095L && (unsigned long)m[1] < (unsigned long)-4095L && (unsigned long)rm < (unsigned long)-4095L) {
        const volatile u32 *u[2] = {(const volatile u32 *)(m[0] + (LVA - base)), (const volatile u32 *)(m[0] + (LVB - base))};
        const u32 *c[2] = {(const u32 *)(m[1] + (LVA - base)), (const u32 *)(m[1] + (LVB - base))};
        const volatile u32 *reg = (const volatile u32 *)(rm + DREG_LV);
        u32 mid[2] = {u[0][LVLEN / 8], u[1][LVLEN / 8]}, shown = *reg, t0 = usnow(), flipt = 0, flips = 0, short_ = 0;
        int lastk = -1;
        r = 0;
        for (;;) {
            u32 t = usnow() - t0;
            if (t > 500000 || (!flips && t > 300000)) { if (!flips) r = 3; break; }
            for (int k = 0; k < 2; k++) { u32 v = u[k][LVLEN / 8]; if (v != mid[k]) { mid[k] = v; lastk = k; } }
            u32 v = *reg;
            if (v == shown) continue;
            shown = v; flips++;
            if (flipt && t - flipt < 25000) short_++;
            flipt = t;
            if (lastk < 0) continue;                         /* no UYVY write seen yet: this flip's frame is unknown */
            int k = lastk; u32 was = mid[k];
            const u32 *src = c[k]; u32 *dst = (u32 *)lvbuf;
            for (u32 i = 0; i < LVLEN / 4; i++) dst[i] = src[i];
            int ok = u[k][LVLEN / 8] == was;
            for (u32 i = 0; i < 64 && ok; i++) { u32 j = i * (LVLEN / 4 / 64) + i; if (u[k][j] != dst[j]) ok = 0; }
            if (ok) { r = 1; break; }
            mid[k] = u[k][LVLEN / 8];
        }
        *fast = short_ > 0;
    }
    if ((unsigned long)m[0] < (unsigned long)-4095L) sc(SYS_MUNMAP, m[0], len, 0, 0, 0);
    if ((unsigned long)m[1] < (unsigned long)-4095L) sc(SYS_MUNMAP, m[1], len, 0, 0, 0);
    if ((unsigned long)rm < (unsigned long)-4095L) sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0);
    return r;
}
/* the shown OSD buffer, copied in one go (static, like lvbuf: the patchers running from this binary never touch it,
 * so it only takes RAM during a --screenshot) */
static u8 osdcopy[OSDLEN];
/* the OSD buffer the panel shows (DREG_OSD), read uncached; 0 if it can't be read */
static u32 osdshown(void) {
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) return 0;
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, f, (long)(DREG_PAGE >> 12));
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((unsigned long)rm >= (unsigned long)-4095L) return 0;
    u32 v = *(const volatile u32 *)(rm + DREG_OSD);
    sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0);
    return v;
}
static u8 clamp8(int v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }
/* live view pixel x of row y (in lvbuf) as RGB */
static void lvrgb(int x, int y, u8 *q) {
    const u8 *p = lvbuf + y * LVW * 2 + (x & ~1) * 2;
    int u = p[0] - 128, v = p[2] - 128, Y = p[1 + (x & 1) * 2];
    q[0] = clamp8(Y + (359 * v >> 8)); q[1] = clamp8(Y - ((88 * u + 183 * v) >> 8)); q[2] = clamp8(Y + (454 * u >> 8));
}
int screenshot(int argc, char **argv) {
    int evf = 0, names = argc - 2;
    const char *path = names == 3 ? argv[2] : 0, *lvpath = names == 3 ? argv[3] : 0, *bothpath = argv[1 + names];
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    nstreams = 0; wantstream = 1; int r = readmaps(pids[0]); wantstream = 0;
    if (r < 0) { out("error maps"); return 2; }
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) { out("error "); outn((u32)nb); out(" OSD buffers"); return 2; }
    for (int k = 0; k < 2; k++)
        if ((buf[k] & 4095) || (u32)(buf[k] - RAM_LO) >= RAM_SIZE || RAM_SIZE - (buf[k] - RAM_LO) < OSDLEN) { out("error OSD buffer not in RAM"); return 2; }
    int d = 0, tries = 0, byreg = 0;
    u32 on = osdshown();
    if (on == buf[0] || on == buf[1]) {         /* the one on screen, copied (~35 ms) while the UI doesn't flip */
        u32 other = on == buf[0] ? buf[1] : buf[0];
        for (tries = 1; tries <= 10; tries++) {
            if (pread_(on, osdcopy, OSDLEN) < 0) { out("error read"); return 2; }
            u32 now = osdshown();
            if (now == on) { byreg = 1; break; }
            if (now != buf[0] && now != buf[1]) break;
            other = on; on = now;               /* it flipped: the new one */
        }
        if (byreg) { buf[0] = on; buf[1] = other; }
    }
    if (!byreg) {
        tries = 0;
        u32 t0 = usnow();
        for (;;) {                              /* a compare reads both buffers: ~150 ms */
            tries++;
            if ((d = osddiff(buf[0], buf[1])) < 0) { out("error read"); return 2; }
            if (!d || usnow() - t0 > 1000000) break;
            long ts[2] = {0, 50000000};
            sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
        }
    }
    /* the live view: with three names it must be there; with one, an old or missing frame means black behind
     * the OSD (playback, menus over a stopped live view, Android) */
    if ((u32)(LVA - RAM_LO) >= RAM_SIZE || RAM_SIZE - (LVB - RAM_LO) < LVLEN) { out("error live view not in RAM"); return 2; }
    int fast = 0, lv = lvshown(&fast), lvexact = lv == 1;
    if (lv == 3 || lv == 0) lv = lvgrab();                  /* no flips (no live view), or never a whole frame: the old way */
    if (lv == -1) { out("error map live view"); return 2; }
    if (!lv) { out("error live view: no whole frame (it changed while copied)"); return 2; }
    if (lvpath && lv == -2) { out("error no live view (the buffer was never written)"); return 2; }
    int bad = 0, changed = 0, o;
    /* the EVF: the display's output size (0xf3440434, height << 16 | width) is 1024 wide (640 on the LCD). Not the
     * live view's flips: their rate follows the exposure (15 a second at 1/15 s), not the panel (2026-12-12) */
    {
        int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
        long om = rf < 0 ? -1 : sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3440000u >> 12));
        if (rf >= 0) sc(SYS_CLOSE, rf, 0, 0, 0, 0);
        if ((unsigned long)om < 0xfffff000ul) {
            evf = (((const volatile u32 *)(om + 0x434))[0] & 0xffff) == 0x400;
            sc(SYS_MUNMAP, om, 0x1000, 0, 0, 0);
        } else if (lvexact && fast) evf = 1;               /* can't read it: the old guess */
    }
    out("written");
    /* the OSD */
    if (path) {
        if ((o = pngopen(path, OSDW, OSDH, 1)) < 0) { out(" error open output"); return 2; }
        for (int y = 0; y < OSDH && !bad; y++) {
            if (byreg) { for (int i = 0; i < OSDW * 2; i++) rowa[i] = osdcopy[y * OSDW * 2 + i]; }
            else if (pread_(buf[0] + y * OSDW * 2, rowa, OSDW * 2) < 0 || pread_(buf[1] + y * OSDW * 2, rowb, OSDW * 2) < 0) { bad = 1; break; }
            u8 *q = prow + PROWPIX;
            for (int x = 0; x < OSDW * 2; x += 2) {
                u32 v = rowa[x] | rowa[x + 1] << 8;
                if (!d && !byreg && (rowa[x] != rowb[x] || rowa[x + 1] != rowb[x + 1])) changed++;
                *q++ = (u8)((v >> 12 & 15) * 17); *q++ = (u8)((v >> 8 & 15) * 17); *q++ = (u8)((v >> 4 & 15) * 17); *q++ = (u8)((v & 15) * 17);
            }
            if (pngrow(o, OSDW * 4) < 0) bad = 1;
        }
        if (pngclose(o, bad) < 0) { out(" error write"); return 2; }
        out(" "); out(path); out(",");
    }
    /* the live view */
    if (lvpath) {
        if ((o = pngopen(lvpath, LVW, LVH, 0)) < 0) { out(" error open output"); return 2; }
        for (int y = 0; y < LVH && !bad; y++) {
            for (int x = 0; x < LVW; x++) lvrgb(x, y, prow + PROWPIX + x * 3);
            if (pngrow(o, LVW * 3) < 0) bad = 1;
        }
        if (pngclose(o, bad) < 0) { out(" error write"); return 2; }
        out(" "); out(lvpath); out(",");
    }
    /* both: the OSD over the live view (black where there's none) */
    if ((o = pngopen(bothpath, OSDW, OSDH, 0)) < 0) { out(" error open output"); return 2; }
    int top = evf ? LVEVF : 0, live = lv == 1 || (lv == 2 && lvpath);
    for (int y = 0; y < OSDH && !bad; y++) {
        if (byreg) { for (int i = 0; i < OSDW * 2; i++) rowa[i] = osdcopy[y * OSDW * 2 + i]; }
        else if (pread_(buf[0] + y * OSDW * 2, rowa, OSDW * 2) < 0 || (!path && pread_(buf[1] + y * OSDW * 2, rowb, OSDW * 2) < 0)) { bad = 1; break; }
        u8 *q = prow + PROWPIX;
        for (int x = 0; x < OSDW; x++, q += 3) {
            u32 v = rowa[2 * x] | rowa[2 * x + 1] << 8, a = v & 15;
            if (!path && !d && !byreg && (rowa[2 * x] != rowb[2 * x] || rowa[2 * x + 1] != rowb[2 * x + 1])) changed++;
            u8 l[3] = {0, 0, 0};
            if (live && y >= top && y < top + LVH) lvrgb(x, y - top, l);
            for (int c = 0; c < 3; c++) q[c] = (u8)(((v >> (12 - 4 * c) & 15) * 17 * a + l[c] * (15 - a)) / 15);
        }
        if (pngrow(o, OSDW * 3) < 0) bad = 1;
    }
    if (pngclose(o, bad) < 0) { out(" error write"); return 2; }
    out(" "); out(bothpath);
    if (byreg) { out(" (OSD: the one shown"); if (tries > 1) { out(", "); outn((u32)tries); out(" tries"); } out(")"); }
    else if (d) { out(" (the OSD buffers never agreed: "); outn((u32)d); out(" pixels differ; this is the first one, "); outx(buf[0]); out(")"); }
    else if (changed) { out(" (the OSD changed while writing: "); outn((u32)changed); out(" pixels)"); }
    else { out(" ("); outn((u32)tries); out(tries == 1 ? " look)" : " looks)"); }
    if (lvexact) out(fast ? " (live view: the frame shown, EVF)" : " (live view: the frame shown, LCD)");
    if (lv == 2) out(lvpath ? " (live view not running: an old frame)" : " (no live view running)");
    if (lv == -2) out(" (no live view)");
    return 0;
}
