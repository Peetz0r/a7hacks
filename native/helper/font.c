/* font.c: the font patcher (--font-patcher, --font-restore): the UI's fonts and Android's, and the loop that also does
 * the pictures (pics.c), the text colours and Sony's code patches (codepatch.c), peaking (peaking.c). */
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
int mypid;

void ftstatus(const char *s) { statusto(FTSTATUS, FTSTATUS ".t", s); }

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
static u32 fnv(const u8 *p, int n) { u32 h = 0x811c9dc5u; for (int i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193u; return h; }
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

#define PIC_BATCH 100                   /* pictures per pass of the font patcher's loop (passes 10 ms apart while there are more) */

/* ---- Android's font back, from flash ----
 * As with the pictures (pics.c, picorig): the partition's block device has a cache of its own that never saw our
 * bytes, so the original bytes of range i of file f are still there, at the blocks the file system says the file
 * has (FIBMAP). Used only if they hash to the original's hash. */
static int mountdev(const char *mnt) {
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
        if (t[i] == '/' && e - sp > m + 1 && same((const u8 *)t + sp + 1, (const u8 *)mnt, m) && t[sp + 1 + m] == ' ') {
            t[sp] = 0;
            return sc(SYS_OPEN, (long)(t + i), 0, 0, 0, 0);
        }
        i = e + 1;
    }
    return -1;
}
static u8 forigb[65536];                /* a range is at most 64 KB (u16 lengths) */
static const u8 *forig(int f, int i) {
    static int dev = -2;
    const struct pf *P = &pfs[f];
    if (dev == -2) dev = mountdev(AFONTMNT);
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
 * stopped; Android starts them again, drawing with the font as it is now. That happens mostly at the start (nothing
 * of theirs on screen yet) or when the switch changes in our app (ours: they're in the background). Other apps
 * get the new font when they next start. Returns how many were stopped. */
static const char *const arapps[] = {"com.sony.scalar.dlsys.scalaralauncher", "com.sony.scalar.dlsys.scalarasoftkeyboard"};
static int arestart(void) {
    static char cbuf[64];
    int d = sc(SYS_OPEN, (long)"/proc", 0, 0, 0, 0), k = 0;
    if (d < 0) return 0;
    for (;;) {
        int n = sc(SYS_GETDENTS64, d, (long)dbuf, sizeof dbuf, 0, 0);
        if (n <= 0) break;
        for (int o = 0; o + 19 < n; ) {
            int reclen = (u8)dbuf[o + 16] | (u8)dbuf[o + 17] << 8;
            const char *name = dbuf + o + 19;
            int pid = 0, ok = *name != 0;
            for (const char *c = name; *c; c++) { if (*c < '0' || *c > '9') { ok = 0; break; } pid = pid * 10 + (*c - '0'); }
            if (ok) {
                char path[64]; procpath(path, pid, "cmdline");
                int h = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
                int r = h >= 0 ? sc(SYS_READ, h, (long)cbuf, sizeof cbuf - 1, 0, 0) : 0;
                if (h >= 0) sc(SYS_CLOSE, h, 0, 0, 0, 0);
                for (int a = 0; r > 0 && a < (int)(sizeof arapps / sizeof arapps[0]); a++) {
                    int m = 0; while (arapps[a][m]) m++;
                    if (r > m && same((const u8 *)cbuf, (const u8 *)arapps[a], m) && !cbuf[m]) {
                        if (sc(SYS_KILL, pid, 15 /* SIGTERM */, 0, 0, 0) == 0) k++;
                    }
                }
            }
            if (reclen <= 0) break;
            o += reclen;
        }
    }
    sc(SYS_CLOSE, d, 0, 0, 0, 0);
    return k;
}
/* puts range i of file f back as it is on flash (the file mapped): 0, or -1 */
int funset(int f, int i) {
    const u8 *o = forig(f, i);
    if (!o) return -1;
    if (fd < 0) fd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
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
static char dbuf2[2048];
static void findwindows(void) {
    nwin = 0;
    findprocs(0);
    for (int k = 0; k < np_; k++) {
        char path[64], link[128];
        procpath(path, plist[k], "fd");
        int d = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
        if (d < 0) continue;
        for (;;) {
            int n = sc(SYS_GETDENTS64, d, (long)dbuf2, sizeof dbuf2, 0, 0);
            if (n <= 0) break;
            for (int o = 0; o + 19 < n; ) {
                int reclen = (u8)dbuf2[o + 16] | (u8)dbuf2[o + 17] << 8;
                const char *name = dbuf2 + o + 19;
                if (*name >= '0' && *name <= '9') {
                    char fdp[48]; int j = 0;
                    const char *q = "fd/"; while (*q) fdp[j++] = *q++;
                    for (q = name; *q && j < 40; ) fdp[j++] = *q++;
                    fdp[j] = 0;
                    procpath(path, plist[k], fdp);
                    int l = sc(SYS_READLINK, (long)path, (long)link, sizeof link - 1, 0, 0);
                    for (int f = 0; f < NPF; f++) {
                        if (!act[f]) continue;
                        const char *want = pfs[f].path; int m = 0; while (want[m]) m++;
                        if (l != m || !same((const u8 *)link, (const u8 *)want, m) || nwin >= MAXWIN) continue;
                        char info[48]; int t = 0;
                        q = "fdinfo/"; while (*q) info[t++] = *q++;
                        for (q = name; *q && t < 44; ) info[t++] = *q++;
                        info[t] = 0;
                        procpath(path, plist[k], info);
                        int h = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
                        if (h >= 0) {
                            char b[128]; int r = sc(SYS_READ, h, (long)b, sizeof b - 1, 0, 0);
                            sc(SYS_CLOSE, h, 0, 0, 0, 0);
                            if (r > 5 && same((const u8 *)b, (const u8 *)"pos:", 4)) {
                                u32 v = 0; int z = 4;
                                while (z < r && (b[z] == ' ' || b[z] == '\t')) z++;
                                while (z < r && b[z] >= '0' && b[z] <= '9') v = v * 10 + (b[z++] - '0');
                                win[nwin] = v; winf[nwin] = f; nwin++;
                            }
                        }
                    }
                }
                if (reclen <= 0) break;
                o += reclen;
            }
        }
        sc(SYS_CLOSE, d, 0, 0, 0, 0);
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
static int fontoff(void) { afput = 0; int r = fontoff1(); if (afput) arestart(); return r; }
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

/* --font-patcher: put the new outlines in place and keep them there (runs forever); icons: the icon lettering and the
 * pictures with lettering in them too (pics.c); --font-restore: put the camera's own fonts back (the pictures stay
 * until the next start: the UI keeps their files mapped) */
/* the font patcher's status line (see the top of a7hacks.c), written when it changed; st: the line */
/* seconds since some fixed moment (CLOCK_MONOTONIC: not moved by --set-clock) */
u32 secs(void) {
    long ts[2] = {0, 0};
    sc(SYS_CLOCK_GETTIME, 1, (long)ts, 0, 0, 0);
    return (u32)ts[0];
}
u32 tookf;
u32 tookp;              /* seconds the patcher took to get the font, the pictures in (0: not yet) */

int font(int on) {
    if (!on) {
        ftstatus("restoring");
        mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
        fd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
        pkav = -1;
        /* the text accent colour, the 12 hour time, ... back to Sony's (the peaking colour on screen too) */
        if (fd >= 0) { colours(0); clock24(0); pkgone(); }
        /* Sony's pictures back first, from flash (pics.c, picorig). The font goes back by dropping the file cache
         * (read again from flash): not while pictures of ours are still in RAM (one whose original couldn't be had),
         * as nothing would hold their pages any more, and one read again from flash next to one still ours makes a
         * picture half Sony's, half ours, which the camera can't unpack (it restarted, scrolling a list of such
         * pictures). Those go at the next start of the camera, and the font with them. */
        if ((picsleft = picsnew(1)) > 0) { ftstatus("off pics font"); out("off pics font"); return 0; }
        int left = fontoff();
        if (left == 0) {                 /* and the UI's cached Comic glyphs go stale */
            fd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
            if (fd >= 0) { flushcache(); labelflush(1); }   /* and the labels drawn in Comic get drawn again */
        }
        const char *e = left == 0 ? (picsleft ? "off pics" : "off") : left == -2 ? "badfile" : left < 0 ? "error open font" : "error still in RAM";
        ftstatus(e); out(e); return left == 0 ? 0 : 2;
    }
    swread();
    fd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (fd < 0) { ftstatus("error open /dev/mem"); out("error open /dev/mem"); return 2; }
    mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    for (int f = 0; f < NPF; f++) act[f] = 0;
    int noicons = 0, noandroid = 0, pics = 0;
    /* the pictures first, each file only if it is exactly the one we know: their pages stay locked for as long as
     * this runs, whatever the switches (a page read again from flash next to one of ours: a broken picture). Then
     * the pictures our lettering, the accent, both, or (both off) none, whatever they were: one ours another way
     * is made again from Sony's original, from flash (pics.c, picorig) */
    pics = picsopen();
    pictabs(sw & SW_ACCENT ? swhue : 0);           /* the colour tables, and the text colours, for this hue */
    colsnew();
    picway = (sw & SW_FONT ? PW_FONT : 0) | (sw & SW_ACCENT && pichue ? PW_ACCENT : 0);
    picwh = pwhcode(picway, pichue);
    if (sw & SW_FONT) {
        int r = fontmap(0, 1);
        if (r < 0) {
            const char *e = r == -1 ? "error open font" : r == -2 ? "badfile" : r == -3 ? "error map" : "error lock";
            ftstatus(e); out(e); return r == -2 ? 3 : 2;
        }
        for (int i = 0; i < pfs[0].count; i++)
            if (frange(0, i) < 0) { ftstatus("badfile"); out("badfile"); return 3; }   /* not the file we know: touch nothing */
        act[0] = 1;
        /* the icons: only if it is exactly the file we know too */
        int ok = fontmap(1, 1) == 0;
        for (int i = 0; ok && i < pfs[1].count; i++) if (frange(1, i) < 0) ok = 0;
        if (ok) act[1] = 1; else { noicons = 1; fontunmap(1); }
        /* Android's fonts: each only if it is exactly the file we know too */
        for (int f = AF; f < NPF; f++) {
            ok = fontmap(f, 1) == 0;
            for (int i = 0; ok && i < pfs[f].count; i++) if (frange(f, i) < 0) ok = 0;
            if (ok) act[f] = 1; else { noandroid = 1; fontunmap(f); }
        }
    } else if (fontoff() == 0 && fontwas > 0) { flushcache(); labelflush(1); }   /* the font switched off: the
                                       camera's own (and what the UI drew in Comic, drawn again; the pictures held) */
    if (!(sw & SW_ACCENT)) colours(0);                          /* the text colours: Sony's */
    int total = 0;
    for (int f = 0; f < NPF; f++) if (act[f]) total += pfs[f].count;
    picflush = 0;                     /* the label store gives up its copies of our pictures once all are in */
    int pics_state = 0;               /* 2: all our pictures are in */
    texd = -2; u32 texd2 = 0;         /* textures brought up to date (-2: not looked yet, -1: can't), next look */
    texe = texa = -1;                 /* -1: the first pictures (the first batch) aren't all in yet */
    int mountok = checksigs() > 0;    /* the camera's code is the one we know: MOUNT (the lens mount) can be read */
    int lens = (sw & SW_LENS) != 0, peak = (sw & SW_PEAKING) != 0;
    pkav = mountok;                   /* and the peaking colour copies in av-cam */
    u32 t0 = secs(); tookf = tookp = 0;   /* for the time it takes (fF, sS in the status) */
    sc(SYS_NICE, 19, 0, 0, 0, 0);     /* the camera comes first: unpacking and packing pictures takes a while */
    char last[80]; last[0] = 0;
    int cache = -2;                  /* glyphs marked stale by the last flush; -1: no cache found; -2: none yet */
    int labels = -2;                 /* -1: no label cache found */
    u32 fwin[MAXWIN]; int fwf[MAXWIN], nfwin = -1; u32 fwt = 0;   /* read positions at that flush (-1: no recheck) */
    for (u32 t = 0; ; t++) {
        int done = 0, left = 0, wrote = 0, afw = 0; u32 pdone = 0;
        for (int f = 0; f < NPF; f++) if (act[f]) for (int i = 0; i < pfs[f].count; i++)
            { if (frange(f, i) == 1) done++; else left++; }
        if (left) {
            findwindows();
            for (int f = 0; f < NPF; f++) if (act[f]) for (int i = 0; i < pfs[f].count; i++) {
                if (frange(f, i) == 1) continue;
                if (crossesedge(f, i) && secs() - t0 < 30) continue;    /* waits up to 30 s for the UI to move on (it
                                                                            mostly does within seconds; a buffer that stays
                                                                            put isn't being read from) */
                if (fset(f, i) < 0) { ftstatus("error write"); out("error write"); return 2; }
                done++; left--;
                if (f >= AF) afw++; else wrote = 1;   /* the UI's caches: not for Android's fonts (arestart) */
            }
        }
        if (afw) {                            /* Android's font all in: the apps that show it now draw it anew */
            int al = 0;
            for (int f = AF; f < NPF; f++) if (act[f]) for (int i = 0; i < pfs[f].count; i++) if (frange(f, i) != 1) al++;
            if (!al) arestart();
        }
        int acc = (sw & SW_ACCENT) ? colours(1) : 0;   /* the text accent colour too */
        irisfl = lens && mountok ? manualfl() : 0;    /* a lens that tells no aperture: its focal length (status) */
        irison = lens && mountok;                     /* the iris places: with any lens */
        if (peak) pkupdate();                 /* the peaking colour for Custom (and Sony's copies of it) */
        clock24(1);                           /* and the time in 24 hours, the DISP layouts, ... (each its switch) */
        if (!peak) pkgone();                  /* peaking switched off: Sony's Yellow on screen too */
        int pleft = 0;
        if (pics && pics_state != 2) {         /* a batch at a time; once all are in, the label store's copies go */
            pdone = picsdo(PIC_BATCH, &pleft);
            if (texa < 0 && pleft) {                 /* the first batch is in: the menus' highlights on screen at once */
                int r = texpass(); texa = r > 0 ? r : 0;
            }
            if (texe < 0 && picfirstin && pleft) {   /* the ones seen most are in: those already on screen too, now */
                int r = texpass(); texe = r > 0 ? r : 0;
            }
            if (!pleft) { pics_state = 2; picflush = 1; if (!wrote) { int l = labelflush(1); if (l >= 0) labels = l; } }
        } else if (pics) { int z; pdone = picsdo(0, &z); }
        if (wrote) {
            /* the UI's cached glyphs are now out of date. A block sitting in one of its read buffers still has
             * the old bytes, so characters drawn from it come out old once more: flush again when every such
             * buffer has moved on (the UI keeps a file open more than once, and some of those never move) */
            findwindows();
            cache = flushcache();
            labels = labelflush(1);          /* the labels drawn so far: drawn again when next wanted */
            nfwin = 0;
            if (cache >= 0)
                for (int w = 0; w < nwin; w++) if (winpatched(winf[w], win[w])) { fwin[nfwin] = win[w]; fwf[nfwin] = winf[w]; nfwin++; }
            if (nfwin) fwt = secs(); else nfwin = -1;
        } else if (nfwin >= 0) {
            findwindows();
            int moved = 1;
            for (int w = 0; w < nfwin; w++) for (int v = 0; v < nwin; v++) if (fwin[w] == win[v] && fwf[w] == winf[v]) moved = 0;
            if (moved) { int c = flushcache(); if (c >= 0) { cache = c; labels = labelflush(1); } nfwin = -1; }
            else if (secs() - fwt > 3600) nfwin = -1;         /* not within an hour: leave it */
        }
        if (nold && labels >= 0) labelflush(0);   /* the out-of-date labels that were in use: once they aren't */
        if (!tookf && !left) { tookf = secs() - t0; if (!tookf) tookf = 1; }
        if (!tookp && pics && pics_state == 2) { tookp = secs() - t0; if (!tookp) tookp = 1; }
        char st[80];
        ftreport(st, last, left, done, total, cache, labels, pics, pdone, pleft, acc, noicons, noandroid);
        if (pics_state == 2 && (texd == -2 || (texd2 && secs() >= texd2))) {   /* the pictures unpacked before ours came */
            int r = texpass();
            if (r >= 0) texd = (texd > 0 ? texd : 0) + r; else if (texd == -2) texd = r;
            texd2 = texd2 ? 0 : secs() + 600;        /* once more ten minutes later, then no more */
        }
        /* while pictures are left only a moment (nice 19 already lets the camera go first): a quarter second
         * after every batch was about 50 s of the patcher's time */
        long ts[2] = {pleft ? 0 : left ? 1 : 10, pleft ? 10000000 : 0};
        if (ts[0] == 10 && (lens || peak)) {
            /* the 10 s between passes a second at a time (a quarter: the colour, while the app's picker moves): a
             * new focal length (the SteadyShot setting, read every second) gets to the label at once, so it's there
             * when the camera next draws it, and a new peaking colour to the camera */
            for (int w = 0; w < 40; w++) {
                long q[2] = {0, 250000000};
                sc(SYS_NANOSLEEP, (long)q, 0, 0, 0, 0);
                u32 nf = lens && mountok && (w & 3) == 3 ? manualfl() : irisfl, pk = pkin;
                int ch = nf != irisfl;
                if (ch) { irisfl = nf; clock24(1); }
                if (peak) pkupdate();
                if (ch || pk != pkin) {
                    char st2[80];
                    ftreport(st2, last, left, done, total, cache, labels, pics, pdone, pleft, acc, noicons, noandroid);
                }
            }
        } else sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
}
