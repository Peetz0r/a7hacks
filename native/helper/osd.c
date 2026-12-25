/* osd.c: the OSD loop (--osd-loop, --clock-test): our clock and toasts on Sony's OSD, kept there, and the shutdown
 * screen shown. */
#include "a7hacks.h"

/* 1 if (x, y) is inside a W x H rectangle with corners rounded by R */
int inround(int x, int y, int w, int h, int r) {
    int cx = x < r ? r : x >= w - r ? w - r - 1 : x, cy = y < r ? r : y >= h - r ? h - r - 1 : y;
    int dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}
/* RGBA4444 (R<<12 | G<<8 | B<<4 | A): S over D, straight alpha */
u16 over4(u16 s, u16 d) {
    u32 as = s & 15, ad = d & 15, ao = as * 15 + ad * (15 - as);           /* alpha out, times 15 */
    if (!ao) return 0;
    u16 o = (u16)((ao + 7) / 15);
    for (int sh = 4; sh <= 12; sh += 4) {
        u32 cs = s >> sh & 15, cd = d >> sh & 15;
        o |= (u16)((cs * as * 15 + cd * ad * (15 - as) + ao / 2) / ao << sh);
    }
    return o;
}
/* --osd-loop: our own things on Sony's OSD, while A7HACKS.INI's osd or shutdown is on (the app starts and stops it;
 * it reads the switches when it starts): the clock (osd), the camera's time (its udate driver, local) as HH:MM:SS in our box,
 * new at each of the clock's seconds, painted again where Sony painted over it (looked for every round: the kernel's
 * timers tick at 100 Hz, so a round lasts at least ~10 ms; 30 ms while the clock has no place). And toasts: a line
 * of text from any of ours (the SSH loop's "WiFi: NAME [ADDRESS]" and "WiFi off") in the same kind of box, bottom
 * centre, each for the time its writer gave (see ttake, tmake). A stop (SIGTERM,
 * SIGINT) is held off for the whole run and looked for every round: Sony's pixels go back, the status says off, and it ends, so
 * a stop never leaves our pixels behind. The font: Comic Relief (toastfont.h) while A7HACKS.INI's font is on, else
 * Univers as the app rendered it (univload), Comic Relief if that can't be read. Status in /android/dev/a7hacks.od:
 * "on LCD|EVF|menu|none comic|univers|comic-nounivers" (where the clock is, in which font), then while shutdown is
 * on " shutdown ready|nopicture|error-WHAT" (the shutdown screen, see there: it runs in this loop too, which the app
 * then starts with osd off as well: no clock and toasts then), "off", or "error ..." (then it ends; the app starts
 * it again). --clock-test secs: the same for `secs` (at
 * most 600), printing what it did. Where (Peter's places, 2026-12-12):
 *   LCD: right-aligned just under the battery icon;  EVF: in the top bar, right of the battery icon, text only;
 *   menus: bottom left, in the black bar;  the "For viewfinder" info screen: bottom, right of the battery (none in
 *   its Fn menu, which covers that bar);  anything else (playback ...): not shown.
 * Never over an Android app (it went over our own app, and once sat on a screen that stayed black, 2026-12-13,
 * cause unknown): the display's video layer (bit 0 of 0xf3440144) is off then, as in the playback date view, and
 * on in live view, the menus and playback (measured with --osd-probe in all these, 2026-12-13).
 * Told apart (measured 2026-12-12 with --osd-probe in all four states): a menu first, by Sony's OSD opaque and
 * dark just above and below the bottom-left place (live view keeps running behind menus); else, while the live
 * view's buffer register (0xf3441220) flips (once in 0.5 s at least; its rate follows the exposure, not the
 * panel), the display's output size in 0xf3440434: 640 wide the LCD, 1024 the EVF.
 * Prints each change of place, how often and how long painting took; puts Sony's pixels back at the end. */
#define CKH 28
#define TBW OSDW                                  /* a toast's widest box: the screen */
/* a box of ours on the OSD: W x H at X0, Y0, ON while it is there; SRC what it looks like (RGBA4444, 0 = nothing
 * of ours); per buffer SAVE Sony's pixels under it, OURS what we wrote there last (row length W) */
struct obox { int on, w, h, x0, y0; u16 *src, *save[2], *ours[2]; };
static u16 cksrc[CKW * CKH];
static u16 cksave[2][CKW * CKH];
static u16 ckours[2][CKW * CKH];
static u16 tbsrc[TBW * CKH];
static u16 tbsave[2][TBW * CKH];
static u16 tbours[2][TBW * CKH];
static struct obox clk = {0, CKW, CKH, 0, 0, cksrc, {cksave[0], cksave[1]}, {ckours[0], ckours[1]}};
static struct obox tbox = {0, TBW, CKH, 0, 0, tbsrc, {tbsave[0], tbsave[1]}, {tbours[0], tbours[1]}};
/* box B into buffer J: where the pixel is still ours, over Sony's saved one, else over Sony's new one. The pixels
 * written. */
static u32 bpaint(volatile u16 *ob, int j, const struct obox *B) {
    u32 w = 0;
    for (int y = 0; y < B->h; y++) for (int x = 0; x < B->w; x++) {
        u32 q = (u32)(y * B->w + x), i = (u32)(B->y0 + y) * OSDW + (u32)(B->x0 + x);
        u16 d = ob[i], base;
        if (d == B->ours[j][q]) base = B->save[j][q]; else { base = d; B->save[j][q] = d; }
        u16 n = B->src[q] ? overf(B->src[q], base) : base;
        B->ours[j][q] = n;
        if (n != d) { ob[i] = n; w++; }
    }
    return w;
}
/* Sony's pixels back where box B is still ours, in both buffers; off. How many. */
static u32 brestore(volatile u16 *o[2], struct obox *B) {
    u32 back = 0;
    for (int j = 0; j < 2; j++) for (int y = 0; y < B->h; y++) for (int x = 0; x < B->w; x++) {
        u32 q = (u32)(y * B->w + x), i = (u32)(B->y0 + y) * OSDW + (u32)(B->x0 + x);
        if (o[j][i] == B->ours[j][q] && B->ours[j][q] != B->save[j][q]) { o[j][i] = B->save[j][q]; back++; }
    }
    B->on = 0;
    return back;
}
/* box B at a new place (its X0, Y0, W set): nothing of ours there yet; on */
static void bplace(volatile u16 *o[2], struct obox *B) {
    for (int j = 0; j < 2; j++) for (int y = 0; y < B->h; y++) for (int x = 0; x < B->w; x++) {
        u16 d = o[j][(u32)(B->y0 + y) * OSDW + (u32)(B->x0 + x)];
        u32 q = (u32)(y * B->w + x);
        B->save[j][q] = d; B->ours[j][q] = (u16)~d;
    }
    B->on = 1;
}
/* Sony painted over box B in buffer O (J)? Sony repaints a whole buffer, so every 8th row and column will do */
static int bdamaged(const volatile u16 *o, int j, const struct obox *B) {
    for (int y = 2; y < B->h; y += 8) for (int x = 2; x < B->w; x += 8)
        if (o[(u32)(B->y0 + y) * OSDW + (u32)(B->x0 + x)] != B->ours[j][y * B->w + x]) return 1;
    return 0;
}
/* Sony's OSD as shown in OB (J) into sdf.snap: where a box of ours is, Sony's pixels it saved */
static void sdsnapshot(const volatile u16 *ob, int j) {
    cpb(sdf.snap, (const volatile u32 *)ob, OSDW * OSDH / 2);   /* (in bursts: a word at a time is 5x slower here) */
    u16 *sn = (u16 *)sdf.snap;
    struct obox *bs[2] = {&clk, &tbox};
    for (int k = 0; k < 2; k++) {
        struct obox *B = bs[k];
        if (B->on) for (int y = 0; y < B->h; y++) for (int x = 0; x < B->w; x++) {
            u32 q = (u32)(y * B->w + x), i = (u32)(B->y0 + y) * OSDW + (u32)(B->x0 + x);
            if (sn[i] == B->ours[j][q]) sn[i] = B->save[j][q];
        }
    }
    sdclearmap();
}
/* row Y of the shutdown screen's frame (sdf.comp) into buffer OB (J): in 32-byte bursts (the OSD is uncached: 3x
 * faster than a word at a time, 2026-12-16); where a box of ours (the clock, a toast) is, the frame goes in under
 * it (as that box's saved background) with the box over it, so the box is never gone for a moment (an animation's
 * every new frame made the clock flicker, 2026-12-14) */
static void sdrow(volatile u16 *ob, int j, int y) {
    struct obox *bs[2] = {&clk, &tbox};
    int any = 0;
    for (int k = 0; k < 2; k++) if (bs[k]->on && y >= bs[k]->y0 && y < bs[k]->y0 + bs[k]->h) any = 1;
    u32 r = (u32)y * OSDW;
    if (!any) { cpb((volatile u32 *)ob + r / 2, sdf.comp + r / 2, OSDW / 2); return; }
    const u16 *f = (const u16 *)sdf.comp;
    for (int x = 0; x < OSDW; x++) {
        u16 n = f[r + (u32)x];
        for (int k = 0; k < 2; k++) {
            struct obox *B = bs[k];
            if (!B->on || y < B->y0 || y >= B->y0 + B->h || x < B->x0 || x >= B->x0 + B->w) continue;
            u32 q = (u32)((y - B->y0) * B->w + (x - B->x0));
            B->save[j][q] = n;
            n = B->src[q] ? overf(B->src[q], n) : n;
            B->ours[j][q] = n;
        }
        ob[r + (u32)x] = n;
    }
}
/* the frame as it is (sdf.comp) into buffer OB (J) */
static void sdpaint(volatile u16 *ob, int j) { for (int y = 0; y < OSDH; y++) sdrow(ob, j, y); }
/* a new frame (sd.cur) blended over sdf.snap into sdf.comp and into buffer OB (J), a row at a time (each row painted
 * while it is still in the cache: one pass less over the slow memory) */
static void sdshow(volatile u16 *ob, int j) { for (u32 y = 0; y < OSDH; y++) { sdblendrow(y); sdrow(ob, j, (int)y); } }
static u16 cksony(const volatile u16 *o, int j, int x, int y);
/* Sony's menu: opaque and dark just above and below the bottom-left place, in buffer O (J) */
static int ckmenu(const volatile u16 *o, int j) {
    for (int x = 16; x < 16 + CKW; x += 8) for (int k = 0; k < 2; k++) {
        u16 v = cksony(o, j, x, k ? 476 : 436);
        if ((v & 15) != 15 || (v >> 12) > 4 || (v >> 8 & 15) > 4 || (v >> 4 & 15) > 4) return 0;
    }
    return 1;
}
/* Sony's pixel at X, Y of buffer O (J): under our boxes (where still ours) the one we saved */
static u16 cksony(const volatile u16 *o, int j, int x, int y) {
    u16 v = o[(u32)y * OSDW + (u32)x];
    const struct obox *bs[2] = {&clk, &tbox};
    for (int k = 0; k < 2; k++) {
        const struct obox *B = bs[k];
        if (B->on && x >= B->x0 && x < B->x0 + B->w && y >= B->y0 && y < B->y0 + B->h) {
            u32 q = (u32)((y - B->y0) * B->w + (x - B->x0));
            if (v == B->ours[j][q]) v = B->save[j][q];
        }
    }
    return v;
}
/* Sony's "For viewfinder" info screen (the LCD's panel while the EVF is used): the grey divider left of its icon
 * columns at x 458, top to bottom (PASM have a second one at 549, Auto and SCN only this one). 0 not, 1 with the battery at the bottom left (grey, 5..9 per channel: ~100 of
 * these places light, 0 in the Fn menu), 2 without (its Fn menu: "Change ... More" instead) */
static int ckinfo(const volatile u16 *o, int j) {
    int lines = 0, bright = 0;
    for (int y = 40; y < 440; y += 50) {
        u16 v = cksony(o, j, 458, y);
        u32 r = v >> 12, g = v >> 8 & 15, b = v >> 4 & 15;
        if ((v & 15) == 15 && r >= 3 && r <= 10 && g + 1 >= r && g <= r + 1 && b + 1 >= r && b <= r + 1) lines++;
    }
    if (lines < 7) return 0;                               /* 8 places, one may sit under an icon */
    for (int y = 446; y < 470; y += 2) for (int x = 16; x < 58; x += 2) {
        u16 v = cksony(o, j, x, y);
        if ((v & 15) >= 12 && (v >> 12) >= 5 && (v >> 8 & 15) >= 5 && (v >> 4 & 15) >= 5) bright++;
    }
    return bright >= 10 ? 1 : 2;
}
static u32 ckt[4000];
static u32 ckd[4000];
static u8 ckb[4000];
static u32 cklt[200];
static u8 ckll[200];
static void odstatus(const char *s) { statusto(ODSTATUS, ODSTATUS ".t", s); }
/* Toasts waiting (TTFILE, from any of ours): a line each, "START END TEXT", START and END the times to show it from
 * and until, in ms of CLOCK_BOOTTIME, else CLOCK_MONOTONIC, as msclock (one that ended before it was taken is
 * dropped, so one written while this loop doesn't run never shows up late). Taken (renamed, so they are shown once;
 * a newer file replaces them) into TQ: up to TQMAX, text printable ASCII. How many; -1 when there was none. */
#define TQMAX 4
struct toast { u32 start, end; char text[64]; };
static int tnum(const char *b, int *i, u32 *v) {
    int k = *i; u32 t = 0;
    while (b[k] >= '0' && b[k] <= '9') t = t * 10 + (u32)(b[k++] - '0');
    if (k == *i || b[k] != ' ') return 0;
    *v = t; *i = k + 1;
    return 1;
}
static int ttake(struct toast *tq) {
    if (sc(SYS_RENAME, (long)TTFILE, (long)TTFILE ".r", 0, 0, 0) < 0) return -1;
    char b[400]; int k = 0, r;
    int f = sc(SYS_OPEN, (long)TTFILE ".r", 0, 0, 0, 0);
    if (f < 0) return -1;
    while (k < (int)sizeof b - 1 && (r = sc(SYS_READ, f, (long)(b + k), (long)sizeof b - 1 - k, 0, 0)) > 0) k += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    b[k] = 0;
    int n = 0;
    for (int i = 0; b[i] && n < TQMAX; ) {
        struct toast *t = &tq[n];
        int m = 0;
        if (tnum(b, &i, &t->start) && tnum(b, &i, &t->end))
            for (; b[i] && b[i] != '\n'; i++) if (b[i] >= 32 && b[i] < 127 && m < (int)sizeof t->text - 1) t->text[m++] = b[i];
        t->text[m] = 0;
        while (b[i] && b[i] != '\n') i++;
        if (b[i]) i++;
        if (m && (int)(t->end - t->start) > 0 && t->end - t->start <= 60000) n++;
    }
    return n;
}
/* the toast's box for TEXT in font F: as wide as the text needs (never shortened: Peter, 2026-12-13), centred on CX
 * but kept between L and R if it fits there (moved inwards just enough: Sony's icons beside it), else over them,
 * within the screen (a text wider than the screen loses its ends); top at Y; the clock's look (grey, rounded, text
 * white at 11/15) */
static void tmake(const struct tffont *f, const char *t, int cx, int l, int r, int y) {
    int tw = tfwidth(f, t), w = tw + 24;
    if (w > TBW) w = TBW;
    int x0 = cx - w / 2;
    if (x0 + w > r) x0 = r - w;
    if (x0 < l) x0 = l;
    if (x0 + w > OSDW) x0 = OSDW - w;
    if (x0 < 0) x0 = 0;
    tbox.w = w; tbox.x0 = x0; tbox.y0 = y;
    for (int yy = 0; yy < CKH; yy++) for (int x = 0; x < w; x++) tbsrc[yy * w + x] = inround(x, yy, w, CKH, 6) ? 0x8886 : 0;
    int base = (CKH - (f->digbottom - f->digtop)) / 2 - f->digtop;
    tftext(f, tbsrc, w, CKH, (w - tw) / 2, base, 11, t);
}
int clocktest(const char *s) {
    u32 secs_ = 0;
    if (!dec(s, &secs_) || !secs_ || secs_ > 600) { out("error usage"); return 1; }
    return osdrun(secs_, 0);
}
/* a stop waiting (SIGTERM or SIGINT, held off by hold) */
static int stopping(void) {
    u32 set[2] = {0, 0};
    return sc(SYS_RT_SIGPENDING, (long)set, 8, 0, 0, 0) == 0 && (set[0] & (1u << (15 - 1) | 1u << (2 - 1)));
}
/* the loop's or the test's way of saying what went wrong: its status file, or printed */
static int odfail(int loop, const char *what, u32 n, int code) {
    char b[80]; int k = scat(b, 0, what);
    if (n != ~0u) { k = scat(b, k, " "); scatn(b, k, n); }
    if (loop) odstatus(b); else out(b);
    return code;
}
/* the shutdown screen's timing log (RAM): a line per frame shown while the picture is up */
#define SDLOG "/android/dev/a7hacks.sd.log"
static int sdlogf = -1;
static void sdlog(u32 t, int due, int was, u32 dec_us, u32 show_us) {
    if (sdlogf < 0) return;
    char b[80]; int k = scatn(b, 0, t / 1000); k = scat(b, k, " ms: frame "); k = scatn(b, k, (u32)due);
    k = scat(b, k, " (was "); k = scatn(b, k, (u32)(was + 1)); k = scat(b, k, "), decoded "); k = scatn(b, k, (u32)(due - was));
    k = scat(b, k, " in "); k = scatn(b, k, dec_us / 1000); k = scat(b, k, " ms, shown in "); k = scatn(b, k, show_us / 1000);
    k = scat(b, k, " ms\n");
    sc(SYS_WRITE, sdlogf, (long)b, k, 0, 0);
}
/* after the hold: the display's layers (0xf3440144) T us after it began, and what that made us do */
static void sdloglayers(u32 t, u32 v, const char *what) {
    if (sdlogf < 0) return;
    char b[80], x[12]; int k = scatn(b, 0, t / 1000); k = scat(b, k, " ms: layers "); k = scat(b, k, xstr(v, x));
    k = scat(b, k, what); k = scat(b, k, "\n");
    sc(SYS_WRITE, sdlogf, (long)b, k, 0, 0);
}
/* an app's frame painted over after the hold: was that buffer on screen before, and after */
static void sdlogfix(u32 t, int before, int after, u32 us) {
    if (sdlogf < 0) return;
    char b[80]; int k = scatn(b, 0, t / 1000); k = scat(b, k, " ms: app's frame painted over, ");
    k = scat(b, k, before ? "shown already" : after ? "shown meanwhile" : "hidden"); k = scat(b, k, ", in ");
    k = scatn(b, k, us / 1000); k = scat(b, k, " ms\n");
    sc(SYS_WRITE, sdlogf, (long)b, k, 0, 0);
}
static void sdlogpaused(const int *pid, int n, u32 us) {
    if (sdlogf < 0) return;
    char b[80]; int k = scat(b, 0, "app stopped:");
    for (int i = 0; i < n; i++) { k = scat(b, k, " "); k = scatn(b, k, (u32)pid[i]); }
    k = scat(b, k, " in "); k = scatn(b, k, us / 1000); k = scat(b, k, " ms\n");
    sc(SYS_WRITE, sdlogf, (long)b, k, 0, 0);
}
/* the loop's status: "on PLACE FONT", then " shutdown WHAT" while the switch is on (sdin's answer) */
static void odsay(const char *place, const char *font, const char *sdwhat) {
    char b[80]; int k = scat(b, scat(b, 0, "on "), place); k = scat(b, scat(b, k, " "), font);
    if (sdwhat) scat(b, scat(b, k, " shutdown "), sdwhat);
    odstatus(b);
}
int osdrun(u32 secs_, int loop) {
    if (loop) hold(1);                                    /* for good: a stop is looked for every round */
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) return odfail(loop, "error open /dev/mem", ~0u, 2);
    findprocs(0);
    if (!npids) return odfail(loop, "error noui", ~0u, 1);
    nstreams = 0; wantstream = 1; int r = readmaps(pids[0]); wantstream = 0;
    if (r < 0) return odfail(loop, "error maps", ~0u, 2);
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) return odfail(loop, "error OSD buffers:", (u32)nb, 2);
    for (int j = 0; j < 2; j++)
        if ((buf[j] & 4095) || (u32)(buf[j] - RAM_LO) >= RAM_SIZE || RAM_SIZE - (buf[j] - RAM_LO) < OSDLEN) return odfail(loop, "error OSD buffer not in RAM", ~0u, 2);
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (rf < 0) return odfail(loop, "error open /dev/mem", ~0u, 2);
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3441000u >> 12));
    sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    if ((unsigned long)rm >= 0xfffff000ul) return odfail(loop, "error mmap register", ~0u, 2);
    const volatile u32 *reg = (const volatile u32 *)(rm + 0x320);
    if (*reg != buf[0] && *reg != buf[1]) return odfail(loop, "error OSD register is neither buffer", ~0u, 2);
    int sf = sc(SYS_OPEN, (long)"/dev/stream", 2 | 0x101000 /* O_RDWR | O_SYNC */, 0, 0, 0);
    if (sf < 0) return odfail(loop, "error open /dev/stream", ~0u, 2);
    volatile u16 *o[2];
    for (int j = 0; j < 2; j++) {
        long m = sc6(SYS_MMAP2, 0, OSDLEN, 3, 1, sf, (long)(buf[j] >> 12));
        if ((unsigned long)m >= (unsigned long)-4095L) return odfail(loop, "error mmap", ~0u, 2);
        o[j] = (volatile u16 *)m;
    }
    /* the places: LCD (right edge at x 630, where Sony's battery icon ends; just under it), EVF (top bar, right of
     * the battery icon), menu (bottom left); 0 is none */
    /* (the info screen's 447: our digits centred on its battery percentage and icon, row 461; Peter's eye) */
    static const short px[5] = {0, 630 - CKW, 638 - CKW, 16, 134}, py[5] = {0, 34, 0, 442, 447};
    /* the EVF's top bar: only the text, like Sony's own there, in the small size (digits 15 px, as its battery
     * percentage), opaque like Sony's there, their bottom on Sony's (row 19), the left edge where the big text's
     * was (x 535: Peter's gap) */
    static const u8 pbg[5] = {0, 1, 0, 1, 1};
    static const char *const pname[5] = {"none", "LCD", "EVF", "menu", "info"};
    const volatile u32 *lvreg = (const volatile u32 *)(rm + 0x220);
    int of = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    long om = of < 0 ? -1 : sc6(SYS_MMAP2, 0, 0x1000, 1, 1, of, (long)(0xf3440000u >> 12));
    if (of >= 0) sc(SYS_CLOSE, of, 0, 0, 0, 0);
    if ((unsigned long)om >= 0xfffff000ul) return odfail(loop, "error mmap 0xf3440000", ~0u, 2);
    const volatile u32 *outsize = (const volatile u32 *)(om + 0x434);      /* height << 16 | width */
    const volatile u32 *layers = (const volatile u32 *)(om + 0x144);       /* bit 0: the video layer */
    int place = 0, menu = 0, info = 0;
    clk.on = tbox.on = 0;
    /* a toast (see ttake): bottom centre, per place (none, LCD, EVF, menu, info): above the LCD's and EVF's black
     * bottom bar; in the menus' bar (the clock is at its left end); on the info screen, whose bottom bar is full,
     * between the histogram and that bar, centred in the panel left of the icon columns (Peter, 2026-12-13: bottom
     * centre, one line, where the clock is). A long one moves inwards from what's beside it (Peter: centred unless
     * it doesn't fit): LCD the icon column left (to x 62) and the ISO icon right (from 480), menus our clock left
     * (to 128) and Sony's back icon right, info the icon columns' divider (458). */
    static const short tcx[5] = {0, 320, 320, 320, 229}, ty[5] = {0, 392, 420, 442, 412},
                       tl[5] = {0, 66, 10, 136, 10}, tr[5] = {0, 474, 630, 590, 450};
    static struct toast tq[TQMAX];
    int tqn = 0, tcur = -1, tplace = 0, tnew = 0, tfresh = 0;
    u32 lv = *lvreg, lvflip = 0, nl = 0, back = 0, rounds = 0;
    /* the font, as Sony's text has it (the switches as the app wrote them) */
    swread();
    const struct tffont *fbig = &tfbig, *fsmall = &tfsmall;
    const char *fname = "comic";
    if (!(sw & SW_FONT)) {
        if (univload()) { fbig = &univ[0]; fsmall = &univ[1]; fname = "univers"; }
        else fname = "comic-nounivers";
    }
    long t, last = -1; int off;
    u32 t0 = usnow(), nr = 0, rp = 0, maxd = 0, sums = 0, ticks = 0, missed = 0;
    /* the camera's clock: read at its tick once a minute (a read every 50 ms until its second changes, ~1 s at
     * most), counted on in between with our own clock, CLOCK_BOOTTIME (it counts through a suspend, as Sony's
     * clock does) where the kernel has it, else CLOCK_MONOTONIC; every 5 s one read to check (a suspend, Sony's
     * clock set: NTP, its menu, summer time), and at once anew if it disagrees. Reading it 20 times a second
     * cost ~1 % of a core in kernel time (2026-12-13). */
    long ts_[2];
    int bt = sc(SYS_CLOCK_GETTIME, 7, (long)ts_, 0, 0, 0) == 0 ? 7 : 1;
    int synced = 0, syncing = 0;
    long tb = 0, sy = -1;                                 /* the camera's second at b0; the one seen when syncing began */
    u32 b0 = 0, syncat = 0, checkat = 0, sylast = 0, systart = 0;
    /* the shutdown screen (see there), while its switch is on; the clock and toasts only while osd is */
    int osdon = (sw & SW_OSD) != 0, sdst = 0;      /* sdst: 0 waiting, 1 showing (Sony held), 2 showing (let go) */
    u32 sdt = 0, sdt0 = 0, sdnext = 0;               /* sdnext: when the next frame is due (usnow) */
    int sdapp = 0; u32 sdlay = 0;                    /* an app is stopped (sdpause); the layers as last logged */
    const char *sds = sw & SW_SHUTDOWN ? sdin(pids[0]) : 0;
    if (sd.fd >= 0 && sd.gif) sd.thr = sdspawn();      /* (without it, this loop decodes itself: slower) */
    if (loop) odsay("none", fname, sds);
    for (;;) {
        u32 now = usnow() - t0;                           /* wraps after 71 min: only differences count */
        if (loop ? stopping() : now >= secs_ * 1000000u) break;
        /* the shutdown screen: a request from the cave (Sony's switch-off held) -> the picture, the shown buffer
         * first; after shutdown's seconds Sony goes on, the picture stays until the display shows neither layer
         * (or 1.5 s), then both buffers go transparent and our boxes start afresh */
        if (sd.fd >= 0) {
            u32 w[2], one = 1, two = 2;
            if (sdrw(sd.base + SD_DATA, w, 8, 0) == 0) {
                if (!sdst && w[0] && !w[1]) {
                    sdrw(sd.base + SD_DATA + 4, &one, 4, 1);
                    int j = *reg == buf[1];
                    sdlogf = sc(SYS_OPEN, (long)SDLOG, 01 | 0100 | 01000, 0644, 0, 0);   /* (anew each switch-off) */
                    int fp[4], fn = sdpause(fp, 4);   /* the Android app in front: its frames would flip the picture away */
                    sdapp = fn > 0;
                    if (fn) sdlogpaused(fp, fn, usnow() - t0 - now);
                    if (fn) j = *reg == buf[1];       /* (a last frame of it may have come through) */
                    u32 ta = usnow();
                    sdsnapshot(o[j], j);
                    if (sd.thr) {                      /* frame 0 from the thread (decoded long before; else wait) */
                        for (int i = 0; i < 40 && sdready() != 0; i++) { long ts[2] = {0, 5000000}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
                        if (sdready() == 0) { sd.cur = sdf.slot; sd.curi = 0; }
                        else { sd.cur = sdf.snap; sd.curi = 0; }   /* (not there: Sony's OSD as it is, frames follow) */
                    } else { if (sd.gif) { greset(); sd.curi = -1; } sdgo(0); }
                    u32 tb = usnow();
                    sdshow(o[j], j);                  /* the shown buffer only: Sony doesn't flip during the hold */
                    if (sd.thr) sdtaken();
                    sdlog(0, 0, -1, tb - ta, usnow() - tb);
                    sdnext = ta + sdf.ms[0] * 1000;
                    sdst = 1; sdt = sdt0 = now;
                } else if (sdst) {
                    /* an animation: the next frame when it is due, but not once Sony goes on: a frame paint (~47 ms)
                     * made the repaint over Sony's last, empty OSD late, one frame of live view showed (2026-12-14).
                     * Always the next one, never a jump ahead: each GIF frame builds on the one before, so a late loop
                     * had to decode the ones in between too, fell further behind each time and showed a third of
                     * them (2026-12-16). Late, the time goes on from now (a little slower, every frame shown). */
                    int fi = sd.curi;
                    u32 tn = usnow();
                    if (sdst == 1 && sd.n > 1 && (int)(tn - sdnext) >= 0) {
                        if (!sd.thr) fi = sd.curi + 1 >= (int)sd.n ? 0 : sd.curi + 1;
                        else { int q = sdready(); if (q >= 0) fi = q; }   /* (not decoded yet: next round) */
                    }
                    int j = *reg == buf[1];
                    if (fi != sd.curi) {
                        int was = sd.curi; u32 ta = usnow();
                        if (sd.thr) { sd.cur = sdf.slot; sd.curi = fi; } else sdgo(fi);
                        u32 tb = usnow();
                        sdshow(o[j], j);
                        if (sd.thr) sdtaken();
                        sdlog(now - sdt0, fi, was, tb - ta, usnow() - tb);
                        u32 d = sdf.ms[fi] * 1000;
                        sdnext = tn - sdnext > d ? tn + d : sdnext + d;   /* more than a frame late: on from when it was shown */
                    }
                    else for (int k = 0; k < 2; k++) if ((sdst == 2 || k == j) && sddamaged(o[k], sdapp)) {
                        u32 ta = usnow();
                        sdpaint(o[k], k);
                        if (sdapp && sdst == 2) sdlogfix(now - sdt0, k == j, (*reg == buf[1]) == k, usnow() - ta);
                    }
                    if (sdst == 1 && (!w[0] || now - sdt >= swms * 1000u)) {
                        sdpaint(o[!j], !j);               /* the other buffer too, before Sony draws and flips */
                        sdrw(sd.base + SD_DATA + 4, &two, 4, 1); sdst = 2; sdt = now;
                        sdlay = *layers; sdloglayers(now - sdt0, sdlay, ", Sony goes on");
                        sdresume();                       /* now: Sony's switch-off waits for the app */
                    }
                    else if (sdst == 2 && (!(*layers & 3) || now - sdt > 1500000u)) {
                        u32 l = *layers;
                        sdloglayers(now - sdt0, l, l & 3 ? ", still on: picture away" : ", off: picture away");
                        sdclear(o[0]); sdclear(o[1]);
                        clk.on = tbox.on = 0; place = 0; tplace = 0; sdst = 0;
                        if (sdlogf >= 0) { sc(SYS_CLOSE, sdlogf, 0, 0, 0, 0); sdlogf = -1; }
                        if (sd.thr) { sd.gen++; sdpoke(); }          /* the thread: frame 0 again, for the next time */
                    }
                    else if (sdst == 2 && *layers != sdlay) { sdlay = *layers; sdloglayers(now - sdt0, sdlay, ""); }
                }
            }
        }
        /* where: the live view's flips, else a menu (not while the picture is up: it could look like one) */
        u32 v = *lvreg;
        if (v != lv) { lv = v; lvflip = now; }
        u32 outw = *outsize & 0xffff;
        if (!(rounds++ & 3) && !sdst) {                   /* every 4th round: a menu doesn't come that fast */
            int j = *reg == buf[1];
            info = ckinfo(o[j], j);
            menu = ckmenu(o[j], j);
        }
        int want = !osdon || !(*layers & 1) ? 0 : info ? (info == 1 ? 4 : 0) : menu ? 3
                 : now - lvflip < 500000 ? (outw == 0x400 ? 2 : outw == 0x280 ? 1 : 0) : 0;
        if (want != place) {
            if (clk.on) back += brestore(o, &clk);
            place = want;
            if (nl < 200) { cklt[nl] = now / 1000; ckll[nl] = (u8)place; nl++; }
            if (loop) odsay(pname[place], fname, sds);
            if (place) { clk.x0 = px[place]; clk.y0 = py[place]; bplace(o, &clk); last = -1; }
        }
        u32 ms = msclock(bt);
        /* toasts: new ones looked for every 8th round (~0.1 s); the one due shown where the clock may be (while the
         * screen doesn't allow it, its time runs on) */
        if (osdon && !(rounds & 7)) { int n = ttake(tq); if (n >= 0) { tqn = n; tcur = -1; tnew = 1; } }
        int cur = -1;
        for (int k = 0; k < tqn && cur < 0; k++) if ((int)(ms - tq[k].start) >= 0 && (int)(tq[k].end - ms) > 0) cur = k;
        if (cur != tcur) { tcur = cur; tnew = 1; }
        int twant = tcur >= 0 ? place : 0;
        if (twant != tplace || tnew) {
            if (tbox.on) back += brestore(o, &tbox);
            tplace = twant; tnew = 0;
            if (tplace) { tmake(fbig, tq[tcur].text, tcx[tplace], tl[tplace], tr[tplace], ty[tplace]); bplace(o, &tbox); tfresh = 1; }
        }
        if (!place) {                                     /* no clock: only a change of screen (or a switch-off) to notice */
            /* the app goes on and draws a few more frames until the display is off: no sleep then (10 ms at least),
             * its frame in the hidden buffer has to be painted over before the flip */
            if (sdst == 2 && sdapp) { sc(158 /* sched_yield */, 0, 0, 0, 0, 0); continue; }
            long ts[2] = {0, sdst ? 5000000 : 30000000};
            sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
            continue;
        }
        int fresh = 0;
        if (!syncing && (!synced || ms - syncat >= 60000)) { syncing = 1; sy = -1; systart = sylast = ms - 50; }
        if (!syncing && synced && ms - checkat >= 5000) {   /* the check: one read */
            checkat = ms;
            u32 frac = (ms - b0) % 1000;
            if (udread(&t, &off) == 1 && t != tb + (long)((ms - b0) / 1000) && frac > 100 && frac < 900) { syncing = 1; sy = -1; systart = sylast = ms - 50; }
        }
        if (syncing && ms - sylast >= 50) {
            sylast = ms;
            if (udread(&t, &off) == 1) {
                if (sy < 0) sy = t;
                else if (t != sy || ms - systart > 2000) {      /* its tick (or no tick in 2 s: take it as is) */
                    tb = t; b0 = ms; synced = 1; syncing = 0; syncat = checkat = ms;
                }
            } else if (ms - systart > 2000) syncing = 0, syncat = ms;   /* unreadable: try again in a minute */
        }
        if (synced) {
            t = tb + (long)((ms - b0) / 1000);
            if (t != last) {
                last = t; ticks++; fresh = 1;
                long d = t % 86400;
                char txt[9] = {(char)('0' + d / 36000), (char)('0' + d / 3600 % 10), ':', (char)('0' + d / 600 % 6),
                               (char)('0' + d / 60 % 10), ':', (char)('0' + d % 60 / 10), (char)('0' + d % 10), 0};
                /* the box: grey, rounded (radius 6), the text centred in it */
                for (int y = 0; y < CKH; y++) for (int x = 0; x < CKW; x++) cksrc[y * CKW + x] = pbg[place] && inround(x, y, CKW, CKH, 6) ? 0x8886 : 0;
                if (place == 2) tftext(fsmall, cksrc, CKW, CKH, (CKW - tfwidth(fbig, txt)) / 2, 20 - fsmall->digbottom, 15, txt);
                else {
                    int tw = tfwidth(fbig, txt), base = (CKH - (fbig->digbottom - fbig->digtop)) / 2 - fbig->digtop;
                    tftext(fbig, cksrc, CKW, CKH, (CKW - tw) / 2, base, 11, txt);
                }
            }
        }
        u32 shown = *reg == buf[1];
        for (int j = 0; j < 2; j++) {
            /* the clock: counted for the test's report */
            if (fresh || bdamaged(o[j], j, &clk)) {
                u32 p0 = usnow();
                bpaint(o[j], j, &clk);
                u32 dt = usnow() - p0;
                rp++; sums += dt; if (dt > maxd) maxd = dt;
                if (!fresh && (u32)j == shown) missed++;
                if (!loop && nr < 4000) { ckt[nr] = now / 1000; ckd[nr] = dt; ckb[nr] = (u8)(j | ((u32)j == shown) << 1 | fresh << 2); nr++; }
            }
            if (tbox.on && (tfresh || bdamaged(o[j], j, &tbox))) bpaint(o[j], j, &tbox);
        }
        tfresh = 0;
        /* the shortest sleep there is: the kernel's timers have 10 ms resolution (no high-resolution timers), so a
         * round is 10-20 ms. Sony flips to a fresh buffer 20-45 ms after drawing it and a repaint takes ~3 ms: mostly
         * in time, now and then a frame late. ~3 % of a core with the damage check on every 4th row and column and
         * the menu check every round (measured 2026-12-13); now every 8th and every 4th round. */
        long ts[2] = {0, 5000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
    if (clk.on) back += brestore(o, &clk);
    if (tbox.on) back += brestore(o, &tbox);
    if (sdst) {                                       /* stopped while the picture was up: away with it, Sony goes on */
        u32 two = 2;
        sdclear(o[0]); sdclear(o[1]);
        if (sdst == 1) sdrw(sd.base + SD_DATA + 4, &two, 4, 1);
    }
    sdresume();
    sdstop();                                         /* (before this thread ends: the process would stay) */
    sdout();
    for (int j = 0; j < 2; j++) sc(SYS_MUNMAP, (long)o[j], OSDLEN, 0, 0, 0);
    sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0); sc(SYS_MUNMAP, om, 0x1000, 0, 0, 0); sc(SYS_CLOSE, sf, 0, 0, 0, 0);
    if (loop) { odstatus("off"); return 0; }
    for (u32 e = 0; e < nl; e++) { say("place "); sayn(cklt[e]); say(" "); say(pname[ckll[e]]); say("\n"); }
    for (u32 e = 0; e < nr; e++) {
        if (ckb[e] & 4) continue;                            /* the per-second ones: only counted */
        say("repaint "); sayn(ckt[e]); say(ckb[e] & 1 ? " B" : " A"); say(ckb[e] & 2 ? " shown " : " hidden "); sayn(ckd[e]); say(" us\n");
    }
    out("clock test: "); outn(ticks); out(" seconds shown, "); outn(rp); out(" paints (max "); outn(maxd); out(" us, average ");
    outn(rp ? sums / rp : 0); out(" us), "); outn(missed); out(" after Sony had already flipped; Sony's pixels back in "); outn(back);
    return 0;
}
