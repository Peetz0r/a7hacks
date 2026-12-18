/* patcher.c: the UI patcher (--font-patcher, --font-restore). One process that runs for as long as the camera does
 * and holds every page of Sony's files we change: a page of ours in the file cache stays ours only while some
 * process keeps it locked in RAM (unlocked, the kernel may drop it and read Sony's back from flash at any time;
 * one picture page read back next to one still ours is a broken picture, which restarted the camera once). So it
 * runs whatever the switches, and each part does its own work in turn, each by its switch:
 *  - the font (font.c): the UI font, its icons, Android's fonts, and the UI's cached glyphs and labels after;
 *  - the pictures and the text accent colour (pics.c);
 *  - the code patches (codepatch.c, peaking.c): the 24 hour time, F--, DISP Level, the peaking colour, the NFC link.
 * The status line (see the top of a7hacks.c) is built here from each part's (ft, pic, cp). */
#include "a7hacks.h"

void ftstatus(const char *s) { statusto(FTSTATUS, FTSTATUS ".t", s); }

static u32 tookf, tookp;              /* seconds the patcher took to get the font, the pictures in (0: not yet) */
static char last[80];                 /* the status line last written */
/* the font patcher's status line (see the top of a7hacks.c), written when it changed */
static void report(void) {
    char st[80]; int k = 0;
    if (!ft.left) {
        k = scat(st, k, "on "); k = scatn(st, k, (u32)ft.done);
        if (ft.cache == -1) k = scat(st, k, " nocache");
        else if (ft.cache >= 0) { k = scat(st, k, " c"); k = scatn(st, k, (u32)ft.cache); }
        if (ft.labels == -1) k = scat(st, k, " nolabels");
        else if (ft.labels >= 0) { k = scat(st, k, " t"); k = scatn(st, k, tctaken); }
    } else { k = scat(st, k, "partial "); k = scatn(st, k, (u32)ft.done); k = scat(st, k, "/"); k = scatn(st, k, (u32)ft.total); }
    if (pic.on && (!ft.left || pic.left)) {   /* pictures done (and while some are still to come: of how many) */
        k = scat(st, k, " p"); k = scatn(st, k, pic.done);
        if (pic.left) { k = scat(st, k, "/"); k = scatn(st, k, pic.done + (u32)pic.left); }
    }
    if (!ft.left) {
        if (pic.acc > 0) { k = scat(st, k, " a"); k = scatn(st, k, (u32)pic.acc); }
        if (cp.h24 > 0) { k = scat(st, k, " h"); k = scatn(st, k, cp.h24); }
        if (cp.lay > 0) { k = scat(st, k, " d"); k = scatn(st, k, cp.lay); }
        if (cp.iris > 0) { k = scat(st, k, " i"); k = scatn(st, k, cp.iris); }
        if (!pic.on && (sw & (SW_FONT | SW_ACCENT))) k = scat(st, k, " nopics");
        if (pic.on && pic.other) { k = scat(st, k, " q"); k = scatn(st, k, pic.other); }
        if (pic.on && pic.noroom) { k = scat(st, k, " r"); k = scatn(st, k, pic.noroom); }
        if (pic.on && pic.merged) { k = scat(st, k, " m"); k = scatn(st, k, pic.merged); }
        if (cp.nfc) k = scat(st, k, " u");
        if (cp.pk) { k = scat(st, k, " k"); char x[7]; for (int i = 0; i < 6; i++) x[i] = "0123456789abcdef"[(cp.pk >> (20 - 4 * i)) & 15]; x[6] = 0; k = scat(st, k, x); }
        if (pic.on && pic.texd >= 0) { k = scat(st, k, " g"); k = scatn(st, k, (u32)(pic.texd + (pic.texe > 0 ? pic.texe : 0) + (pic.texa > 0 ? pic.texa : 0))); }
        if (ft.noicons) k = scat(st, k, " noicons");
        if (ft.noandroid) k = scat(st, k, " noandroid");
        if (ft.halves) { k = scat(st, k, " x"); k = scatn(st, k, (u32)ft.halves); }
        if (tookf) { k = scat(st, k, " f"); k = scatn(st, k, tookf); }
        if (tookp) { k = scat(st, k, " s"); k = scatn(st, k, tookp); }
    }
    int changed = 0;
    for (int i = 0; ; i++) { if (st[i] != last[i]) { changed = 1; break; } if (!st[i]) break; }
    if (changed) { ftstatus(st); for (int i = 0; i <= k; i++) last[i] = st[i]; }
}

/* --font-patcher (on): put ours in and keep it there (runs forever); --font-restore: Sony's back */
int patcher(int on) {
    if (!on) {
        ftstatus("restoring");
        mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
        memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
        pkinit(-1);
        /* the text accent colour, the 12 hour time, ... back to Sony's (the peaking colour on screen too); the
         * code patches even without the data file */
        if (memfd >= 0) { if (havedata) colours(0); cpapply(0); pkgone(); }
        if (!havedata) { ftstatus("error data file"); out("error data file"); return 2; }
        return fontrestore();             /* the pictures, then the font */
    }
    if (!havedata) { ftstatus("error data file"); out("error data file"); return 2; }   /* (see data.c) */
    swread();
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (memfd < 0) { ftstatus("error open /dev/mem"); out("error open /dev/mem"); return 2; }
    mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    /* the pictures first (their pages locked whatever the switches), then the font, each file only if it is
     * exactly the one we know */
    picsetup();
    int r = fontstart();
    if (r) return r;
    picbegin();
    fontbegin();
    cpstart();
    u32 t0 = secs(); tookf = tookp = 0;   /* for the time it takes (fF, sS in the status) */
    sc(SYS_NICE, 19, 0, 0, 0, 0);     /* the camera comes first: unpacking and packing pictures takes a while */
    last[0] = 0;
    for (;;) {
        if (fontstep(t0) < 0) return 2;
        colstep();
        cpstep();
        if (picstep() && !ft.wrote) { int l = labelflush(1); if (l >= 0) ft.labels = l; }   /* all pictures in */
        fontflush();
        if (!tookf && !ft.left) { tookf = secs() - t0; if (!tookf) tookf = 1; }
        if (!tookp && pic.on && pic.state == 2) { tookp = secs() - t0; if (!tookp) tookp = 1; }
        report();
        picrecheck();
        /* while pictures are left only a moment (nice 19 already lets the camera go first): a quarter second
         * after every batch was about 50 s of the patcher's time */
        long ts[2] = {pic.left ? 0 : ft.left ? 1 : 10, pic.left ? 10000000 : 0};
        if (ts[0] != 10 || !cpidle(report)) sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
}
