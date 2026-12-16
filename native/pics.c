/* ---- the UI's pictures with lettering in them (part of --font-patcher; included by a7hacks.c) ----
 * Many things the camera shows as text are pictures Sony drew in Univers: the focal lengths in the SteadyShot
 * list, the menu page numbers, AWB, MF, ISO, ... They live in /usr/share/app/image_*.uxc, which the UI maps.
 * A picture's record gives where its data is (its own data area, a fixed number of bytes); the data is Sony's
 * LZ77 (uxclz.c), unpacked by the camera's hardware straight into the GPU's layout (RGBA4444 in 8x8 tiles).
 * picpatch.h (made by generate/gen.py pictures) has, per picture we change: where its data area is and how long,
 * hashes of the original (packed and unpacked), its size unpacked with flags (it takes the accent colour, it is a
 * warning or the level, it has our lettering: picbuild.c), its width and height, and our pixels: only the ones we
 * drew, in Sony's colours (Comic Relief lettering, and what we cleared around the old one), as runs (u16 skip,
 * u16 count, the pixels; ending with 0, 0), themselves packed with the same LZ77; with the length and hash they
 * pack to. To make the new picture we unpack the original from the file, give fully transparent pixels colour 0
 * (everywhere, so it packs tighter), put our pixels in (the font switch), turn its colours (the accent colour,
 * any hue: picbuild.c), and pack it again (picbuild); it is written only if it fits the room the original had
 * (and, in Sony's colours, only exactly as the generator computed), with zeros after it to the end of the area.
 * Like the font, it goes into the camera's in-memory copy of the file (whose pages we lock: only the ones that
 * change, the main file is 30 MB); a reboot brings back the original, and so does the patcher itself, from flash
 * (picorig), when the switches or the hue change. What was written, and which way, is kept in PWFILE (RAM): a
 * patcher started again knows its pictures by it. */
#include "uxclz.c"
#include "picpatch.h"
#include "picbuild.c"
static struct pp {
    const char *path; u32 size; const u8 *head; int count;
    const u32 *off, *len, *old, *ohash, *raw, *wh, *run, *rlen, *fnlen, *fnew; const u8 *runs;
    const u32 *rid; int nrid; const u32 *rix;
    const u8 *map; u8 on;
} pps[] = {
    {PICDIR "image_cmn_43.uxc", PC_SIZE, pc_head, PC_COUNT, pc_off, pc_len, pc_old, pc_ohash, pc_raw, pc_wh, pc_run, pc_rlen, pc_fnlen, pc_fnew, pc_runs, pc_rid, PC_NRID, pc_rix, 0, 0},
    {PICDIR "image_EVF.uxc", PE_SIZE, pe_head, PE_COUNT, pe_off, pe_len, pe_old, pe_ohash, pe_raw, pe_wh, pe_run, pe_rlen, pe_fnlen, pe_fnew, pe_runs, pe_rid, PE_NRID, pe_rix, 0, 0},
    {PICDIR "image_DSLR_Only_43.uxc", PD_SIZE, pd_head, PD_COUNT, pd_off, pd_len, pd_old, pd_ohash, pd_raw, pd_wh, pd_run, pd_rlen, pd_fnlen, pd_fnew, pd_runs, pd_rid, PD_NRID, pd_rix, 0, 0},
    {PICDIR "image_DSC_Only_43.uxc", PS_SIZE, ps_head, PS_COUNT, ps_off, ps_len, ps_old, ps_ohash, ps_raw, ps_wh, ps_run, ps_rlen, ps_fnlen, ps_fnew, ps_runs, ps_rid, PS_NRID, ps_rix, 0, 0},
};
#define NPP ((int)(sizeof pps / sizeof pps[0]))
/* Which way the pictures are done (PW_FONT, PW_ACCENT: picbuild.c), from the font and accentcolor switches
 * (A7HACKS.INI, see a7hacks.c "the switches") and the accent's hue (pictabs). Chosen when the font patcher starts.
 * Any way can follow any other without a cold start: a picture ours another way (or changed some other way) is
 * made again from Sony's original, read from flash (picorig), and one this way leaves alone gets the original
 * back. picwh: the way and the hue, as the record has them per picture. */
static int picway;
static u32 picwh;
static u32 picother;                     /* pictures left as they are: neither Sony's nor ours, and the original not
                                            to be had from flash (status qN) */
static u32 picnoroom;                    /* pictures that didn't fit the room in this colour and stay Sony's (status rN) */
static u32 picmerged;                    /* pictures with shades merged (or black around them, or only our lettering)
                                            to fit (status mN) */
static u8 pbad[NPP][PIC_MAXCOUNT];       /* pictures that didn't come out as expected: left alone (2: no original to be
                                            had, 3: stays Sony's, no room) */
static u8 pok[NPP][PIC_MAXCOUNT];        /* pictures found as this way wants them (their pages are locked, so they
                                            stay): not hashed again while the rest are being done */
static int picflush;                     /* the label store also gives up its copies of the pictures we change */
static u32 pwhcode(int way, int hue) { return (u32)way | (u32)((way & PW_ACCENT ? hue : 0) + 512) << 8; }

/* ---- what the font patcher wrote: PWFILE, in RAM (gone at a cold start, as are the pictures) ----
 * u32 "A7P2", PIC_ID (only good for this picpatch.h), NPP; per file its count, then per picture u32 length (0: not
 * ours), u32 hash of what was written, u32 the way and hue (pwhcode), u32 the hash of it unpacked, and u32 that of
 * the version of ours it replaced (0: none), for the UI's own copies (texwrite) */
#define PRECN 5
static u32 prec[NPP][PIC_MAXCOUNT][PRECN];
#define precn(k, i) prec[k][i][0]
#define prech(k, i) prec[k][i][1]
#define precw(k, i) prec[k][i][2]
#define precu(k, i) prec[k][i][3]
#define precp(k, i) prec[k][i][4]
static int precdirty, precloaded;
static u8 precbuf[12 + NPP * 4 + (PC_COUNT + PE_COUNT + PD_COUNT + PS_COUNT) * PRECN * 4];
static void picrecload(void) {
    for (int k = 0; k < NPP; k++) for (int i = 0; i < pps[k].count; i++) for (int j = 0; j < PRECN; j++) prec[k][i][j] = 0;
    precdirty = 0; precloaded = 1;
    int f = sc(SYS_OPEN, (long)PWFILE, 0, 0, 0, 0);
    if (f < 0) return;
    int n = 0, r;
    while (n < (int)sizeof precbuf && (r = sc(SYS_READ, f, (long)(precbuf + n), (long)sizeof precbuf - n, 0, 0)) > 0) n += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (n != (int)sizeof precbuf || rd32(precbuf) != 0x32503741u || rd32(precbuf + 4) != PIC_ID || rd32(precbuf + 8) != (u32)NPP) return;
    const u8 *q = precbuf + 12;
    for (int k = 0; k < NPP; k++, q += 4) if (rd32(q) != (u32)pps[k].count) return;
    for (int k = 0; k < NPP; k++) for (int i = 0; i < pps[k].count; i++) for (int j = 0; j < PRECN; j++, q += 4) prec[k][i][j] = rd32(q);
}
static void picrecsave(void) {
    if (!precdirty) return;
    wr32(precbuf, 0x32503741u); wr32(precbuf + 4, PIC_ID); wr32(precbuf + 8, (u32)NPP);
    u8 *q = precbuf + 12;
    for (int k = 0; k < NPP; k++, q += 4) wr32(q, (u32)pps[k].count);
    for (int k = 0; k < NPP; k++) for (int i = 0; i < pps[k].count; i++) for (int j = 0; j < PRECN; j++, q += 4) wr32(q, prec[k][i][j]);
    int f = sc(SYS_OPEN, (long)PWFILE ".t", 0x241 /* O_WRONLY | O_CREAT | O_TRUNC */, 0644, 0, 0);
    if (f < 0) return;
    int ok = sc(SYS_WRITE, f, (long)precbuf, sizeof precbuf, 0, 0) == (long)sizeof precbuf;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (ok && sc(SYS_RENAME, (long)PWFILE ".t", (long)PWFILE, 0, 0, 0) == 0) precdirty = 0;
}

static void picunmap(int k) { if (pps[k].map) sc(SYS_MUNMAP, (long)pps[k].map, pps[k].size, 0, 0, 0); pps[k].map = 0; }
/* maps picture file k (lock: and locks the pages that change): 0 ok, <0 error */
static int picmap(int k, int lock) {
    struct pp *P = &pps[k];
    if (!P->count) return -1;
    int h = sc(SYS_OPEN, (long)P->path, 0, 0, 0, 0);
    if (h < 0) return -1;
    unsigned long long end = 0;
    if (sc(SYS_LLSEEK, h, 0, 0, (long)&end, 2) < 0 || end != P->size) { sc(SYS_CLOSE, h, 0, 0, 0, 0); return -2; }
    long a = sc6(SYS_MMAP2, 0, P->size, 1 /* PROT_READ */, 1 /* MAP_SHARED */, h, 0);
    sc(SYS_CLOSE, h, 0, 0, 0, 0);
    if ((unsigned long)a >= (unsigned long)-4095L) return -3;
    P->map = (const u8 *)a;
    if (!same(P->map, P->head, 16)) { picunmap(k); return -2; }
    for (int i = 0; lock && i < P->count; i++) {
        u32 lo = P->off[i] & ~4095u, hi = (P->off[i] + P->len[i] + 4095u) & ~4095u;
        if (sc(SYS_MLOCK, a + lo, hi - lo, 0, 0, 0) < 0) { picunmap(k); return -4; }
    }
    return 0;
}

/* ---- Sony's originals, from flash ----
 * Our pictures live only in the files' cached pages (the file system is read-only, and we write those pages
 * through /dev/mem). The partition's own block device has a cache of its own, which never saw them: so the
 * original bytes of a picture are still there, at the blocks the file system says the file has (FIBMAP). Read
 * only when needed (a picture to change that isn't Sony's in RAM), and used only if it hashes to the original's
 * hash in picpatch.h. */
#define FIBMAP 1
#define FIGETBSZ 2
static int pbdev = -2;                   /* the block device of the file system with PICDIR (-1: none found) */
static int pfile[NPP];                   /* the picture files, open for FIBMAP (0: not yet, -1: can't) */
static u32 pbsz, pbsh;                   /* the file system's block size, and its log2 (no division here) */
static u8 porig[PIC_MAXRAW + PIC_MAXRAW / 8 + 4096], pblk[4096];
static void picbdev(void) {
#ifdef HOST
    pbdev = -1;
#else
    static char t[4096];
    pbdev = -1;
    int f = sc(SYS_OPEN, (long)"/proc/mounts", 0, 0, 0, 0);
    if (f < 0) return;
    int n = 0, r;
    while (n < (int)sizeof t - 1 && (r = sc(SYS_READ, f, (long)(t + n), (long)sizeof t - 1 - n, 0, 0)) > 0) n += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    t[n] = 0;
    /* the line "DEVICE /usr ..." (PICDIR is /usr/share/app/) */
    for (int i = 0; i < n; ) {
        int e = i; while (e < n && t[e] != '\n') e++;
        int sp = i; while (sp < e && t[sp] != ' ') sp++;
        if (e - sp > 5 && t[sp + 1] == '/' && t[sp + 2] == 'u' && t[sp + 3] == 's' && t[sp + 4] == 'r' && t[sp + 5] == ' '
            && sp - i > 5 && t[i] == '/') {
            t[sp] = 0;
            pbdev = sc(SYS_OPEN, (long)(t + i), 0, 0, 0, 0);
            return;
        }
        i = e + 1;
    }
#endif
}
/* Sony's original (packed) of picture i of file k, from flash: a pointer to it (porig), or 0 */
static const u8 *picorig(int k, int i) {
    const struct pp *P = &pps[k];
    if (pbdev == -2) picbdev();
    if (pbdev < 0) return 0;
    if (!pfile[k]) {
        pfile[k] = sc(SYS_OPEN, (long)P->path, 0, 0, 0, 0);
        if (pfile[k] < 0) { pfile[k] = -1; return 0; }
        if (!pbsz) {
            int b = 0;
            if (sc(SYS_IOCTL, pfile[k], FIGETBSZ, (long)&b, 0, 0) == 0 && b > 0 && !(b & (b - 1))) {
                pbsz = (u32)b; while ((1u << pbsh) < pbsz) pbsh++;
            }
        }
    }
    if (pfile[k] < 0 || !pbsz || pbsz > sizeof pblk || P->len[i] > sizeof porig) return 0;
    u32 o = P->off[i], n = P->len[i];
    for (u32 lb = o >> pbsh, got = 0; got < n; lb++) {
        int b = (int)lb;
        if (sc(SYS_IOCTL, pfile[k], FIBMAP, (long)&b, 0, 0) != 0 || b <= 0) return 0;
        unsigned long long at = (unsigned long long)(u32)b * pbsz, res;
        if (sc(SYS_LLSEEK, pbdev, (long)(at >> 32), (long)(u32)at, (long)&res, 0) < 0) return 0;
        if (sc(SYS_READ, pbdev, (long)pblk, (long)pbsz, 0, 0) != (long)pbsz) return 0;
        u32 from = lb == o >> pbsh ? o & (pbsz - 1) : 0, m = pbsz - from;
        if (m > n - got) m = n - got;
        for (u32 j = 0; j < m; j++) porig[got + j] = pblk[from + j];
        got += m;
    }
    return pfnv(porig, n) == P->old[i] ? porig : 0;
}

/* is picture i of file k n bytes with hash h in RAM (zeros after it)? */
static int picis(const struct pp *P, int i, u32 n, u32 h) {
    const u8 *p = P->map + P->off[i];
    if (!n || n > P->len[i]) return 0;
    for (u32 j = n; j < P->len[i]; j++) if (p[j]) return 0;
    return pfnv(p, n) == h;
}
/* picture i of file k in RAM: 1 = ours (this way: picwh), 0 = the original (by its hash), 2 = ours another way,
 * -1 = something else */
static int picstate(int k, int i) {
    const struct pp *P = &pps[k];
    if (precn(k, i) && picis(P, i, precn(k, i), prech(k, i))) return precw(k, i) == picwh ? 1 : 2;
    if (pfnv(P->map + P->off[i], P->len[i]) == P->old[i]) return 0;
    return -1;
}
/* does picture i of file k change this way? */
static int picdoes(int k, int i) { return picchanges(pps[k].raw[i], picway); }
/* writes n bytes (and zeros to the end of the area) over picture i of file k: 0, or -2 */
static int picput(int k, int i, const u8 *b, u32 n) {
    const struct pp *P = &pps[k];
    u32 va = (u32)(unsigned long)(P->map + P->off[i]);
    if (vrw(mypid, va, (u8 *)b, (int)n, 1) <= 0) return -2;
    for (u32 j = n; j < P->len[i]; ) {
        u32 m = P->len[i] - j; if (m > sizeof zeros) m = sizeof zeros;
        if (vrw(mypid, va + j, (u8 *)zeros, (int)m, 1) <= 0) return -2;
        j += m;
    }
    return 0;
}
/* puts picture i of file k the way picway wants it: ours made from Sony's original (from RAM, or from flash when
 * RAM has something else), or Sony's original back if this way leaves it alone. 0 done, 1 it stays Sony's (no room
 * in this colour), -1 it didn't come out as expected (nothing written), -2 write error, -3 no original to be had */
static int picset(int k, int i, int st) {
    const struct pp *P = &pps[k];
    const u8 *orig = st == 0 ? P->map + P->off[i] : picorig(k, i);
    if (!orig) return -3;
    u32 prevu = st == 2 || st == 1 ? precu(k, i) : 0;       /* the UI may have copies of our version it replaces */
    if (!picdoes(k, i)) {                                   /* Sony's back */
        if (st == 0) return 0;
        hold(1);
        precn(k, i) = prech(k, i) = precw(k, i) = precu(k, i) = 0; precp(k, i) = prevu; precdirty = 1;
        int r = picput(k, i, orig, P->len[i]);
        hold(0);
        if (r < 0) return r;
        return picstate(k, i) == 0 ? 0 : -2;
    }
    int what = 0;
    int n = picbuild(orig, P->len[i], P->raw[i], P->wh[i], P->runs + P->run[i], P->rlen[i], P->fnlen[i],
                     P->fnew[i], picway, &what);
    if (n == 0) {                                           /* no room in this colour: Sony's (back, if need be) */
        if (st != 0) {
            hold(1);
            precn(k, i) = prech(k, i) = precw(k, i) = precu(k, i) = 0; precp(k, i) = prevu; precdirty = 1;
            int r = picput(k, i, orig, P->len[i]);
            hold(0);
            if (r < 0) return r;
        }
        return 1;
    }
    if (n < 0 || (u32)n > P->len[i]) return -1;
    if (what == PB_MERGED || what == PB_PADDING || what == PB_KEPTFONT) picmerged++;
    u32 raw = P->raw[i] & PF_SIZE;
    u32 uh = pfnv(what == PB_MERGED || what == PB_PADDING ? pmrg : pbuf, raw);
    hold(1);                                   /* a stop waits until the picture is written whole */
    /* in the record first: should the patcher stop half way, the picture is neither Sony's nor this, and made again
     * from flash next time (one that kept our lettering in Sony's colours, as its colours didn't fit, is this way's
     * too) */
    precn(k, i) = (u32)n; prech(k, i) = pfnv(pout, (u32)n); precw(k, i) = picwh; precu(k, i) = uh; precp(k, i) = prevu;
    precdirty = 1;
    int r = picput(k, i, pout, (u32)n);
    hold(0);
    if (r < 0) return r;
    return picstate(k, i) == 1 ? 0 : -2;
}
/* maps and locks the picture files that are exactly the ones we know: how many */
static int picsopen(void) {
    int n = 0;
    picrecload();
    for (int k = 0; k < NPP; k++) {
        struct pp *P = &pps[k];
        P->on = 0;
        for (int i = 0; i < P->count; i++) pbad[k][i] = pok[k][i] = 0;
        if (picmap(k, 1) < 0) continue;
        P->on = 1; n++;
    }
    return n;
}
/* puts the pictures the way picway wants them where they aren't yet, at most budget of them this time: how many
 * are this way's (ours, or Sony's where it leaves them); *left: how many still to do. Hashing every picture each
 * time cost more than the pictures themselves (15 MB, four times a second), so while there is a budget only the ones
 * not known to be right yet are looked at, and once the budget is spent the rest only counted; budget 0 (once all
 * are in) looks at them again, a slice of PIC_SLICES at a time, in turn (all of them, 15 MB, each pass was a third
 * of a second of the CPU every 10 s; their pages are locked in RAM, so only a write of the UI's could undo one:
 * each is looked at every few minutes). */
#define PIC_SLICES 30
static int picfirstin;                   /* the first PIC_NFIRST of pic_ord (the ones seen most) are all in */
static int picslice;                     /* the slice the next budget-0 call looks at */
static u32 picsdo(int budget, int *left) {
    u32 done = 0, other = 0, noroom = 0; *left = 0; int check = budget == 0, firstleft = 0, slice = picslice;
    if (check) picslice = (picslice + 1) % PIC_SLICES;
    for (int t = 0; t < PIC_NORD; t++) {            /* in the order of order.txt: the ones seen most first */
        int k = (int)(pic_ord[t] >> 16), i = (int)(pic_ord[t] & 0xffff), l0 = *left;
        if (!pps[k].on) continue;
        int want = picdoes(k, i);
        do {
            if (pbad[k][i]) { if (pbad[k][i] == 2) other++; if (pbad[k][i] == 3) noroom++; break; }
            if (pok[k][i] && (!check || t % PIC_SLICES != slice)) { done += want; break; }
            if (!check && budget <= 0 && !pok[k][i]) {
                if (want || precn(k, i)) (*left)++;          /* (one ours this way leaves alone: Sony's to come back) */
                break;
            }
            int st = picstate(k, i);
            if (st == 1 || (st == 0 && !want)) { pok[k][i] = 1; done += want; break; }
            pok[k][i] = 0;
            if (budget <= 0) { (*left)++; break; }
            budget--;
            int r = picset(k, i, st);
            if (r == 0) { done += want; pok[k][i] = 1; }
            else if (r == 1) { pbad[k][i] = 3; noroom++; }
            else if (r == -3) { pbad[k][i] = 2; other++; }
            else pbad[k][i] = 1;
        } while (0);
        if (t < PIC_NFIRST && *left != l0) firstleft++;
    }
    picrecsave();
    picfirstin = !firstleft;
    picother = other;
    picnoroom = noroom;
    return done;
}
/* how many pictures in RAM aren't Sony's; restore (--font-restore, with /dev/mem open): Sony's back first, from
 * flash, where they aren't */
static int picsnew(int restore) {
    int n = 0;
    if (!precloaded) picrecload();       /* (the font patcher's own, as it has it) */
    if (restore) { picway = 0; picwh = pwhcode(0, 0); }
    for (int k = 0; k < NPP; k++) {
        /* a file the font patcher holds (picsopen: mapped and locked) is looked at there: mapping it again here
         * and unmapping that would leave pps[k].map 0, and the patcher without its pictures */
        int held = pps[k].map != 0;
        if (!held && picmap(k, 0) < 0) continue;
        for (int i = 0; i < pps[k].count; i++) {
            int st = picstate(k, i);
            if (st != 0 && (!restore || fd < 0 || picset(k, i, st) != 0)) n++;
        }
        if (!held) picunmap(k);
    }
    picrecsave();
    return n;
}
/* is id one of the pictures we change, or changed (in a file the font patcher looks after)? -1 no, else k << 16 | i */
static int picfind(u32 id) {
    for (int k = 0; k < NPP; k++) {
        if (!pps[k].on) continue;
        int lo = 0, hi = pps[k].nrid - 1;
        while (lo <= hi) {
            int m = (lo + hi) >> 1; u32 v = pps[k].rid[m];
            if (v == id) { int i = (int)pps[k].rix[m]; return picdoes(k, i) || precp(k, i) ? k << 16 | i : -1; }
            if (v < id) lo = m + 1; else hi = m - 1;
        }
    }
    return -1;
}
static int ispic(u32 id) { return picfind(id) >= 0; }
/* ---- textures the UI unpacked before our pictures came in ----
 * The UI unpacks a picture straight into its graphics memory (which it maps from /dev/stream), exactly as the
 * file has it unpacked (the GPU's tiled RGBA4444). Views made at the factory, before the boot snapshot (the
 * menus' highlight bars, the selected tab, the gradient behind the shutter speed, ...), keep the copies they made
 * then for as long as the camera runs and never read the file again. Such a copy is brought up to date where it
 * is: through our own mapping of /dev/stream (the way the UI reaches it, so the GPU sees the writes), and only
 * when it holds exactly Sony's picture (its hash, picpatch.h _ohash) or the version of ours the file had before
 * (precp), so a header we misread costs nothing. Two ways to find them: the label store's entries (picpaint, from
 * tcwalk) and the views' own texture headers (texpass in a7hacks.c). */
static int sfd = -2;                     /* /dev/stream, opened when first needed */
/* our picture id (k << 16 | i, from picfind) into the texture at physical address pa, tw x th pixels (whole
 * tiles), as the file has it now: 1 written, 0 already so, or not a picture we know there, -1 failed */
static int texwrite(int ki, u32 pa, u32 tw, u32 th) {
    int k = ki >> 16, i = ki & 0xffff;
    const struct pp *P = &pps[k];
    if (pbad[k][i]) return 0;
    int st = picstate(k, i);
    if (picdoes(k, i) ? st != 1 : st != 0) return 0;  /* the file isn't the way we want it yet */
    u32 raw = P->raw[i] & PF_SIZE;
    if (!tw || !th || (tw & 7) || (th & 7) || tw * th * 2 != raw || raw > PIC_MAXRAW || (pa & 3)) return 0;
    if (pa < RAM_LO || pa - RAM_LO > RAM_SIZE - raw) return 0;
    if (sfd == -2) sfd = sc(SYS_OPEN, (long)"/dev/stream", 2 | 0x101000 /* O_RDWR | O_SYNC */, 0, 0, 0);
    if (sfd < 0) return -1;
    if (lz_decode(P->map + P->off[i], (int)P->len[i], pbuf, (int)raw) != (int)raw) return -1;   /* as the file has it */
    u32 base = pa & ~0xfffu, len = (pa - base + raw + 0xfff) & ~0xfffu;
    long m = sc6(SYS_MMAP2, 0, len, 3 /* PROT_READ | PROT_WRITE */, 1 /* MAP_SHARED */, sfd, (long)(base >> 12));
    if ((unsigned long)m >= (unsigned long)-4095L) return -1;
    volatile u8 *t = (volatile u8 *)m + (pa - base);
    u32 hsh = 0x811c9dc5u, same = 1;
    for (u32 j = 0; j < raw; j++) { u8 c = t[j]; hsh = (hsh ^ c) * 0x01000193u; if (c != pbuf[j]) same = 0; }
    int r = 0;
    if (!same && (hsh == P->ohash[i] || (precp(k, i) && hsh == precp(k, i)))) {   /* Sony's, or our last: the file's */
        hold(1);
        for (u32 j = 0; j < raw; j++) t[j] = pbuf[j];
        hold(0);
        r = 1;
        for (u32 j = 0; j < raw; j++) if (t[j] != pbuf[j]) { r = -1; break; }
    }
    sc(SYS_MUNMAP, m, len, 0, 0, 0);
    return r;
}
/* the label store's entry for picture id (in process pid), in use: its texture brought up to date. The texture:
 * entry +0x18 -> +0x18 -> +4 -> a header: 0xabcdef, ..., +0x18 the size in tiles, ..., +0x24 its physical
 * address, +0x28 the resource id. */
static int picpaint(int pid, u32 entry, u32 id) {
    int ki = picfind(id);
    if (ki < 0) return 0;
    u8 w[4]; u32 a = entry;
    static const u8 hops[3] = {0x18, 0x18, 4};
    for (int h = 0; h < 3; h++) {
        if (vrw(pid, a + hops[h], w, 4, 0) != 1) return 0;
        a = rd32(w);
        if (!a || (a & 3)) return 0;
    }
    u8 hd[0x2c];
    if (vrw(pid, a, hd, sizeof hd, 0) != 1 || rd32(hd) != 0xabcdefu) return 0;
    if ((rd32(hd + 0x28) & 0xffffff) != (id & 0xffffff)) return 0;
    u32 dim = rd32(hd + 0x18);
    return texwrite(ki, rd32(hd + 0x24), dim & 0xffff, dim >> 16);
}

/* The accent colour of text the UI draws itself (the orange headings, the "50mm" over the live view, ...): two
 * small tables the UI reads as it needs them, color_cmn.uxc (plain colours) and style_cmn.uxc (text styles: a
 * colour and an outline). Their orange entries (picpatch.h: col_*, sty_*) get the same hue as the pictures, in
 * the camera's in-memory copy of the file (its page kept there while the font patcher runs); only if the file
 * is exactly the one we know. on: our colours, off: Sony's back. Returns how many entries are ours, or <0. */
static u32 col_new[COL_N + 1], sty_new[STY_N + 1];   /* their colours in the accent's hue: colsnew() */
static struct ct {
    const char *path; u32 size, hash; int n; const u32 *off, *old; u32 *nw; const u8 *map;
} cts[] = {
    {PICDIR "color_cmn.uxc", COL_SIZE, COL_HASH, COL_N, col_off, col_old, col_new, 0},
    {PICDIR "style_cmn.uxc", STY_SIZE, STY_HASH, STY_N, sty_off, sty_old, sty_new, 0},
};
/* the text colours' new values, once the hue is chosen (pictabs) */
static void colsnew(void) {
    for (unsigned c = 0; c < sizeof cts / sizeof cts[0]; c++)
        for (int k = 0; k < cts[c].n; k++) cts[c].nw[k] = hturn8(cts[c].old[k]);
}
static int colours1(struct ct *C, int on) {
    if (!C->n) return 0;
    if (!C->map) {
        int h = sc(SYS_OPEN, (long)C->path, 0, 0, 0, 0);
        if (h < 0) return -1;
        unsigned long long end = 0;
        if (sc(SYS_LLSEEK, h, 0, 0, (long)&end, 2) < 0 || end != C->size) { sc(SYS_CLOSE, h, 0, 0, 0, 0); return -2; }
        long a = sc6(SYS_MMAP2, 0, C->size, 1 /* PROT_READ */, 1 /* MAP_SHARED */, h, 0);
        sc(SYS_CLOSE, h, 0, 0, 0, 0);
        if ((unsigned long)a >= (unsigned long)-4095L) return -3;
        sc(SYS_MLOCK, a, C->size, 0, 0, 0);
        C->map = (const u8 *)a;
    }
    /* the file as Sony made it, with ours put back: is it the one we know? */
    static u8 b[4096];
    if (C->size > sizeof b) return -2;
    for (u32 i = 0; i < C->size; i++) b[i] = C->map[i];
    for (int k = 0; k < C->n; k++) wr32(b + C->off[k], C->old[k]);   /* (whatever hue they have now) */
    if (pfnv(b, C->size) != C->hash) return -2;
    int n = 0;
    hold(1);
    for (int k = 0; k < C->n; k++) {
        u32 want = on ? C->nw[k] : C->old[k];
        if (rd32(C->map + C->off[k]) != want) {
            u8 w[4]; wr32(w, want);
            if (vrw(mypid, (u32)(unsigned long)(C->map + C->off[k]), w, 4, 1) <= 0) { hold(0); return -3; }
        }
        n += on;
    }
    hold(0);
    if (!on) { sc(SYS_MUNMAP, (long)C->map, C->size, 0, 0, 0); C->map = 0; }
    return n;
}
static int colours(int on) {
    int n = 0, bad = 0;
    for (unsigned c = 0; c < sizeof cts / sizeof cts[0]; c++) { int r = colours1(&cts[c], on); if (r < 0) bad = r; else n += r; }
    return n ? n : bad;
}
/* The time in 24 hours (ISO 8601 with the Y-M-D date). Sony shows the time in 24 hours only with the date format
 * D-M-Y, in 12 (AM/PM) with the others; each place that shows a time decides that for itself:
 *  - playback, the line under the picture (viewUnified2.so, the ACT_ widget after ACT_IconNdFilterAct: time
 *    as "${v1:2}:${v2:02}${v3}", v3 AM/PM or, for D-M-Y, empty with the hour as it is): "cmp r3, #3" (the
 *    date format) becomes "cmp r3, r3", so always the D-M-Y way, Thumb at 0x2e489a;
 *  - playback's index (the grid; PAS_Index::reqScroll, viewUnified2.so): the chosen picture's date and time,
 *    per date format (a jump table, object +0xa88); each format's time part starts "add.w r5, r5, #0x718;
 *    ldr r1, =template": in Y-M-D, M-D-Y and M(Eng)-D-Y the ldr becomes "b" to D-M-Y's ldr (0x316cd4), which
 *    goes on the same way with the hour as it is (Thumb at 0x316a3e, 0x316b1a, 0x316c02);
 *  - ViewGpsInfo in viewUnified8.so (a picture's date, and its time as hour, minutes and AM/PM): after giving the date its order (setFormatType) it takes the 24 hour way only for format 3:
 *    "cmp r5, #3 ... beq" becomes "movs r5, #3 ... b" (r5 is used further on as for D-M-Y), Thumb at 0x26142
 *    and 0x26148;
 *  - ACT_IconLabelPbDatacode in viewUnified2.so (a time with seconds): a table in the read-only data, one byte
 *    per date format, 1 = 24 hours (Sony's 0, 0, 0, 1): Y-M-D's becomes 1.
 * Not the time's look but the files' times (kind TZC, TZL; see tzw below): on an exFAT card every file's times
 * get the camera's offset from UTC (exFAT keeps one per time stamp; Sony's always says "unknown", which
 * Linux takes as UTC, so photos look an hour or two late on a PC). Those are the file system loop's
 * (--fs-patcher, h24fsgrp 1); each loop touches only its own places and the files that have them.
 * Into the camera's in-memory copy of each library, like the colours (its page kept there while the font
 * patcher runs), only if the whole page is exactly the one we know (its hash with Sony's bytes in our places)
 * and each place holds Sony's bytes or ours. Written a byte at a time, in order (backwards when putting Sony's
 * back), chosen so that the UI, should it run that code just then, finds no half written instruction it could
 * trip over (at worst a wrong number or text for a moment); code is followed by an instruction cache flush. on: ours, off: Sony's.
 * Returns how many places are ours, or <0. */
static struct h24f { const char *path; u32 size, page, hash; const u8 *map; } h24fs[] = {
    {"/usr/lib/viewUnified8.so", 232804u, 0x26000u, 0xa6f67cb8u, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x40a000u, 0x6a85a2efu, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x2e4000u, 0xa6ae5667u, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x316000u, 0x95a0481du, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x30b000u, 0x4f4caeabu, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x48c000u, 0x39165da7u, 0},
    {PICDIR "viewStlrec.uxc", 19504u, 0x1000u, 0x7061d7feu, 0},
    {PICDIR "viewStlrec.uxc", 19504u, 0x3000u, 0xaf949fccu, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x11f000u, 0x5a8e6b1eu, 0},
    {"/usr/lib/libObj.so", 16454084u, 0x3e9000u, 0xdd39ba51u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x26000u, 0x92fb909au, 0},
    {"/usr/lib/libInfraNfc.so", 22816u, 0x4000u, 0xab609b35u, 0},
    {"/usr/lib/libInfraNfc.so", 22816u, 0x3000u, 0x04906d38u, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x3000u, 0x2a423543u, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x6000u, 0xafa5a9ebu, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x2000u, 0xb47e51d8u, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x13000u, 0xe078888eu, 0},
    {PICDIR "master_camera.uxc", 100052u, 0xd000u, 0xcf4dd2abu, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x4000u, 0xb3412a81u, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x5000u, 0xaff99ab7u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x19000u, 0x821c76e3u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x50000u, 0xbaaffd86u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x59000u, 0xfdb5ed99u, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x3000u, 0xebcef20au, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x6000u, 0x2cf0e24du, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x7000u, 0x0b11fa97u, 0},   /* past the end: zeros */
};
/* kind: H24 the time in 24 hours (always); IRIS_T, IRIS_W the focal length where live view says F-- (manuallens on,
 * with any lens: see irisfl below), IRIS_W a word written at once; IRIS_S always Sony's (it was
 * ours: the number written into "--"; any number there is taken back) */
#define H24 0
#define IRIS_T 1
#define IRIS_S 2
#define IRIS_W 3
#define LAY 4
#define PKC 5
#define PKL 6
#define TZC 7
#define TZL 8
#define NFC 9
#define NFCD 10
#define FUC 11
#define FUL 12
#define LFN 13
static const struct h24p { int f; u32 off; u8 n, kind, old[4], nw[4]; } h24ps[] = {
    {0, 0x26142u, 2, H24, {0x03, 0x2d}, {0x03, 0x25}},     /* cmp r5, #3  ->  movs r5, #3 */
    {0, 0x26148u, 2, H24, {0x2d, 0xd0}, {0x2d, 0xe0}},     /* beq (24 hours)  ->  b */
    {1, 0x40a314u, 1, H24, {0x00}, {0x01}},                /* Y-M-D: 12 hours  ->  24 */
    {2, 0x2e489au, 2, H24, {0x03, 0x2b}, {0x9b, 0x42}},    /* cmp r3, #3  ->  cmp r3, r3 */
    {3, 0x316a3eu, 2, H24, {0xbb, 0x49}, {0x49, 0xe1}},    /* ldr r1, =template  ->  b 0x316cd4 (half: ldr r1, other) */
    {3, 0x316b1au, 2, H24, {0x84, 0x49}, {0xdb, 0xe0}},
    {3, 0x316c02u, 2, H24, {0x4a, 0x49}, {0x67, 0xe0}},
    {1, 0x40a978u, 4, IRIS_S, {'-', '-', 0, 0}, {0}},      /* "--" (was: the focal length, "135", 1..4 digits) */
    /* The text comes out right at every draw, whatever template the widget was built with (it takes it, its size
     * and its place only when built, and a lens change doesn't build it anew): the template is ${v1} (below),
     * the aperture's own formats get the F ("F%01d.%01d", "F%d", ours), and with no aperture our code puts
     * "135mm" into v1. Our code (in the zeros after the library's code): mm = Bkup_Read(0x010713ca), into the
     * aperture's unused slot, then Sony's own snprintf with our "%dmm" and room for 8 (the buffer at r7+0x48 has
     * 8 bytes before the "--" one, unused now); r6 = 0, as for "--". No room left to check the read. */
    {5, 0x48cfe0u, 4, IRIS_T, {0}, {0x05, 0x48, 0x07, 0xf1}},  /* ldr r0, =0x010713ca; add.w r1, r7, #0x5c */
    {5, 0x48cfe4u, 4, IRIS_T, {0}, {0x5c, 0x01, 0x5d, 0xf4}},
    {5, 0x48cfe8u, 4, IRIS_T, {0}, {0xc2, 0xef, 0x00, 0x26}},  /* blx Bkup_Read (0xeaf6c); movs r6, #0 */
    {5, 0x48cfecu, 4, IRIS_T, {0}, {0xb7, 0xf8, 0x5c, 0x00}},  /* ldrh.w r0, [r7, #0x5c] */
    {5, 0x48cff0u, 4, IRIS_T, {0}, {0x02, 0x4a, 0x08, 0x21}},  /* ldr r2, ="%dmm" (from 0x30b650); movs r1, #8 */
    {5, 0x48cff4u, 4, IRIS_T, {0}, {0x7e, 0xf6, 0x2a, 0xbb}},  /* b.w 0x30b64c (add r2, pc; snprintf(buf, 8, r2, r0)) */
    {5, 0x48cff8u, 4, IRIS_T, {0}, {0xca, 0x13, 0x07, 0x01}},  /* 0x010713ca: the SteadyShot focal length (mm) */
    {5, 0x48cffcu, 4, IRIS_T, {0}, {0x78, 0xff, 0xff, 0xff}},  /* "%dmm" - 0x30b650 */
    {4, 0x30b5c4u, 4, IRIS_W, {0xdf, 0xf5, 0x1a, 0xe8}, {0x81, 0xf1, 0x0c, 0xfd}},   /* "--": blx memcpy  ->  bl 0x48cfe0 */
    /* our formats, in Sony's code for "--" after that call (0x30b5c8..0x30b60f, nothing else jumps in), now never
     * run: written after the call is ours, a word at a time (Sony's bytes hold no '%', so a format read from them
     * half way is plain text) */
    {4, 0x30b5c8u, 4, IRIS_W, {0x07, 0xf1, 0x30, 0x00}, {0x25, 0x64, 0x6d, 0x6d}},  /* "%dmm" (0x30b5c8) */
    {4, 0x30b5ccu, 4, IRIS_W, {0x00, 0x23, 0x87, 0xf8}, {0x00, 0x46, 0x25, 0x30}},  /* "F%01d.%01d" (0x30b5cd) */
    {4, 0x30b5d0u, 4, IRIS_W, {0x54, 0x30, 0xe0, 0xf5}, {0x31, 0x64, 0x2e, 0x25}},
    {4, 0x30b5d4u, 4, IRIS_W, {0x94, 0xee, 0x57, 0x49}, {0x30, 0x31, 0x64, 0x00}},  /* "F%d" (0x30b5d8) */
    {4, 0x30b5d8u, 4, IRIS_W, {0x07, 0xf1, 0x30, 0x00}, {0x46, 0x25, 0x64, 0x00}},
    /* the aperture's formats (its literal pool, pc relative; Sony's strings are shared, left alone): ours */
    {4, 0x30b738u, 4, IRIS_W, {0x11, 0x57, 0x0d, 0x00}, {0x99, 0xff, 0xff, 0xff}},   /* "%01d.%01d"  ->  "F%01d.%01d" */
    {4, 0x30b73cu, 4, IRIS_W, {0xbc, 0xf1, 0x0b, 0x00}, {0x88, 0xff, 0xff, 0xff}},   /* "%d"  ->  "F%d" (F10 and up) */
    /* the label's box, a third wider so "135mm" keeps the font's size (its setup, 0x30b768: width per mode,
     * movs r2, #w; the same size for the widget and its label) */
    {4, 0x30b784u, 1, IRIS_T, {0x54}, {0x70}},              /* mode 0 (LCD): 84  ->  112 */
    {4, 0x30b78au, 1, IRIS_T, {0x38}, {0x4b}},              /* mode 2 (viewfinder): 56  ->  75 */
    {4, 0x30b790u, 1, IRIS_T, {0x79}, {0xe1}},              /* mode 1 ("For viewfinder"): 121  ->  225 (see below) */
    /* and the places (master_camera.uxc, two layouts; x in 16.16): its text is left aligned, and would else
     * reach the exposure compensation's icon (x 326). The shutter speed (also left aligned) goes left to just
     * after the empty slot at x 2..46, and the iris widget (0xe24cd0e9) to the middle of what is left between
     * 1/8000 (to x 150) and that icon */
    {13, 0x31a5u, 1, IRIS_T, {0x4c}, {0x30}},               /* shutter speed: x 76  ->  48 */
    {14, 0x6e8bu, 1, IRIS_T, {0x4c}, {0x30}},
    {13, 0x31e9u, 1, IRIS_T, {0xe0}, {0xba}},               /* iris: x 224  ->  186 */
    {14, 0x6ecfu, 1, IRIS_T, {0xe0}, {0xba}},
    /* the viewfinder's (mode 2, two layouts): the shutter speed and the iris widget (0x970d4194) spread evenly
     * between the AF confirmation dot (x 48..74; it isn't drawn where its layout records say: moving those,
     * here and in viewIroiroCon.uxc, didn't move it) and M mode's light meter bar (from x 236) */
    {15, 0x2283u, 1, IRIS_T, {0x52}, {0x58}},               /* shutter speed: x 82  ->  88 */
    {16, 0x137c7u, 1, IRIS_T, {0x52}, {0x58}},
    {15, 0x22c7u, 1, IRIS_T, {0xaa}, {0xa2}},               /* iris: x 170  ->  162 */
    {16, 0x1380bu, 1, IRIS_T, {0xaa}, {0xa2}},
    /* the "For viewfinder" info screen's (mode 1, one layout; its text is RIGHT aligned, so the wider box alone ran
     * over the icon columns' divider at x 458, "F1.8" too): the iris widget to x 225, so with 225 it ends at 450
     * and "1000mm" fits at full size; the shutter speed (centred in 208) 60 px left, close to sharing the space
     * between M and "1/8000" evenly with "1000mm" (half of it would have been x 43; Peter chose 48, 2026-12-13) */
    {17, 0xd26du, 1, IRIS_T, {0x6c}, {0x30}},               /* shutter speed: x 108  ->  48 */
    {17, 0xd2b1u, 2, IRIS_T, {0x3e, 0x01}, {0xe1, 0x00}},   /* iris: x 318  ->  225 */
    {4, 0x30b844u, 4, IRIS_T, {0xf4, 0xe7, 0x04, 0x02}, {0xf6, 0xe7, 0x04, 0x02}},   /* F${v1:2}  ->  ${v1} (one byte) */
    {4, 0x30b754u, 2, IRIS_T, {0x02, 0xd9}, {0x02, 0xe0}},  /* its event filter: bls (events 0, 1)  ->  b (every event) */
    /* DISP's "Level" gets the histogram too. Each display mode of the shooting screen is a layout in viewStlrec.uxc
     * (the UI reads it when it builds that screen, no copy kept): slots, each naming one of master_camera's
     * sub-layouts by the hash of its class (LG_master_camera::Layout...). In the Level layouts (LCD: record 41,
     * EVF: record 55) a slot they don't need (water depth; the EVF has its own zoom bar besides the common one)
     * gets Sony's histogram, as in the Histogram layouts. (Not in another mode: the level widget is found by name
     * through a lookup compiled into each layout's class, and only the Level and For viewfinder ones know it;
     * the histogram is fed by its model, wherever it is.) */
    {6, 0x1f39u, 4, LAY, {0x5d, 0xa5, 0xb4, 0x55}, {0x19, 0xea, 0xb9, 0x70}},  /* WATERDEPTH1 -> HISTOGRAM_LL */
    {7, 0x36feu, 4, LAY, {0x3d, 0x60, 0xec, 0xaa}, {0x7d, 0xbd, 0xa4, 0xae}},  /* CNM_REC_ZOOMBAR -> EVF_HISTOGRAM_LR */
    /* and their dial guide is the Histogram layouts' one, which keeps the ISO dial above the histogram (the same
     * widgets, so the Level classes' lookups still find them, with the same per-slot setting) */
    {6, 0x1ec1u, 4, LAY, {0xc6, 0x82, 0x37, 0x4d}, {0x2c, 0x54, 0x8b, 0xed}},  /* DIALGUIDE1 -> DIALGUIDE_GRAPHIC1 */
    {7, 0x36c2u, 4, LAY, {0xf3, 0x5b, 0x5c, 0x5f}, {0x34, 0x5e, 0xe8, 0x86}},  /* EVF_DIALGUIDE1 -> EVF_DIALGUIDE_GRAPHIC1 */
    /* and the stlrec view switches the histogram's data on for the Level mode (4; 5 histogram, 6 for
     * viewfinder) too: its test of the layout mode (UserGetLayoutMode) becomes a bit test, (mask >> mode) & 1,
     * in the same bytes. Each goes in from its end, so until its first instruction is ours Sony's test still
     * decides (at worst the histogram goes on or off once). */
    {8, 0x11f19cu, 2, LAY, {0x01, 0x21}, {0x00, 0xbf}},                          /* LCD: 5, 6 -> 4, 5, 6 */
    {8, 0x11f198u, 4, LAY, {0x8c, 0xbf, 0x00, 0x21}, {0xc9, 0x07, 0xc9, 0x0f}},  /*   r1 = (0x70 >> mode) & 1: movs r1, #0x70; */
    {8, 0x11f194u, 4, LAY, {0x41, 0x1f, 0x01, 0x29}, {0x70, 0x21, 0xc1, 0x40}},  /*   lsrs r1, r0; lsls r1, #31; lsrs r1, #31; nop */
    {8, 0x11f1bau, 4, LAY, {0x41, 0xeb, 0x0c, 0x01}, {0x00, 0xbf, 0x00, 0xbf}},  /* EVF: 5 -> 4, 5 */
    {8, 0x11f1b6u, 4, LAY, {0xdc, 0xf1, 0x00, 0x01}, {0xc9, 0x07, 0xc9, 0x0f}},  /*   r1 = (0x30 >> mode) & 1, as above */
    {8, 0x11f1b2u, 4, LAY, {0xa0, 0xf1, 0x05, 0x0c}, {0x30, 0x21, 0xc1, 0x40}},
    /* Focus peaking's third colour ("Yellow", the menu says "Custom": the label patcher) is ours. libObj's
     * peaking colour lookup (0x3e96a4, every caller goes through it) takes each menu colour's Y, Cb, Cr from the
     * camera's backup settings (Bkup_Read: White 0x01070418, Red 0x01070367, Yellow 0x01070368, a word Y << 16 |
     * Cb << 8 | Cr), and the renderer sends them on to av-cam's display hardware. For Yellow ours: the word comes
     * from that lookup's literal pool, where Yellow's backup id was (PKL, pkw: the colour asked for), and goes on
     * through Sony's own stores as if the backup had said so. Our code is where an impossible colour (not 0..2)
     * was logged; such a colour still fails, unlogged. Ours in order (the code, the word, the branch to it), Sony's
     * back the other way round, so the word is only taken for a colour while the branch is ours (until then
     * Yellow would read a backup id that isn't there: no colour change, at worst for a moment). */
    {9, 0x3e96d6u, 2, PKC, {0x1e, 0x49}, {0x00, 0x24}},     /* movs r4, #0 (an impossible colour: fails) */
    {9, 0x3e96d8u, 2, PKC, {0x38, 0x1d}, {0x19, 0xe0}},     /*   b 0x3e970e (Sony's "colour failed") */
    {9, 0x3e96dau, 2, PKC, {0x79, 0x44}, {0x1b, 0x4b}},     /* Yellow: ldr r3, =colour (0x3e9748) */
    {9, 0x3e96dcu, 2, PKC, {0x4a, 0xf0}, {0xfb, 0x60}},     /*   str r3, [r7, #0xc] (where Bkup_Read puts it) */
    {9, 0x3e96deu, 2, PKC, {0x77, 0xfa}, {0x01, 0x24}},     /*   movs r4, #1 */
    {9, 0x3e96e0u, 2, PKC, {0x00, 0x20}, {0x0a, 0xe0}},     /*   b 0x3e96f8 (Sony's stores of Y, Cb, Cr) */
    {9, 0x3e9748u, 4, PKL, {0x68, 0x03, 0x07, 0x01}, {0}},  /* Yellow's backup id 0x01070368  ->  the colour */
    {9, 0x3e96c8u, 2, PKC, {0x0d, 0xd0}, {0x07, 0xd0}},     /* cmp r5, #2: beq 0x3e96e6 (Bkup_Read)  ->  beq 0x3e96da */
    /* The files' offset from UTC. PrFILE2 (the camera's file system, libInfraFsys.so) asks Sony's
     * fsysDepMCmn_CreateTimeStamp (0x25fd8) for the time of every change: it gives the date and time and
     * zeros for the 10 ms, "offset valid" and offset fields (+6, +8, +0xa of the time it fills), and
     * PFENT_EXFAT_CalcUtcOffset makes those "not valid" in the exFAT entry. Ours: its last stores take the
     * offset word (TZL, tzw: 1 in the low half for "valid", the minutes east of UTC in the high half) and
     * store it as both fields at once; the room for the word comes from the clamp of years after 2107, which
     * goes (such a year would wrap to 1980 on: month, day and time stay right; Sony's menu stops at 2037).
     * A word at a time, in order: each step leaves code that writes sensible times (Sony's zeros until the
     * last step), and Sony's back the other way round. */
    {10, 0x26044u, 4, TZC, {0x23, 0x80, 0xdd, 0xd9}, {0x23, 0x80, 0xdd, 0xe7}},  /* bls 0x26004  ->  b 0x26004 */
    {10, 0x2604cu, 4, TZL, {0x83, 0x42, 0x88, 0xbf}, {0}},  /* the year clamp's cmp, it  ->  the offset word */
    {10, 0x26040u, 4, TZC, {0x68, 0x81, 0x98, 0xbf}, {0xa8, 0x60, 0x98, 0xbf}},  /* strh r0, [r5, #0xa]  ->  str r0, [r5, #8] */
    {10, 0x2603cu, 4, TZC, {0xe8, 0x80, 0x28, 0x81}, {0xe8, 0x80, 0x03, 0x48}},  /* strh r0, [r5, #8]  ->  ldr r0, =word */
    /* And reading them back (kinds FUC, FUL; the same switch and offset): FuFsys (libInfraFuFsys.so, the card's
     * FUSE layer in im.elf) turns a file's FAT date and time into Linux's seconds with libc's mktime, and back
     * with localtime when Linux sets a file's times (utime: touch, cp -p, scp -p), both in im.elf's time zone,
     * which is none: UTC. So through Linux (SFTP, the shell, Android) every file looked an hour or two late, and
     * times set from Linux went onto the card as UTC (they read back right, two errors cancelling out). Ours, in
     * the room of a debug console command nothing else calls (IFUFSYS_Getattr, 0x5e6c, 56 bytes: now a no-op
     * that says "handled"): after mktime (0x4598: it eq; moveq r0, #0  ->  bl) the offset off, Sony's -1 -> 0
     * kept; before localtime (0x4a90: cmp r3, #0; bge.w ...  ->  bl) the offset onto the utimbuf's two times
     * (those given), returning to Sony's 0x4934 or 0x4922 as its test would have. FUL: the offset in seconds
     * east of UTC (fuw), as the write patch's. Each call site a word written at once (both are word aligned),
     * after all of the room; Sony's back the other way round. The camera's offset now, not the one a file was
     * written with (exFAT keeps that, but FuFsys only hands over the date and time words): a summer photo
     * looks an hour off in winter. */
    {19, 0x5e6cu, 4, FUC, {0x02, 0x28, 0x98, 0xb5}, {0x01, 0x20, 0x70, 0x47}},
    {19, 0x5e70u, 4, FUC, {0x0c, 0x46, 0x00, 0xaf}, {0xa8, 0x42, 0x02, 0xd0}},
    {19, 0x5e74u, 4, FUC, {0x0f, 0xd1, 0x48, 0x68}, {0x0a, 0x49, 0x40, 0x1a}},
    {19, 0x5e78u, 4, FUC, {0x08, 0x49, 0x79, 0x44}, {0x70, 0x47, 0x00, 0x20}},
    {19, 0x5e7cu, 4, FUC, {0xfd, 0xf7, 0xe4, 0xea}, {0x70, 0x47, 0x08, 0x4a}},
    {19, 0x5e80u, 4, FUC, {0x08, 0xb9, 0x01, 0x30}, {0x2b, 0x68, 0x00, 0x2b}},
    {19, 0x5e84u, 4, FUC, {0x05, 0xe0, 0x06, 0x49}, {0x01, 0xdb, 0x9b, 0x18}},
    {19, 0x5e88u, 4, FUC, {0x60, 0x68, 0x79, 0x44}, {0x2b, 0x60, 0x6b, 0x68}},
    {19, 0x5e8cu, 4, FUC, {0xfd, 0xf7, 0xdc, 0xea}, {0x00, 0x2b, 0x04, 0xdb}},
    {19, 0x5e90u, 4, FUC, {0x08, 0xb9, 0xfd, 0xf7}, {0x9b, 0x18, 0x6b, 0x60}},
    {19, 0x5e94u, 4, FUC, {0x44, 0xeb, 0x01, 0x20}, {0xae, 0xf2, 0x60, 0x1e}},
    {19, 0x5e98u, 4, FUC, {0x98, 0xbd, 0x00, 0xbf}, {0x70, 0x47, 0xae, 0xf2}},
    {19, 0x5e9cu, 4, FUC, {0xec, 0x0b, 0x00, 0x00}, {0x72, 0x1e, 0x70, 0x47}},
    {19, 0x5ea0u, 4, FUL, {0xdf, 0x0b, 0x00, 0x00}, {0}},
    {18, 0x4598u, 4, FUC, {0x08, 0xbf, 0x00, 0x20}, {0x01, 0xf0, 0x6a, 0xfc}},
    {18, 0x4a90u, 4, FUC, {0x00, 0x2b, 0xbf, 0xf6}, {0x01, 0xf0, 0xf5, 0xf9}},
    /* Long file names on the SD card (kind LFN; switch filesystem, any card). The card's names went through
     * two 8.3 parsers, FuFsys's (the FUSE layer: every operation converts the path, 0x3e70 -> 0x6074) and Sony
     * Fsys's (fsys_CreatePathInfo, 0x19250, under every Fsys_Open, Stat, FindFirst ...), both driven by the same
     * two tables: a class per character and what may come at each position (8 name characters, '.', 3 more);
     * FuFsys's getattr then looked a name up in a list of the directory's names, 13 bytes each. So a PC's
     * long_name.txt was listed (readdir hands over the card's own names) but "not there". Ours:
     *  - Fsys: a name character, a '.' or a separator may come at any position (position table), and space
     *    + , ; = [ ] are name characters (class table); past the 12th character the position stays at 12, the
     *    copy stops (path not valid) at PathInfo + 0x50 (every caller has 0x54; Sony's restarted the component
     *    there with no bound at all, which only the table kept from happening), also after a '.', and a name
     *    may start with '.' (".Trash-1000"). Code in longnames-fsys.S, at 0x59198: past the end of the code in
     *    the last code page, a copy of the start of the data segment that nothing reads there (the data
     *    mapping's own copy of that page is written by the relocations: checked on the camera, 2026-12-16).
     *  - FuFsys: the same tables; the converter gives -36 for a path over 65 characters at once (Sony's set
     *    -36 but parsed on, into 66-byte buffers: deep paths of short names overflowed); getattr looks a name
     *    over 12 characters up on its own (Fsys_FindFirst with the whole path, into find data of its own: not
     *    the list's, which it goes on reading later) and makes the stat from that with Sony's own code; the list
     *    takes a long name as "" instead of writing a stray zero up to ~255 bytes past its 13-byte field (Sony's,
     *    with long names on the card); rename takes a long new name, and a new path in another directory gets
     *    EXDEV (mv then copies and deletes; Sony's renamed the file in its own directory under the new name);
     *    mkdir says a path over Fsys_Mkdir's 60 characters is too long (Sony's: "no such file").
     *    Code in longnames-fufsys.S, in the zeros past the end of the file in its last code page (0x7d2c).
     * Creating, renaming and removing long names works as well (PrFILE2 underneath knows them). Our code first,
     * then the calls to it, then the tables (the bound before what it bounds); Sony's back the other way round.
     * Each word written at once, and each step leaves code that runs (Sony's 0x3e80 "ite hi" becomes "it hi"
     * before the branch after it goes in). Words: native/longnames-*.S linked at the libraries' addresses,
     * against the 4.01 files. */
    /* Fsys: the cave (0x59198) */
    {22, 0x59198u, 4, LFN, {0x81, 0x12, 0x01, 0x00}, {0x0c, 0x2b, 0x88, 0xbf}},
    {22, 0x5919cu, 4, LFN, {0x41, 0x12, 0x01, 0x00}, {0x0c, 0x23, 0xa6, 0xeb}},
    {22, 0x591a0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0b, 0x0a, 0xba, 0xf1}},
    {22, 0x591a4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x50, 0x0f, 0x00, 0xf6}},
    {22, 0x591a8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x3c, 0xa9, 0xc0, 0xf7}},
    {22, 0x591acu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xa7, 0xb8, 0x09, 0x23}},
    {22, 0x591b0u, 4, LFN, {0xb5, 0x97, 0x01, 0x00}, {0xa6, 0xeb, 0x0b, 0x0a}},
    {22, 0x591b4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0xba, 0xf1, 0x50, 0x0f}},
    {22, 0x591b8u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x00, 0xf6, 0x33, 0xa9}},
    {22, 0x591bcu, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x29, 0x78, 0xc0, 0xf7}},
    {22, 0x591c0u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x9e, 0xb8, 0x10, 0xf0}},
    {22, 0x591c4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x01, 0x0f, 0x04, 0xd0}},
    {22, 0x591c8u, 4, LFN, {0xe1, 0x94, 0x01, 0x00}, {0x01, 0x22, 0x06, 0xf8}},
    {22, 0x591ccu, 4, LFN, {0x29, 0x96, 0x01, 0x00}, {0x01, 0x3b, 0xc0, 0xf7}},
    {22, 0x591d0u, 4, LFN, {0xb5, 0x97, 0x01, 0x00}, {0xcf, 0xb8, 0x10, 0xf0}},
    {22, 0x591d4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x30, 0x0f, 0x0a, 0xd0}},
    {22, 0x591d8u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x15, 0xf8, 0x02, 0x1c}},
    {22, 0x591dcu, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x2e, 0x29, 0x06, 0xd0}},
    {22, 0x591e0u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x2e, 0x21, 0x06, 0xf8}},
    {22, 0x591e4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x01, 0x1b, 0x01, 0x23}},
    {22, 0x591e8u, 4, LFN, {0x78, 0x30, 0x05, 0x00}, {0x02, 0x20, 0xc0, 0xf7}},
    {22, 0x591ecu, 4, LFN, {0x10, 0x00, 0x00, 0x00}, {0x87, 0xb8, 0x00, 0x22}},
    {22, 0x591f0u, 4, LFN, {0x80, 0x30, 0x05, 0x00}, {0xc0, 0xf7, 0xc9, 0xb8}},
    /* Fsys: 192f8 */
    {20, 0x192f8u, 4, LFN, {0x0c, 0x2b, 0x27, 0xd8}, {0x3f, 0xf0, 0x4e, 0xbf}},
    /* Fsys: 1932c */
    {20, 0x1932cu, 4, LFN, {0x09, 0x23, 0x29, 0x78}, {0x3f, 0xf0, 0x3f, 0xbf}},
    /* Fsys: 19414 */
    {20, 0x19414u, 4, LFN, {0x10, 0xf0, 0x01, 0x02}, {0x3f, 0xf0, 0xd5, 0xbe}},
    /* Fsys: positions, classes */
    {21, 0x5071cu, 4, LFN, {0x7f, 0x7f, 0x7f, 0x1f}, {0x7f, 0x7f, 0x7f, 0x7f}},
    {21, 0x50720u, 4, LFN, {0x0b, 0x7d, 0x7d, 0x1d}, {0x7f, 0x7f, 0x7f, 0x7f}},
    {21, 0x50724u, 4, LFN, {0x09, 0x00, 0x00, 0x00}, {0x7f, 0x00, 0x00, 0x00}},
    {21, 0x50748u, 4, LFN, {0x00, 0x10, 0x00, 0x10}, {0x10, 0x10, 0x00, 0x10}},
    {21, 0x50750u, 4, LFN, {0x10, 0x10, 0x04, 0x00}, {0x10, 0x10, 0x04, 0x10}},
    {21, 0x50754u, 4, LFN, {0x00, 0x10, 0x02, 0x08}, {0x10, 0x10, 0x02, 0x08}},
    {21, 0x50760u, 4, LFN, {0x10, 0x10, 0x00, 0x00}, {0x10, 0x10, 0x00, 0x10}},
    {21, 0x50764u, 4, LFN, {0x00, 0x00, 0x00, 0x04}, {0x00, 0x10, 0x00, 0x04}},
    {21, 0x50780u, 4, LFN, {0x50, 0x50, 0x50, 0x40}, {0x50, 0x50, 0x50, 0x50}},
    {21, 0x50784u, 4, LFN, {0x48, 0x40, 0x50, 0x50}, {0x48, 0x50, 0x50, 0x50}},
    /* FuFsys: the cave (0x7d2c) */
    {25, 0x7d2cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb5, 0xfc, 0xf7}},
    {25, 0x7d30u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x78, 0xf9, 0x30, 0xb1}},
    {25, 0x7d34u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xf1, 0x24, 0x04}},
    {25, 0x7d38u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x04, 0xd0, 0x6f, 0xf0}},
    {25, 0x7d3cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x05, 0xfd, 0xf7}},
    {25, 0x7d40u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x7f, 0xbc, 0x10, 0xbd}},
    {25, 0x7d44u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xad, 0xf5, 0x03, 0x6d}},
    {25, 0x7d48u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0x0c, 0x00}},
    {25, 0x7d4cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x80, 0x21, 0x6a, 0x46}},
    {25, 0x7d50u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfb, 0xf7, 0x10, 0xec}},
    {25, 0x7d54u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfc, 0xf7, 0x50, 0xf8}},
    {25, 0x7d58u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb1, 0x05, 0x46}},
    {25, 0x7d5cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfd, 0xf7, 0x70, 0xbc}},
    {25, 0x7d60u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x3b, 0x4c, 0x7c, 0x44}},
    {25, 0x7d64u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x08, 0x22, 0x1d, 0xf8}},
    {25, 0x7d68u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x02, 0x00, 0xa0, 0x54}},
    {25, 0x7d6cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x32, 0x27, 0x2a}},
    {25, 0x7d70u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xf9, 0xd1, 0x54, 0x46}},
    {25, 0x7d74u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x25, 0xfd, 0xf7}},
    {25, 0x7d78u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xd2, 0xbb, 0x10, 0xb5}},
    {25, 0x7d7cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0c, 0x46, 0xfb, 0xf7}},
    {25, 0x7d80u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x7a, 0xea, 0x20, 0x46}},
    {25, 0x7d84u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfb, 0xf7, 0x80, 0xeb}},
    {25, 0x7d88u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0c, 0x28, 0x88, 0xbf}},
    {25, 0x7d8cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x20, 0xbd, 0xe8}},
    {25, 0x7d90u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0x40, 0x1e, 0xf1}},
    {25, 0x7d94u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x06, 0x0e, 0x70, 0x47}},
    {25, 0x7d98u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb5, 0xfb, 0xf7}},
    {25, 0x7d9cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x76, 0xeb, 0x0c, 0x28}},
    {25, 0x7da0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x88, 0xbf, 0x00, 0x20}},
    {25, 0x7da4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xbd, 0x70, 0xb5}},
    {25, 0x7da8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfc, 0xf7, 0x3b, 0xf9}},
    {25, 0x7dacu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xf1, 0x24, 0x04}},
    {25, 0x7db0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x08, 0xbf, 0x00, 0x20}},
    {25, 0x7db4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xd0, 0xb9, 0x07, 0xf1}},
    {25, 0x7db8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x98, 0x00, 0x00, 0xf0}},
    {25, 0x7dbcu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x18, 0xf8, 0x05, 0x46}},
    {25, 0x7dc0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x00}},
    {25, 0x7dc4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0xf0, 0x13, 0xf8}},
    {25, 0x7dc8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xa8, 0x42, 0x0b, 0xd1}},
    {25, 0x7dccu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0x98, 0x01}},
    {25, 0x7dd0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x02}},
    {25, 0x7dd4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x4d, 0xb1, 0x11, 0xf8}},
    {25, 0x7dd8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x3b, 0x12, 0xf8}},
    {25, 0x7ddcu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x6b, 0x01, 0x3d}},
    {25, 0x7de0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xb3, 0x42, 0xf7, 0xd0}},
    {25, 0x7de4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x6f, 0xf0, 0x11, 0x00}},
    {25, 0x7de8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x70, 0xbd, 0x00, 0x20}},
    {25, 0x7decu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x70, 0xbd, 0x02, 0x46}},
    {25, 0x7df0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x46, 0x12, 0xf8}},
    {25, 0x7df4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x3b, 0x33, 0xb1}},
    {25, 0x7df8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x5c, 0x2b, 0x08, 0xbf}},
    {25, 0x7dfcu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x11, 0x46, 0x2f, 0x2b}},
    {25, 0x7e00u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x08, 0xbf, 0x11, 0x46}},
    {25, 0x7e04u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xf5, 0xe7, 0x08, 0x1a}},
    {25, 0x7e08u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x70, 0x47, 0x01, 0xb5}},
    {25, 0x7e0cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x00}},
    {25, 0x7e10u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xff, 0xf7, 0xed, 0xff}},
    {25, 0x7e14u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x01}},
    {25, 0x7e18u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x44, 0x01, 0xbd}},
    {25, 0x7e1cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb5, 0xfb, 0xf7}},
    {25, 0x7e20u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xec, 0xeb, 0x40, 0xf2}},
    {25, 0x7e24u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x41, 0x01, 0xc8, 0xf2}},
    {25, 0x7e28u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x01, 0x88, 0x42}},
    {25, 0x7e2cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0e, 0xd1, 0x04, 0x46}},
    {25, 0x7e30u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0x4c, 0x00}},
    {25, 0x7e34u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfb, 0xf7, 0x28, 0xeb}},
    {25, 0x7e38u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x3c, 0x28, 0x20, 0x46}},
    {25, 0x7e3cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x06, 0xd9, 0x6f, 0xf0}},
    {25, 0x7e40u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x23, 0x00, 0xbd, 0xe8}},
    {25, 0x7e44u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0x40, 0x1e, 0xf1}},
    {25, 0x7e48u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x04, 0x0e, 0x70, 0x47}},
    {25, 0x7e4cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xbd, 0x00, 0xbf}},
    {25, 0x7e50u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xb2, 0x32, 0x01, 0x00}},
    /* FuFsys: the converter bound */
    {23, 0x3e80u, 4, LFN, {0x41, 0x28, 0x8c, 0xbf}, {0x41, 0x28, 0x88, 0xbf}},
    {23, 0x3e84u, 4, LFN, {0x6f, 0xf0, 0x23, 0x05}, {0x00, 0xf0, 0xf9, 0xb8}},
    /* FuFsys: positions, classes */
    {24, 0x6be4u, 4, LFN, {0x00, 0x00, 0x00, 0x10}, {0x00, 0x00, 0x10, 0x10}},
    {24, 0x6bf0u, 4, LFN, {0x04, 0x00, 0x00, 0x10}, {0x04, 0x10, 0x10, 0x10}},
    {24, 0x6c00u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x10, 0x00, 0x10}},
    {24, 0x6c20u, 4, LFN, {0x50, 0x40, 0x48, 0x40}, {0x50, 0x50, 0x48, 0x50}},
    {24, 0x6cc4u, 4, LFN, {0x00, 0x00, 0x75, 0x7f}, {0x00, 0x00, 0x7f, 0x7f}},
    {24, 0x6cccu, 4, LFN, {0x7f, 0x1f, 0x0b, 0x7d}, {0x7f, 0x7f, 0x7f, 0x7f}},
    {24, 0x6cd0u, 4, LFN, {0x7d, 0x1d, 0x09, 0x00}, {0x7f, 0x7f, 0x7f, 0x00}},
    /* FuFsys: 5190 */
    {19, 0x5190u, 4, LFN, {0xfe, 0xf7, 0x70, 0xe8}, {0x02, 0xf0, 0xf3, 0xfd}},
    /* FuFsys: 52c0 */
    {19, 0x52c0u, 4, LFN, {0xfe, 0xf7, 0xe2, 0xe8}, {0x02, 0xf0, 0x6a, 0xfd}},
    /* FuFsys: 546c */
    {19, 0x546cu, 4, LFN, {0xfd, 0xf7, 0x02, 0xef}, {0x02, 0xf0, 0x85, 0xfc}},
    /* FuFsys: 4cb8 */
    {18, 0x4cb8u, 4, LFN, {0xff, 0xf7, 0xb3, 0xf9}, {0x03, 0xf0, 0x75, 0xf8}},
    /* FuFsys: 4d20 */
    {18, 0x4d20u, 4, LFN, {0x07, 0xf5, 0xa0, 0x71}, {0x03, 0xf0, 0x73, 0xf8}},
    /* FuFsys: 4ebc */
    {18, 0x4ebcu, 4, LFN, {0xfe, 0xf7, 0x9c, 0xeb}, {0x02, 0xf0, 0xae, 0xff}},
    /* FuFsys: 504c */
    {19, 0x504cu, 4, LFN, {0xfe, 0xf7, 0xe9, 0xff}, {0x02, 0xf0, 0x6e, 0xfe}},
    /* The NFC tag: a link (A7HACKS.INI's nfc = URL). The camera's NFC chip (Sony's NFC Dynamic Tag, "FeliCa
     * Plug", kernel side nfc.ko) acts as an NFC Forum Type 3 Tag whose blocks im.elf's libInfraNfc.so hands out:
     * on every read of block 0 create_ndef_data builds them anew from get_wifi_configuration (a record of type
     * application/x-sony-pmm with the Wi-Fi Direct SSID and passphrase) and get_aar (an Android app record for
     * PlayMemories), and once a phone has read them all, action_notify_handover starts the Wi-Fi handover.
     * Ours: get_wifi_configuration branches to our code in the zeros at the end of the code page (past the last
     * section, 0x4eac; 0x4eb0..0x4fc0 used), which copies one URI record and returns its length (NFCD: the words
     * a7hacks.c's nfcbuild makes from the link, zeros past it); get_aar adds nothing; the call to
     * action_notify_handover goes; guard_airplane_setting says airplane mode is off (Sony's: NFC only then;
     * its state machine asks it at start and on each airplane mode change, so with airplane mode on already,
     * ours counts from the next of those). Each a word written at once, our code before the branch to it,
     * Sony's back the other way round. A new link while
     * ours is in: the words change in place (a phone reading at that moment may get a mixed record once). */
#define NFCD1(o) {11, 0x4eb0u + 4 * (o), 4, NFCD, {0}, {0}}
#define NFCD4(o) NFCD1(o), NFCD1(o + 1), NFCD1(o + 2), NFCD1(o + 3)
#define NFCD16(o) NFCD4(o), NFCD4(o + 4), NFCD4(o + 8), NFCD4(o + 12)
    NFCD16(0), NFCD16(16), NFCD16(32), NFCD16(48), NFCD4(64),       /* NFCW / 4 words */
    {11, 0x4104u, 4, NFC, {0x0b, 0x49, 0x54, 0x23}, {0x00, 0x20, 0x70, 0x47}},  /* get_aar: movs r0, #0; bx lr */
    {11, 0x40bcu, 4, NFC, {0x10, 0x49, 0x92, 0x23}, {0x00, 0xf0, 0xf8, 0xbe}},  /* get_wifi_configuration: b.w 0x4eb0 */
    {11, 0x4458u, 4, NFC, {0xfe, 0xf7, 0xbc, 0xea}, {0xaf, 0xf3, 0x00, 0x80}},  /* blx action_notify_handover  ->  nop.w */
    {12, 0x37ccu, 4, NFC, {0x1e, 0x4b, 0xf0, 0xb5}, {0x01, 0x20, 0x70, 0x47}},  /* guard_airplane_setting: movs r0, #1; bx lr */
};
#define NH24F ((int)(sizeof h24fs / sizeof h24fs[0]))
#define NH24P ((int)(sizeof h24ps / sizeof h24ps[0]))
/* the peaking colour asked for, as the literal's bytes (Cr, Cb, Y, 0); pkon: one is asked for (a7hacks.pk) */
static u8 pkw[4]; static int pkon;
/* the offset word as its bytes (1, 0, minutes low, high); tzon: the camera knows its offset (udate);
 * fuw: the same offset in seconds (signed, little endian), for FuFsys (FUL) */
static u8 tzw[4], fuw[4]; static int tzon;
/* which places clock24 looks after: 0 the font loop's (all but FSKIND), 1 the file system loop's (TZC, TZL, FUC, FUL, LFN) */
static int h24fsgrp;
#define FSKIND(k) ((k) == TZC || (k) == TZL || (k) == FUC || (k) == FUL || (k) == LFN)
/* is q (n bytes) ours for place P: its new bytes, for PKL any colour word (top byte 0: Sony's is a backup id,
 * 0x01......), for TZL any offset word (low half 1), for FUL any word but Sony's, or for IRIS_S 1..4 digits
 * padded with NULs */
/* the feature a kind belongs to (its places go in together, see clock24) */
static int h24grp(int k) {
    return k == H24 ? 0 : k == LAY ? 1 : (k == IRIS_T || k == IRIS_S || k == IRIS_W) ? 2 : (k == PKC || k == PKL) ? 3
         : (k == TZC || k == TZL) ? 4 : (k == NFC || k == NFCD) ? 5 : (k == FUC || k == FUL) ? 6 : 7;
}
static int h24ours(const struct h24p *P, const u8 *q) {
    if (P->kind == PKL) return q[3] == 0;
    if (P->kind == TZL) return q[0] == 1 && q[1] == 0;
    if (P->kind == FUL) { for (int j = 0; j < 4; j++) if (q[j] != P->old[j]) return 1; return 0; }   /* any offset */
    if (P->kind == NFCD) return 1;           /* any link (ours alone use these zeros) */
    if (P->kind != IRIS_S) { for (int j = 0; j < P->n; j++) if (q[j] != P->nw[j]) return 0; return 1; }
    int d = 0; while (d < P->n && q[d] >= '0' && q[d] <= '9') d++;
    if (!d) return 0;
    for (int j = d; j < P->n; j++) if (q[j]) return 0;
    return 1;
}
/* The live view's aperture (ACT_IconIris in viewUnified2.so) with a lens that tells none (a manual one) reads
 * "F--": the label's template F${v1:2} with v1 copied (memcpy) from a 4 byte string "--". Ours (manuallens on,
 * with any lens, as the widget takes its template, size and place only when it's built, and a lens change
 * doesn't build it anew): the template ${v1} (0x1e04e7f6, the same in every language), the aperture's formats
 * with the F, and with no aperture the focal length set for SteadyShot, which the widget reads itself (our code
 * above): "F1.8", "135mm". The label, sized for "F5.6", shrinks text wider than itself, so its box is wider and
 * the bottom row moves. The widget is built anew on a change of screen and when a menu (C4) closes, and takes its
 * values then and on its events (event id 0, 1 or 0x18000000, GetEventId at 0x30b74e; other events it ignores);
 * ours lets every event through. irisfl: the manual lens's focal length (the helper's own reading, for the
 * status), 0 with any other. */
static u32 irisfl, irisin;              /* irisin: the focal length the label has been given (status iN) */
static int irison;                      /* the iris places ours, with any lens (manuallens on, MOUNT readable) */
static u32 pkin;                        /* 0x1YYCBCR: the peaking colour that is in (status k), 0: Sony's */
static int nfcin;                       /* the NFC tag is our link (status u) */
static int tzin, tzinon;                /* the offset the files get (status z), tzinon: ours is in */
static int lfnin;                       /* long file names: ours is in (status n) */
static u32 h24in, layin;                /* places of the 24 hour time, of the DISP layouts, ours (status h, d) */
static u32 pkold;                       /* the peaking colour clock24 just took out (Sony's back), 0x1YYCBCR */
static int clock24(int on) {
    static u8 b[4096];
    int ok[NH24F];
    for (int f = 0; f < NH24F; f++) {
        struct h24f *F = &h24fs[f]; ok[f] = 0;
        int mine = 0;                                   /* a place of this loop's in this page? */
        for (int k = 0; k < NH24P; k++) if (h24ps[k].f == f && FSKIND(h24ps[k].kind) == h24fsgrp) mine = 1;
        if (!mine) continue;
        if (!F->map) {
            int h = sc(SYS_OPEN, (long)F->path, 0, 0, 0, 0);
            if (h < 0) continue;
            unsigned long long end = 0;
            if (sc(SYS_LLSEEK, h, 0, 0, (long)&end, 2) < 0 || end != F->size) { sc(SYS_CLOSE, h, 0, 0, 0, 0); continue; }
            long a = sc6(SYS_MMAP2, 0, 4096, 1 /* PROT_READ */, 1 /* MAP_SHARED */, h, (long)(F->page >> 12));
            sc(SYS_CLOSE, h, 0, 0, 0, 0);
            if ((unsigned long)a >= (unsigned long)-4095L) continue;
            sc(SYS_MLOCK, a, 4096, 0, 0, 0);
            F->map = (const u8 *)a;
        }
        /* the page as Sony made it, with ours put back: is it the one we know? */
        for (u32 i = 0; i < 4096; i++) b[i] = F->map[i];
        int good = 1;
        for (int k = 0; k < NH24P; k++) {
            const struct h24p *P = &h24ps[k];
            if (P->f != f) continue;
            const u8 *q = F->map + (P->off - F->page);
            int isold = 1;
            for (int j = 0; j < P->n; j++) if (q[j] != P->old[j]) isold = 0;
            if (!isold && !h24ours(P, q)) good = 0;
            for (int j = 0; j < P->n; j++) b[P->off - F->page + j] = P->old[j];
        }
        ok[f] = good && pfnv(b, 4096) == F->hash;
    }
    /* A feature's words go in only if every page it touches is one we know: a call in one page may lead to code in
     * another (a cave), and a page left alone (bytes we don't know: an older build's code, say) must not leave a
     * call to code that isn't there (2026-12-16: the mkdir call went in while the cave page was refused). Else
     * all of that feature's words are Sony's (where their page is one we know). */
    int gok[8];
    for (int g = 0; g < 8; g++) gok[g] = 1;
    for (int k = 0; k < NH24P; k++)
        if (FSKIND(h24ps[k].kind) == h24fsgrp && !ok[h24ps[k].f]) gok[h24grp(h24ps[k].kind)] = 0;
    /* what each place should hold */
    int n = 0, bad = 0; u32 h24c = 0, layc = 0;
    /* Sony's back first, last place first (the template before its string); then ours, in order (the string
     * before the template), so a half done change is still a sensible text */
    for (int pass = 0; pass < 2; pass++)
        for (int x = 0; x < NH24P; x++) {
            int k = pass ? x : NH24P - 1 - x;
            const struct h24p *P = &h24ps[k];
            struct h24f *F = &h24fs[P->f];
            if (FSKIND(P->kind) != h24fsgrp) continue;    /* the other loop's */
            /* each by its switch (a7hacks.c, "the switches"): off, Sony's */
            int mine = P->kind == H24 ? (on && (sw & SW_TIME24)) : P->kind == LAY ? (on && (sw & SW_DISP))
                     : P->kind == IRIS_S ? 0
                     : (P->kind == PKC || P->kind == PKL) ? (on && pkon && (sw & SW_PEAKING))
                     : P->kind == LFN ? (on && (sw & SW_FS))
                     : FSKIND(P->kind) ? (on && tzon && (sw & SW_FS))
                     : (P->kind == NFC || P->kind == NFCD) ? (on && (sw & SW_NFC))
                     : (on && (sw & SW_LENS) && irison);
            if (mine && !gok[h24grp(P->kind)]) { mine = 0; bad = -2; }   /* a page of its feature isn't one we know */
            if (mine != pass) continue;
            if (!ok[P->f]) { bad = -2; continue; }        /* not the library we know: leave it */
            const u8 *want = !mine ? P->old : P->kind == PKL ? pkw : P->kind == TZL ? tzw : P->kind == FUL ? fuw
                          : P->kind == NFCD ? nfcw + (P->off - 0x4eb0u) : P->nw;
            u8 *q = (u8 *)F->map + (P->off - F->page);
            int same = 1;
            for (int j = 0; j < P->n; j++) if (q[j] != want[j]) same = 0;
            if (!same) {
                int r = 1;
                if (P->kind == PKL && !mine && h24ours(P, q))        /* our colour goes: which one it was */
                    pkold = 0x1000000u | (u32)q[2] << 16 | (u32)q[1] << 8 | q[0];
                hold(1);
                if (P->kind == IRIS_W || P->kind == PKL || FSKIND(P->kind) || P->kind == NFC || P->kind == NFCD)
                    r = vrw(mypid, (u32)(unsigned long)q, (u8 *)want, P->n, 1);   /* one aligned word */
                else for (int j = 0; j < P->n && r > 0; j++) {  /* a byte at a time: low first, Sony's back high first */
                    int bb = mine ? j : P->n - 1 - j;
                    if (q[bb] != want[bb]) r = vrw(mypid, (u32)(unsigned long)(q + bb), (u8 *)want + bb, 1, 1);
                }
                sc(0xf0002 /* ARM cacheflush */, (long)q, (long)(q + P->n), 0, 0, 0);
                hold(0);
                if (r <= 0) { bad = -3; continue; }
                /* the call to our code is Sony's again: a moment before our code goes, should the UI be in it */
                if (P->kind == IRIS_W && !mine) { long ts[2] = {0, 200000000}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
            }
            if ((P->kind == H24 || P->kind == LAY) && mine) { n++; if (P->kind == H24) h24c++; else layc++; }
        }
    if (!h24fsgrp) { h24in = h24c; layin = layc; }
    irisin = 0;                                  /* every iris place ours: the label says so */
    { int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
          if (P->kind != IRIS_T && P->kind != IRIS_W) continue;
          all++; if (h24fs[P->f].map && h24ours(P, h24fs[P->f].map + (P->off - h24fs[P->f].page))) t++; }
      if (t == all && on) irisin = irisfl; }
    pkin = 0;                                    /* every peaking place ours: the colour (status kYYCBCR) */
    { int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
          if (P->kind != PKC && P->kind != PKL) continue;
          all++; if (h24fs[P->f].map && h24ours(P, h24fs[P->f].map + (P->off - h24fs[P->f].page))) t++; }
      if (t == all && on && pkon) pkin = 0x1000000u | (u32)pkw[2] << 16 | (u32)pkw[1] << 8 | pkw[0]; }
    tzinon = 0;                                  /* every offset place ours: the offset the files get (status z) */
    { int t = 0, all = 0; const u8 *w = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
          if (!FSKIND(P->kind) || P->kind == LFN) continue;
          const u8 *q = h24fs[P->f].map ? h24fs[P->f].map + (P->off - h24fs[P->f].page) : 0;
          all++; if (q && h24ours(P, q)) { t++; if (P->kind == TZL) w = q; } }
      if (t == all && on && tzon && w) { tzinon = 1; tzin = (short)(w[2] | w[3] << 8); } }
    if (h24fsgrp) {                              /* every long name place ours (status n) */
        int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
            if (P->kind != LFN) continue;
            all++; if (h24fs[P->f].map && h24ours(P, h24fs[P->f].map + (P->off - h24fs[P->f].page))) t++; }
        lfnin = t == all && on && (sw & SW_FS);
    }
    if (!h24fsgrp) {                             /* every NFC place ours, with this link: the tag is it (status u) */
        int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
            if (P->kind != NFC && P->kind != NFCD) continue;
            const u8 *q = h24fs[P->f].map ? h24fs[P->f].map + (P->off - h24fs[P->f].page) : 0;
            const u8 *w = P->kind == NFCD ? nfcw + (P->off - 0x4eb0u) : P->nw;
            all++; if (q) { int same = 1; for (int j = 0; j < P->n; j++) if (q[j] != w[j]) same = 0; t += same; } }
        nfcin = t == all && on && (sw & SW_NFC);
    }
    if (!on) for (int f = 0; f < NH24F; f++) if (h24fs[f].map) { sc(SYS_MUNMAP, (long)h24fs[f].map, 4096, 0, 0, 0); h24fs[f].map = 0; }
    return n ? n : bad;
}
static void picsreset(void) { for (int k = 0; k < NPP; k++) { pps[k].map = 0; pps[k].on = 0; } picflush = 0; if (sfd >= 0) sc(SYS_CLOSE, sfd, 0, 0, 0, 0); sfd = -2; for (unsigned c = 0; c < sizeof cts / sizeof cts[0]; c++) cts[c].map = 0; for (int c = 0; c < NH24F; c++) h24fs[c].map = 0; }
