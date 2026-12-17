/* peaking.c: focus peaking's "Custom" colour on the screen: av-cam's copies and the UI's (the lookup is codepatch.c's). */
#include "a7hacks.h"

/* The peaking colour for the menu's "Custom" (Sony's Yellow; codepatch.c): /android/dev/a7hacks.pk, written by the
 * app, "YYCBCR" (Y, Cb, Cr in hex, BT.601 as the camera uses them). None (or nonsense): Sony's Yellow. Sets pkon,
 * pkw; 1 = changed. */
static int pkread(void) {
    char t[16]; int on = 0; u8 w[4] = {0, 0, 0, 0};
    int f = sc(SYS_OPEN, (long)PKFILE, 0, 0, 0, 0);
    if (f >= 0) {
        int n = sc(SYS_READ, f, (long)t, sizeof t, 0, 0);
        sc(SYS_CLOSE, f, 0, 0, 0, 0);
        if (n >= 6) {
            on = 1;
            for (int i = 0; i < 6; i++) if (hexv(t[i]) < 0) on = 0;
            for (int i = 6; i < n; i++) if (t[i] != '\n' && t[i] != '\r' && t[i] != ' ') on = 0;
            if (on) for (int c = 0; c < 3; c++) w[2 - c] = (u8)(hexv(t[2 * c]) << 4 | hexv(t[2 * c + 1]));
        }
    }
    int ch = on != pkon || (on && (w[0] != pkw[0] || w[1] != pkw[1] || w[2] != pkw[2]));
    pkon = on; for (int i = 0; i < 4; i++) pkw[i] = on ? w[i] : 0;
    return ch;
}
/* While the camera shows peaking in the colour that was ours, the new one goes there at once too, so the app's
 * colour picker shows on the camera as it's moved: into av-cam's copies of the peaking settings it last got
 * (VDF's own per output, the display driver's latest-command holder and two more copies of it, the copy its
 * display task received, and that task's two states with two outputs each; each a word Y, Cb, Cr, 0x4N), which
 * it applies again on its own (a switch between LCD and EVF), and into the display hardware's colour register (channel A at 0xf3445148: Y, Cb, Cr in
 * bits 31..8). Each only if it holds exactly the colour that was ours (any other colour there, Sony's, or
 * Custom not chosen, stays: the camera takes the new one the next time it sets peaking), av-cam's only once
 * checksigs found its code the one we know (pkav). was, now: 0xYYCBCR. */
#define PKREG 0xf3445148u
/* av-cam's copies are found by their shape: in a peaking block a colour word (Y, Cb, Cr, and a byte 0x4N: 0x41 at
 * first, 0x4d for every colour on 2026-12-03, meaning unknown) follows the words on/off (0, 1), level (1..11), 0,
 * 0 and is followed by 0; taken only when it holds exactly the colour that was ours. Where they were (two areas
 * of av-cam's data) is looked through at every change, all of av-cam's data once the colour has stayed put a
 * moment (pkall). */
static u8 pkpg[4096];
static void pkavscan(u32 lo, u32 hi, u32 was, u32 now) {
    for (u32 a = lo; a < hi; a += 4096) {
        if (pread_(a, pkpg, 4096) < 0) return;
        for (u32 o = 16; o + 8 <= 4096; o += 4) {
            const u8 *c = pkpg + o;
            if (c[0] != (u8)(was >> 16) || c[1] != (u8)(was >> 8) || c[2] != (u8)was || (c[3] & 0xf0) != 0x40) continue;
            u32 on = rd32(c - 16), lv = rd32(c - 12);
            if (on > 1 || lv < 1 || lv > 11 || rd32(c - 8) || rd32(c - 4) || rd32(c + 4)) continue;
            u8 w[3] = {(u8)(now >> 16), (u8)(now >> 8), (u8)now};
            hold(1); pwrite_(a + o, w, 3); hold(0);
        }
    }
}
int pkav;
/* and libObj's own copy (it doesn't look the colour up again until the menu changes): a table in the UI's heap of 8 records of 7 bytes (02 00 Y Cb Cr output on/off), one per output and state.
 * Found by looking for 8 records holding the colour that was ours, once the colour has stayed put a moment (then
 * kept, and checked again before each use). */
#define PKREC 7
#define PKNREC 8
static int pkuipid;
static u32 pkuiva;
static int pktable(int pid, u32 va, u32 was) {       /* do the 8 records at va hold was? */
    u8 b[PKREC * PKNREC];
    if (vrw(pid, va, b, sizeof b, 0) <= 0) return 0;
    for (int i = 0; i < PKNREC; i++) {
        const u8 *r = b + i * PKREC;
        if (r[2] != (u8)(was >> 16) || r[3] != (u8)(was >> 8) || r[4] != (u8)was) return 0;
    }
    return 1;
}
static void pkfindui(u32 was, u32 now) {          /* the table holding was or (already) now */
    pkuipid = 0;
    findprocs(0);
    if (!npids) return;
    int pid = pids[0];
    heaponly = 1; int r = readmaps(pid); heaponly = 0;
    if (r < 0) return;
    for (int k = 0; k < nmaps; k++)
        for (u32 va = mstart[k]; va < mend[k]; va += 4096) {
            u32 pa; if (v2p(pid, va, &pa) <= 0) continue;
            if (pread_(pa, spage + 32, 4096) < 0) continue;
            u8 y0 = (u8)(was >> 16), y1 = (u8)(now >> 16);
            for (int j = 32; j + 2 + 3 <= 32 + 4096; j++) {
                u8 y = spage[j + 2];
                if (y != y0 && y != y1) continue;         /* the quick test first: most bytes go no further */
                for (int c = 0; c < 2; c++) {
                    u32 v = c ? now : was;
                    if (y == (u8)(v >> 16) && spage[j + 3] == (u8)(v >> 8) && spage[j + 4] == (u8)v
                        && pktable(pid, va + (u32)(j - 32), v)) { pkuipid = pid; pkuiva = va + (u32)(j - 32); return; }
                }
            }
        }
}
static void pkshow(u32 was, u32 now, int full) {
    /* the table we know holds the new colour already: nothing to look for (a sweep after the colour came in) */
    int have = pkuipid && pktable(pkuipid, pkuiva, now);
    if (!have && (!pkuipid || !pktable(pkuipid, pkuiva, was))) {
        pkuipid = 0;
        if (full) { pkfindui(was, now); have = pkuipid && pktable(pkuipid, pkuiva, now); }
    }
    if (!have && pkuipid) for (int i = 0; i < PKNREC; i++) {
        u8 w[3] = {(u8)(now >> 16), (u8)(now >> 8), (u8)now};
        hold(1); vrw(pkuipid, pkuiva + (u32)(i * PKREC) + 2, w, 3, 1); hold(0);
    }
    if (pkav && full) pkavscan(0x83dc0000u, 0x841c1000u, was, now);
    else if (pkav) { pkavscan(0x83ee0000u, 0x83f00000u, was, now); pkavscan(0x83fb0000u, 0x83fc0000u, was, now); }
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101002 /* O_RDWR | O_SYNC */, 0, 0, 0);
    if (f < 0) return;
    long m = sc6(SYS_MMAP2, 0, 0x1000, 3 /* PROT_READ | PROT_WRITE */, 1 /* MAP_SHARED */, f, (long)(PKREG >> 12));
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((unsigned long)m >= 0xfffff000ul) return;
    volatile u32 *r = (volatile u32 *)(m + (PKREG & 0xfffu));
    u32 v = *r;
    if (v >> 8 == (was & 0xffffff)) *r = (now & 0xffffff) << 8 | (v & 0xff);
    sc(SYS_MUNMAP, m, 0x1000, 0, 0, 0);
}
/* a new colour from the app: into the lookup (clock24), and onto the screen if it shows the one before */
#define PKSONY 0x1d21092u                /* Sony's Yellow: Y 0xd2, Cb 0x10, Cr 0x92 */
static u32 pkfirst;
static u32 pkchg;              /* the colour before a run of changes (for the full pass), when it last changed */
static u32 pkin_t;                      /* when ours came in (0: it isn't) */
void pkupdate(void) {
    u32 was = pkin, now = secs();
    if (pkread()) {
        clock24(1);
        /* Sony's Yellow (only that menu colour gives it) stands for ours when ours comes in or goes */
        u32 from = was ? was : PKSONY, to = pkin ? pkin : PKSONY;
        if (from != to && (was || pkin)) {
            pkshow(from, to, 0);
            if (!pkfirst) pkfirst = from;
            pkchg = now;
        }
        pkin_t = pkin ? (was ? pkin_t : now) : 0;
        if (pkin_t == 0 && pkin) pkin_t = 1;
        return;
    }
    if (pkfirst && now - pkchg >= 1) {   /* the colour has stayed put a second: all of av-cam's data, libObj's table */
        u32 to = pkin ? pkin : PKSONY;
        if (pkfirst != to) pkshow(pkfirst, to, 1);
        pkfirst = 0;
    }
    /* Ours came in before the camera had set peaking up (at a cold boot: the helper starts before it does), so
     * Sony's Yellow can turn up afterwards: for two minutes after, every 2 s, Sony's Yellow found in the register
     * and av-cam's copies becomes ours (and libObj's table, a longer look, at 10, 30, 60 and 120 s) */
    if (pkin && pkin_t && !pkfirst) {
        u32 age = now - pkin_t;
        static u32 last = 0xffffffffu;
        if (age <= 120 && age != last && !(age & 1)) {
            last = age;
            pkshow(PKSONY, pkin, age == 10 || age == 30 || age == 60 || age == 120);
        }
    }
}
void ftreport(char *st, char *last, int left, int done, int total, int cache, int labels, int pics,
                     u32 pdone, int pleft, int acc, int noicons, int noandroid) {
    int k = 0;
    if (!left) {
        k = scat(st, k, "on "); k = scatn(st, k, (u32)done);
        if (cache == -1) k = scat(st, k, " nocache");
        else if (cache >= 0) { k = scat(st, k, " c"); k = scatn(st, k, (u32)cache); }
        if (labels == -1) k = scat(st, k, " nolabels");
        else if (labels >= 0) { k = scat(st, k, " t"); k = scatn(st, k, tctaken); }
    } else { k = scat(st, k, "partial "); k = scatn(st, k, (u32)done); k = scat(st, k, "/"); k = scatn(st, k, (u32)total); }
    if (pics && (!left || pleft)) {   /* pictures done (and while some are still to come: of how many) */
        k = scat(st, k, " p"); k = scatn(st, k, pdone);
        if (pleft) { k = scat(st, k, "/"); k = scatn(st, k, pdone + (u32)pleft); }
    }
    if (!left) {
        if (acc > 0) { k = scat(st, k, " a"); k = scatn(st, k, (u32)acc); }
        if (h24in > 0) { k = scat(st, k, " h"); k = scatn(st, k, h24in); }
        if (layin > 0) { k = scat(st, k, " d"); k = scatn(st, k, layin); }
        if (irisin > 0) { k = scat(st, k, " i"); k = scatn(st, k, irisin); }
        if (!pics && (sw & (SW_FONT | SW_ACCENT))) k = scat(st, k, " nopics");
        if (pics && picother) { k = scat(st, k, " q"); k = scatn(st, k, picother); }
        if (pics && picnoroom) { k = scat(st, k, " r"); k = scatn(st, k, picnoroom); }
        if (pics && picmerged) { k = scat(st, k, " m"); k = scatn(st, k, picmerged); }
        if (nfcin) k = scat(st, k, " u");
        if (pkin) { k = scat(st, k, " k"); char x[7]; for (int i = 0; i < 6; i++) x[i] = "0123456789abcdef"[(pkin >> (20 - 4 * i)) & 15]; x[6] = 0; k = scat(st, k, x); }
        if (pics && texd >= 0) { k = scat(st, k, " g"); k = scatn(st, k, (u32)(texd + (texe > 0 ? texe : 0) + (texa > 0 ? texa : 0))); }
        if (noicons) k = scat(st, k, " noicons");
        if (noandroid) k = scat(st, k, " noandroid");
        if (tookf) { k = scat(st, k, " f"); k = scatn(st, k, tookf); }
        if (tookp) { k = scat(st, k, " s"); k = scatn(st, k, tookp); }
    }
    int changed = 0;
    for (int i = 0; ; i++) { if (st[i] != last[i]) { changed = 1; break; } if (!st[i]) break; }
    if (changed) { ftstatus(st); for (int i = 0; i <= k; i++) last[i] = st[i]; }
}

/* focus peaking's colour, Sony's again (clock24 put Sony's lookup back over ours, pkold): Sony's Yellow on the
 * screen too, where ours was */
void pkgone(void) {
    if (!pkold) return;
    u32 w = pkold; pkold = 0;
    if (pkav < 0) pkav = checksigs() > 0;
    pkshow(w, PKSONY, 1);
}
