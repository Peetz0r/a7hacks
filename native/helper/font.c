/* font.c: the UI's fonts and Android's, in Comic Relief: the font's part of the UI patcher (patcher.c,
 * --font-patcher, --font-restore). */
#include "a7hacks.h"

/* ---- UI font (mode F) ---- */
#include "fontpatch.h"
/* the font's license notice travels with its outlines ("strings liba7hacks.so" shows it); full text: app/src/main/assets/fonts/ComicRelief-OFL.txt */
__attribute__((used)) static const char fontnotice[] =
    "Font outlines from Comic Relief (Regular and Bold), Copyright 2013 The Comic Relief Project Authors "
    "(https://github.com/loudifier/Comic-Relief), licensed under the SIL Open Font License, Version 1.1 "
    "(https://openfontlicense.org); modified to fit the camera's Univers font and the lettering of its icons.";
/* Android's default font (system_fonts.xml: the first family, for the launcher, its menus and every app that
 * doesn't bring its own) is the very same Univers as the one inside FONTFILE, byte for byte, at FP_AT
 * (generate/camera.py UNIVERS_AT): so the same ranges, FP_AT earlier. Every Android process maps the file
 * shared (Skia's SkMMAPStream), so our bytes in its cached pages reach them all at once; and since its pages
 * stay mapped they can't be dropped from the cache to put Univers back: forig reads the originals from flash.
 * Its bold (Roboto Bold) gets Comic Relief Bold, with its whole glyph table shared out anew (rp_*: the table,
 * 'loca', 'maxp' and the I's lsb), and its icon font (an older one, a subset of the camera's) the camera's
 * icons' new bytes (aip_ref: the ip_* range each takes them from). Android's files are pfs[AF] and on. */
#define FP_AT 53808u
#define AFONT_SIZE 377056u
#define RB 3                      /* Roboto Bold */
#define AI 4                      /* the icons */
static const u8 afont_head[] = {0x00,0x01,0x00,0x00,0x00,0x13,0x01,0x00,0x00,0x04,0x00,0x30,0x47,0x44,0x45,0x46};
static u32 afp_off[FP_COUNT];
static u32 afp_src[FP_COUNT];
static u32 rp_src[RP_COUNT];
static u32 aip_src[AIP_COUNT];
static u16 aip_dlen[AIP_COUNT];
/* the files we change: the UI font, the icon font (whose icons have lettering in them), Android's fonts */
static u32 fp_src[FP_COUNT];
static u32 ip_src[IP_COUNT];
struct pf pfs[] = {
    {FONTFILE, FP_SIZE, fp_head, FP_COUNT, fp_off, fp_len, fp_dlen, fp_oldhash, fp_new, fp_src, 0},
    {ICONFILE, IP_SIZE, ip_head, IP_COUNT, ip_off, ip_len, ip_dlen, ip_oldhash, ip_new, ip_src, 0},
    {AFONTFILE, AFONT_SIZE, afont_head, FP_COUNT, afp_off, fp_len, fp_dlen, fp_oldhash, fp_new, afp_src, 0},
    {ABOLDFILE, RP_SIZE, rp_head, RP_COUNT, rp_off, rp_len, rp_dlen, rp_oldhash, rp_new, rp_src, 0},
    {AICONFILE, AIP_SIZE, aip_head, AIP_COUNT, aip_off, aip_len, aip_dlen, aip_oldhash, ip_new, aip_src, 0},
};
_Static_assert(sizeof pfs / sizeof pfs[0] == NPF, "NPF: the number of font files");
static u8 act[NPF];               /* the files the font patcher looks after (font switched off: none of them) */


/* maps file f (lock: and locks it, so its file-cache pages stay where they are): 0 ok, <0 error */
int fontmap(int f, int lock) {
    struct pf *P = &pfs[f];
    if (f == AF) for (int i = 0; i < FP_COUNT; i++) {
        if (fp_off[i] < FP_AT || fp_off[i] - FP_AT + fp_len[i] > AFONT_SIZE) return -2;
        afp_off[i] = fp_off[i] - FP_AT;
    }
    if (f == AI) {                /* the camera's icons' new bytes: where each one's twin starts in ip_new */
        u32 k = 0; int j = 0;
        for (int i = 0; i < AIP_COUNT; i++) {
            if (aip_ref[i] >= IP_COUNT || ip_len[aip_ref[i]] != aip_len[i]) return -2;
            for (; j < aip_ref[i]; j++) k += ip_dlen[j];
            if (j != aip_ref[i]) return -2;            /* aip_ref only goes up (gen.py makes it so) */
            aip_dlen[i] = ip_dlen[j]; aip_src[i] = k;
        }
    }
    int h = sc(SYS_OPEN, (long)P->path, 0, 0, 0, 0);
    if (h < 0) return -1;
    unsigned long long end = 0;
    if (sc(SYS_LLSEEK, h, 0, 0, (long)&end, 2) < 0 || end != P->size) { sc(SYS_CLOSE, h, 0, 0, 0, 0); return -2; }
    long a = sc6(SYS_MMAP2, 0, P->size, 1 /* PROT_READ */, 1 /* MAP_SHARED */, h, 0);
    sc(SYS_CLOSE, h, 0, 0, 0, 0);
    if ((unsigned long)a >= (unsigned long)-4095L) return -3;
    P->map = (const u8 *)a;
    if (lock && sc(SYS_MLOCK, a, P->size, 0, 0, 0) < 0) return -4;
    if (!same(P->map, P->head, 16)) return -2;
    u32 k = 0;
    if (f != AI) for (int i = 0; i < P->count; i++) { P->src[i] = k; k += P->dlen[i]; }
    return 0;
}
static void fontunmap(int f) { if (pfs[f].map) sc(SYS_MUNMAP, (long)pfs[f].map, pfs[f].size, 0, 0, 0); pfs[f].map = 0; }
/* range i of file f in RAM: 1 = new bytes, 0 = the original bytes (by their hash), -1 = something else */
int frange(int f, int i) {
    const struct pf *P = &pfs[f];
    const u8 *p = P->map + P->off[i];
    int n = P->dlen[i], z = 1;
    for (int k = n; k < P->len[i]; k++) if (p[k]) { z = 0; break; }
    if (z && same(p, P->data + P->src[i], n)) return 1;
    if (fnv(p, P->len[i]) == P->oldhash[i]) return 0;
    return -1;
}
/* writes the new bytes of range i of file f into the file's pages, via their physical addresses */
const u8 zeros[1024];
static int fset1(int f, int i);
int fset(int f, int i) { hold(1); int r = fset1(f, i); hold(0); return r; }
static int fset1(int f, int i) {
    const struct pf *P = &pfs[f];
    u32 va = (u32)(unsigned long)(P->map + P->off[i]);
    if (vrw(mypid, va, (u8 *)P->data + P->src[i], P->dlen[i], 1) <= 0) return -1;
    for (int k = P->dlen[i]; k < P->len[i]; ) {
        int n = P->len[i] - k; if (n > (int)sizeof zeros) n = sizeof zeros;
        if (vrw(mypid, va + k, (u8 *)zeros, n, 1) <= 0) return -1;
        k += n;
    }
    return frange(f, i) == 1 ? 0 : -1;
}


/* ---- Android's font back, from flash ----
 * As with the pictures (pics.c, picorig): the partition's block device has a cache of its own that never saw our
 * bytes, so the original bytes of range i of file f are still there, at the blocks the file system says the file
 * has (FIBMAP). Used only if they hash to the original's hash. */
static u8 forigb[65536];                /* a range is at most 64 KB (u16 lengths) */
static const u8 *forig(int f, int i) {
    static int devs[2] = {-2, -2};               /* the block devices of /usr (the UI's fonts) and AFONTMNT */
    const struct pf *P = &pfs[f];
    int u = P->path[1] == 'u';
    if (devs[u] == -2) devs[u] = mountdev(u ? "/usr" : AFONTMNT);
    int dev = devs[u];
    if (dev < 0) return 0;                       /* (a range always fits forigb) */
    int h = sc(SYS_OPEN, (long)P->path, 0, 0, 0, 0);
    if (h < 0) return 0;
    int bs = 0;
    const u8 *res = 0;
    if (sc(SYS_IOCTL, h, FIGETBSZ, (long)&bs, 0, 0) == 0 && bs > 0 && bs <= (int)sizeof pblk && !(bs & (bs - 1))) {
        u32 o = P->off[i], n = P->len[i], got = 0, sh = 0;   /* no division here: bs is a power of 2 */
        while ((1 << sh) < bs) sh++;
        for (u32 lb = o >> sh; got < n; lb++) {
            int b = (int)lb;
            if (sc(SYS_IOCTL, h, FIBMAP, (long)&b, 0, 0) != 0 || b <= 0) break;
            unsigned long long at = (unsigned long long)(u32)b * (u32)bs, pos;
            if (sc(SYS_LLSEEK, dev, (long)(at >> 32), (long)(u32)at, (long)&pos, 0) < 0) break;
            if (sc(SYS_READ, dev, (long)pblk, bs, 0, 0) != bs) break;
            u32 from = lb == o >> sh ? o & (u32)(bs - 1) : 0, m = (u32)bs - from;
            if (m > n - got) m = n - got;
            for (u32 j = 0; j < m; j++) forigb[got + j] = pblk[from + j];
            got += m;
        }
        if (got == n && fnv(forigb, (int)n) == P->oldhash[i]) res = forigb;
    }
    sc(SYS_CLOSE, h, 0, 0, 0, 0);
    return res;
}
/* Android apps keep images of the characters they have drawn (Skia's glyph cache), so a running app goes on
 * drawing the font it had. Once Android's font changed (either way), the launcher and the soft keyboard are
 * stopped; Android starts them again, drawing with the font as it is now. Never while the launcher is on screen:
 * Android then forgets its window, and the next one it makes stays black (its last mode, see lhidden). It waits
 * until the launcher is hidden, looking again every pass (arstep). Other apps get the new font when they next
 * start. */
/* Range i of file f half ours: Sony's original from flash is exactly the known one, and each page of the range in
 * memory holds either all Sony's bytes or all ours. That happens when the kernel dropped some of our pages while no
 * patcher held them (between one patcher's stop and the next one's start: a restart) and read them from flash
 * again, next to others still ours. Seen once 2026-12-18 ("badfile" after several restarts in a row, until a cold
 * boot). 1 = such a range, 0 = anything else (not the file we know: leave it alone). */
static int fhalf(int f, int i) {
    const struct pf *P = &pfs[f];
    const u8 *o = forig(f, i);
    if (!o) return 0;
    const u8 *p = P->map + P->off[i], *nw = P->data + P->src[i];
    int n = P->len[i], dl = P->dlen[i];
    for (int k = 0; k < n; ) {
        int e = k + 4096 - (int)((P->off[i] + (u32)k) & 4095);
        if (e > n) e = n;
        int sony = 1, ours = 1;
        for (int j = k; j < e; j++) {
            if (p[j] != o[j]) sony = 0;
            if (p[j] != (j < dl ? nw[j] : 0)) ours = 0;
        }
        if (!sony && !ours) return 0;
        k = e;
    }
    return 1;
}
/* every range of file f (mapped) exactly ours or Sony's, those half ours (fhalf) first put back to Sony's (from
 * flash, as --font-restore does; ours go in again as usual): 0, or -1 if any range is neither */
static int fknown(int f) {
    for (int i = 0; i < pfs[f].count; i++) {
        if (frange(f, i) >= 0) continue;
        if (!fhalf(f, i) || funset(f, i) != 0) return -1;
        ft.halves++;
    }
    return 0;
}
static const char *const arapps[] = {"com.sony.scalar.dlsys.scalaralauncher", "com.sony.scalar.dlsys.scalarasoftkeyboard"};
/* the launcher keeps its mode in this file: "BLACK" while it's hidden (behind the camera's screen or an app). No
 * file: it never ran, so hidden too. Anything else, also a file just being written: maybe on screen */
#define LASTMODE "/android/data/data/com.sony.scalar.dlsys.scalaralauncher/files/last_mode"
static int lhidden(void) {
    char b[8];
    int h = sc(SYS_OPEN, (long)LASTMODE, 0, 0, 0, 0);
    if (h < 0) return h == -2;            /* ENOENT */
    int r = sc(SYS_READ, h, (long)b, sizeof b, 0, 0);
    sc(SYS_CLOSE, h, 0, 0, 0, 0);
    return r >= 5 && same(b, "BLACK", 5) && (r == 5 || b[5] == '\n');
}
static int arwant;                        /* a restart still to do */
static void arestart(void) {
    static char cbuf[64];
    static int all[MAXPIDS];
    int n = numdir("/proc", all, MAXPIDS);
    for (int i = 0; i < n; i++) {
        int pid = all[i];
        char path[64]; procpath(path, pid, "cmdline");
        int h = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
        int r = h >= 0 ? sc(SYS_READ, h, (long)cbuf, sizeof cbuf - 1, 0, 0) : 0;
        if (h >= 0) sc(SYS_CLOSE, h, 0, 0, 0, 0);
        for (int a = 0; r > 0 && a < (int)(sizeof arapps / sizeof arapps[0]); a++) {
            int m = 0; while (arapps[a][m]) m++;
            if (r > m && same(cbuf, arapps[a], m) && !cbuf[m]) {
                sc(SYS_KILL, pid, 15 /* SIGTERM */, 0, 0, 0);
            }
        }
    }
}
/* the restart, if one is wanted and the launcher is hidden */
static void arstep(void) { if (arwant && lhidden()) { arwant = 0; arestart(); } }
/* puts range i of file f back as it is on flash (the file mapped): 0, or -1 */
int funset(int f, int i) {
    const u8 *o = forig(f, i);
    if (!o) return -1;
    if (memfd < 0) memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (!mypid) mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    hold(1);
    int r = vrw(mypid, (u32)(unsigned long)(pfs[f].map + pfs[f].off[i]), (u8 *)o, pfs[f].len[i], 1);
    hold(0);
    return r > 0 && frange(f, i) == 0 ? 0 : -1;
}

/* The UI reads the fonts through buffered file reads (1 KB at a time, at 1 KB boundaries). A character that
 * crosses the edge of the block sitting in its buffer could come out half old and half new, so ranges that
 * cross the edge of such a block wait until the UI has moved on. The block ends at the read position.
 * winf says which of our files each read position is in. */
#define MAXWIN 16
static u32 win[MAXWIN];
static int winf[MAXWIN];
static int nwin;
static void findwindows(void) {
    nwin = 0;
    findprocs(0);
    static int fds[MAXPIDS];
    for (int k = 0; k < npids; k++) {
        char path[64], link[128];
        procpath(path, pids[k], "fd");
        int nf = numdir(path, fds, MAXPIDS);
        for (int i = 0; i < nf; i++) {
            char d[12], fdp[48], info[48];
            const char *name = dstr((u32)fds[i], d);
            int j = 0, t = 0; const char *q;
            for (q = "fd/"; *q; ) fdp[j++] = *q++;
            for (q = name; *q; ) fdp[j++] = *q++;
            fdp[j] = 0;
            procpath(path, pids[k], fdp);
            int l = sc(SYS_READLINK, (long)path, (long)link, sizeof link - 1, 0, 0);
            for (int f = 0; f < NPF; f++) {
                if (!act[f]) continue;
                const char *want = pfs[f].path; int m = 0; while (want[m]) m++;
                if (l != m || !same(link, want, m) || nwin >= MAXWIN) continue;
                t = 0;
                for (q = "fdinfo/"; *q; ) info[t++] = *q++;
                for (q = name; *q; ) info[t++] = *q++;
                info[t] = 0;
                procpath(path, pids[k], info);
                int h = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
                if (h >= 0) {
                    char b[128]; int r = sc(SYS_READ, h, (long)b, sizeof b - 1, 0, 0);
                    sc(SYS_CLOSE, h, 0, 0, 0, 0);
                    if (r > 5 && same(b, "pos:", 4)) {
                        u32 v = 0; int z = 4;
                        while (z < r && (b[z] == ' ' || b[z] == '\t')) z++;
                        while (z < r && b[z] >= '0' && b[z] <= '9') v = v * 10 + (b[z++] - '0');
                        win[nwin] = v; winf[nwin] = f; nwin++;
                    }
                }
            }
        }
    }
}
static int crossesedge(int f, int i) {
    u32 a = pfs[f].off[i], b = a + pfs[f].len[i];
    for (int w = 0; w < nwin; w++) {
        if (winf[w] != f) continue;
        u32 hi = win[w], lo = hi >= 1024 ? hi - 1024 : 0;
        int ina = a >= lo && a < hi, inb = b - 1 >= lo && b - 1 < hi;
        if (ina != inb) return 1;
        if (a < lo && b > hi) return 1;
    }
    return 0;
}
/* does the block in a read buffer of file f that ends at pos hold part of a changed character? */
static int winpatched(int f, u32 pos) {
    u32 lo = pos >= 1024 ? pos - 1024 : 0;
    for (int i = 0; i < pfs[f].count; i++) if (pfs[f].off[i] < pos && pfs[f].off[i] + pfs[f].len[i] > lo) return 1;
    return 0;
}

/* --font-restore: the original bytes aren't in this program, so drop the files' pages from the file cache instead (once
 * nobody has them locked); the UI's next reads then come from flash again. Returns how many ranges are still new. */
static int picsleft;            /* --font-restore: pictures still new (the UI keeps the picture files mapped, so their pages
                                   only go at the next start) */
static int fontwas;                     /* fontoff: font ranges that were ours when it began */
static int afput;                       /* fontoff: ranges of Android's font put back from flash */
static int fontoff1(void);
static int fontoff(void) { afput = 0; int r = fontoff1(); if (afput) arwant = 1; arstep(); return r; }
static int fontoff1(void) {
    int left = 0;
    fontwas = -1;
    for (int tries = 0; tries < 10; tries++) {
        left = 0; picsleft = picsnew(0);
        for (int f = 0; f < NPF; f++) {
            int r = fontmap(f, 0);
            if (r < 0) { if (f == 0) return r == -2 ? -2 : -1; continue; }
            for (int i = 0; i < pfs[f].count; i++) {
                int st = frange(f, i);
                if (st == 1 && f >= AF && funset(f, i) == 0) { st = 0; afput++; }   /* Android's: from flash (mapped, can't drop) */
                if (st < 0 && f == 0) left = -2; else if (st == 1 && left >= 0) left++;
            }
            fontunmap(f);
        }
        if (fontwas < 0) fontwas = left > 0 ? left : 0;
        if (left <= 0) return left;
        int h = sc(SYS_OPEN, (long)DROPCACHES, 1, 0, 0, 0);
        if (h >= 0) { sc(SYS_WRITE, h, (long)"1\n", 2, 0, 0); sc(SYS_CLOSE, h, 0, 0, 0, 0); }
        long ts[2] = {0, 300000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);   /* a just-stopped font patcher may still hold the lock for a moment */
    }
    return left;
}

/* ---- the font's part of the UI patcher (patcher.c) ----
 * The UI font, its icons and Android's fonts: their ranges go in once the UI's read buffers have moved past them
 * (findwindows), and stay (the files are mapped and locked while the patcher runs). Afterwards the UI's cached
 * glyphs and labels are drawn again (flushcache, labelflush; a read buffer still holding old bytes: once more when
 * it has moved on). */
struct ftst ft;
static u32 fwin[MAXWIN]; static int fwf[MAXWIN], nfwin = -1; static u32 fwt;   /* read positions at that flush (-1: no recheck) */
/* the font files mapped and locked, each only if it is exactly the one we know (font switched off: the camera's
 * own back); 0, or the patcher's exit code (status written) */
int fontstart(void) {
    for (int f = 0; f < NPF; f++) act[f] = 0;
    ft.noicons = ft.noandroid = ft.halves = 0;
    if (sw & SW_FONT) {
        int r = fontmap(0, 1);
        if (r < 0) {
            const char *e = r == -1 ? "error open font" : r == -2 ? "badfile" : r == -3 ? "error map" : "error lock";
            ftstatus(e); out(e); return r == -2 ? 3 : 2;
        }
        if (fknown(0) < 0) { ftstatus("badfile"); out("badfile"); return 3; }   /* not the file we know: touch nothing */
        act[0] = 1;
        /* the icons: only if it is exactly the file we know too */
        int ok = fontmap(1, 1) == 0 && fknown(1) == 0;
        if (ok) act[1] = 1; else { ft.noicons = 1; fontunmap(1); }
        /* Android's fonts: each only if it is exactly the file we know too */
        for (int f = AF; f < NPF; f++) {
            ok = fontmap(f, 1) == 0 && fknown(f) == 0;
            if (ok) act[f] = 1; else { ft.noandroid = 1; fontunmap(f); }
        }
    } else if (fontoff() == 0 && fontwas > 0) { flushcache(); labelflush(1); }   /* the font switched off: the
                                       camera's own (and what the UI drew in Comic, drawn again; the pictures held) */
    return 0;
}
/* how many ranges there are (once the pictures have their say: patcher.c), and nothing flushed yet */
void fontbegin(void) {
    ft.total = 0;
    for (int f = 0; f < NPF; f++) if (act[f]) ft.total += pfs[f].count;
    ft.cache = -2; ft.labels = -2;
}
/* the ranges not in yet, each once the UI's read buffers aren't on its edge (waiting up to 30 s from T0); Android's
 * apps drawn anew once its fonts are all in. -1: a write failed (status written) */
int fontstep(u32 t0) {
    int afw = 0;
    ft.done = ft.left = ft.wrote = 0;
    for (int f = 0; f < NPF; f++) if (act[f]) for (int i = 0; i < pfs[f].count; i++)
        { if (frange(f, i) == 1) ft.done++; else ft.left++; }
    if (ft.left) {
        findwindows();
        for (int f = 0; f < NPF; f++) if (act[f]) for (int i = 0; i < pfs[f].count; i++) {
            if (frange(f, i) == 1) continue;
            if (crossesedge(f, i) && secs() - t0 < 30) continue;    /* waits up to 30 s for the UI to move on (it
                                                                        mostly does within seconds; a buffer that stays
                                                                        put isn't being read from) */
            if (fset(f, i) < 0) { ftstatus("error write"); out("error write"); return -1; }
            ft.done++; ft.left--;
            if (f >= AF) afw++; else ft.wrote = 1;   /* the UI's caches: not for Android's fonts (arestart) */
        }
    }
    if (afw) {                            /* Android's font all in: the apps that show it now draw it anew */
        int al = 0;
        for (int f = AF; f < NPF; f++) if (act[f]) for (int i = 0; i < pfs[f].count; i++) if (frange(f, i) != 1) al++;
        if (!al) arwant = 1;
    }
    arstep();
    return 0;
}
/* the UI's cached glyphs and labels, after fontstep wrote */
void fontflush(void) {
    if (ft.wrote) {
        /* the UI's cached glyphs are now out of date. A block sitting in one of its read buffers still has
         * the old bytes, so characters drawn from it come out old once more: flush again when every such
         * buffer has moved on (the UI keeps a file open more than once, and some of those never move) */
        findwindows();
        ft.cache = flushcache();
        ft.labels = labelflush(1);          /* the labels drawn so far: drawn again when next wanted */
        nfwin = 0;
        if (ft.cache >= 0)
            for (int w = 0; w < nwin; w++) if (winpatched(winf[w], win[w])) { fwin[nfwin] = win[w]; fwf[nfwin] = winf[w]; nfwin++; }
        if (nfwin) fwt = secs(); else nfwin = -1;
    } else if (nfwin >= 0) {
        findwindows();
        int moved = 1;
        for (int w = 0; w < nfwin; w++) for (int v = 0; v < nwin; v++) if (fwin[w] == win[v] && fwf[w] == winf[v]) moved = 0;
        if (moved) { int c = flushcache(); if (c >= 0) { ft.cache = c; ft.labels = labelflush(1); } nfwin = -1; }
        else if (secs() - fwt > 3600) nfwin = -1;         /* not within an hour: leave it */
    }
    if (nold && ft.labels >= 0) labelflush(0);   /* the out-of-date labels that were in use: once they aren't */
}
/* --font-restore, once the other parts have put Sony's back (patcher.c): Sony's pictures back first, from flash
 * (pics.c, picorig). The font goes back by dropping the file cache (read again from flash): not while pictures of
 * ours are still in RAM (one whose original couldn't be had), as nothing would hold their pages any more, and one
 * read again from flash next to one still ours makes a picture half Sony's, half ours, which the camera can't
 * unpack (it restarted, scrolling a list of such pictures). Those go at the next start of the camera, and the font
 * with them. Returns the exit code. */
int fontrestore(void) {
    if ((picsleft = picsnew(1)) > 0) { ftstatus("off pics font"); out("off pics font"); return 0; }
    int left = fontoff();
    if (left == 0) {                 /* and the UI's cached Comic glyphs go stale */
        memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
        if (memfd >= 0) { flushcache(); labelflush(1); }   /* and the labels drawn in Comic get drawn again */
    }
    for (int i = 0; arwant && i < 30; i++) {       /* the launcher on screen: up to 30 s, then it keeps our font */
        long ts[2] = {1, 0};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
        arstep();
    }
    const char *e = left == 0 ? (picsleft ? "off pics" : "off") : left == -2 ? "badfile" : left < 0 ? "error open font" : "error still in RAM";
    ftstatus(e); out(e); return left == 0 ? 0 : 2;
}
