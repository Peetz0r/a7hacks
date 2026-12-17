/* pics.c: the UI's pictures with lettering in them, and the text accent colour: the pictures' part of the UI patcher
 * (patcher.c, --font-patcher).
 * ---- the UI's pictures with lettering in them ----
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
#include "a7hacks.h"
#include "picpatch.h"
struct pp pps[] = {
    {PICDIR "image_cmn_43.uxc", PC_SIZE, pc_head, PC_COUNT, pc_off, pc_len, pc_old, pc_ohash, pc_raw, pc_wh, pc_run, pc_rlen, pc_fnlen, pc_fnew, pc_runs, pc_rid, PC_NRID, pc_rix, 0, 0},
    {PICDIR "image_EVF.uxc", PE_SIZE, pe_head, PE_COUNT, pe_off, pe_len, pe_old, pe_ohash, pe_raw, pe_wh, pe_run, pe_rlen, pe_fnlen, pe_fnew, pe_runs, pe_rid, PE_NRID, pe_rix, 0, 0},
    {PICDIR "image_DSLR_Only_43.uxc", PD_SIZE, pd_head, PD_COUNT, pd_off, pd_len, pd_old, pd_ohash, pd_raw, pd_wh, pd_run, pd_rlen, pd_fnlen, pd_fnew, pd_runs, pd_rid, PD_NRID, pd_rix, 0, 0},
    {PICDIR "image_DSC_Only_43.uxc", PS_SIZE, ps_head, PS_COUNT, ps_off, ps_len, ps_old, ps_ohash, ps_raw, ps_wh, ps_run, ps_rlen, ps_fnlen, ps_fnew, ps_runs, ps_rid, PS_NRID, ps_rix, 0, 0},
};
_Static_assert(sizeof pps / sizeof pps[0] == NPP, "NPP: the number of picture files");
/* Which way the pictures are done (PW_FONT, PW_ACCENT: picbuild.c), from the font and accentcolor switches
 * (A7HACKS.INI, see switches.c) and the accent's hue (pictabs). Chosen when the font patcher starts.
 * Any way can follow any other without a cold start: a picture ours another way (or changed some other way) is
 * made again from Sony's original, read from flash (picorig), and one this way leaves alone gets the original
 * back. picwh: the way and the hue, as the record has them per picture. */
int picway;
static u32 picwh;
struct picst pic;
static u8 pbad[NPP][PIC_MAXCOUNT];       /* pictures that didn't come out as expected: left alone (2: no original to be
                                            had, 3: stays Sony's, no room) */
static u8 pok[NPP][PIC_MAXCOUNT];        /* pictures found as this way wants them (their pages are locked, so they
                                            stay): not hashed again while the rest are being done */
int picflush;                     /* the label store also gives up its copies of the pictures we change */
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
static int precdirty;
static int precloaded;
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

void picunmap(int k) { if (pps[k].map) sc(SYS_MUNMAP, (long)pps[k].map, pps[k].size, 0, 0, 0); pps[k].map = 0; }
/* maps picture file k (lock: and locks the pages that change): 0 ok, <0 error */
int picmap(int k, int lock) {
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
int pbdev = -2;                   /* the block device of the file system with PICDIR (-1: none found) */
static int pfile[NPP];                   /* the picture files, open for FIBMAP (0: not yet, -1: can't) */
u32 pbsz;
static u32 pbsh;                   /* the file system's block size, and its log2 (no division here) */
static u8 porig[PIC_MAXRAW + PIC_MAXRAW / 8 + 4096];
u8 pblk[4096];
static void picbdev(void) { pbdev = mountdev("/usr"); }     /* (PICDIR is /usr/share/app/) */
/* Sony's original (packed) of picture i of file k, from flash: a pointer to it (porig), or 0 */
const u8 *picorig(int k, int i) {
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
    return fnv(porig, n) == P->old[i] ? porig : 0;
}

/* is picture i of file k n bytes with hash h in RAM (zeros after it)? */
static int picis(const struct pp *P, int i, u32 n, u32 h) {
    const u8 *p = P->map + P->off[i];
    if (!n || n > P->len[i]) return 0;
    for (u32 j = n; j < P->len[i]; j++) if (p[j]) return 0;
    return fnv(p, n) == h;
}
/* picture i of file k in RAM: 1 = ours (this way: picwh), 0 = the original (by its hash), 2 = ours another way,
 * -1 = something else */
static int picstate(int k, int i) {
    const struct pp *P = &pps[k];
    if (precn(k, i) && picis(P, i, precn(k, i), prech(k, i))) return precw(k, i) == picwh ? 1 : 2;
    if (fnv(P->map + P->off[i], P->len[i]) == P->old[i]) return 0;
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
    if (what == PB_MERGED || what == PB_PADDING || what == PB_KEPTFONT) pic.merged++;
    u32 raw = P->raw[i] & PF_SIZE;
    u32 uh = fnv(what == PB_MERGED || what == PB_PADDING ? pmrg : pbuf, raw);
    hold(1);                                   /* a stop waits until the picture is written whole */
    /* in the record first: should the patcher stop half way, the picture is neither Sony's nor this, and made again
     * from flash next time (one that kept our lettering in Sony's colours, as its colours didn't fit, is this way's
     * too) */
    precn(k, i) = (u32)n; prech(k, i) = fnv(pout, (u32)n); precw(k, i) = picwh; precu(k, i) = uh; precp(k, i) = prevu;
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
static int picfirstin;            /* the first PIC_NFIRST of pic_ord (the ones seen most) are all in */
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
    pic.other = other;
    pic.noroom = noroom;
    return done;
}
/* how many pictures in RAM aren't Sony's; restore (--font-restore, with /dev/mem open): Sony's back first, from
 * flash, where they aren't */
int picsnew(int restore) {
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
            if (st != 0 && (!restore || memfd < 0 || picset(k, i, st) != 0)) n++;
        }
        if (!held) picunmap(k);
    }
    picrecsave();
    return n;
}
/* is id one of the pictures we change, or changed (in a file the font patcher looks after)? -1 no, else k << 16 | i */
int picfind(u32 id) {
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
int ispic(u32 id) { return picfind(id) >= 0; }
/* ---- textures the UI unpacked before our pictures came in ----
 * The UI unpacks a picture straight into its graphics memory (which it maps from /dev/stream), exactly as the
 * file has it unpacked (the GPU's tiled RGBA4444). Views made at the factory, before the boot snapshot (the
 * menus' highlight bars, the selected tab, the gradient behind the shutter speed, ...), keep the copies they made
 * then for as long as the camera runs and never read the file again. Such a copy is brought up to date where it
 * is: through our own mapping of /dev/stream (the way the UI reaches it, so the GPU sees the writes), and only
 * when it holds exactly Sony's picture (its hash, picpatch.h _ohash) or the version of ours the file had before
 * (precp), so a header we misread costs nothing. Two ways to find them: the label store's entries (picpaint, from
 * tcwalk) and the views' own texture headers (texpass, below). */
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
int picpaint(int pid, u32 entry, u32 id) {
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
static u32 col_new[COL_N + 1];
static u32 sty_new[STY_N + 1];   /* their colours in the accent's hue: colsnew() */
static struct ct cts[] = {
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
    if (fnv(b, C->size) != C->hash) return -2;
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
int colours(int on) {
    int n = 0, bad = 0;
    for (unsigned c = 0; c < sizeof cts / sizeof cts[0]; c++) { int r = colours1(&cts[c], on); if (r < 0) bad = r; else n += r; }
    return n ? n : bad;
}
/* The views' own textures (see texwrite above): each has a header in the UI's own data: ...,
 * width | height << 16 (whole tiles), 1, 0, its physical address, its resource id 0x02xxxxxx. Walks the UI's
 * [heap] and anonymous memory for such headers of our pictures, whose texture lies wholly inside one of the
 * UI's /dev/stream mappings. Returns how many textures changed, or <0 (can't). */
u32 txpa[MAXTEX];
int ntx;
u8 tpg[4096];
static int texpaint(u32 res, u32 tpa, u32 dim) {
    int ki = picfind(0x1a000000u | (res & 0xffffff));
    if (ki < 0) return 0;
    u32 raw = pps[ki >> 16].raw[ki & 0xffff] & PF_SIZE;
    int in = 0;
    for (int s_ = 0; s_ < nstreams; s_++) if (tpa >= streampa[s_] && streamlen[s_] >= raw && tpa - streampa[s_] <= streamlen[s_] - raw) in = 1;
    if (!in) return 0;
    for (int j = 0; j < ntx; j++) if (txpa[j] == tpa) return 0;       /* seen already (a header seen twice) */
    if (ntx < MAXTEX) txpa[ntx++] = tpa;
    return texwrite(ki, tpa, dim & 0xffff, dim >> 16);
}
static int texpass(void) {
    findprocs(0);
    if (!npids) return -1;
    int pid = pids[0];
    nstreams = 0; wantstream = 1; heaponly = 1; int r = readmaps(pid); heaponly = 0; wantstream = 0;
    if (r < 0 || !nstreams) return -1;
    int f = pm_open(pid); if (f < 0) return -1;
    int changed = 0; ntx = 0;
    for (int k = 0; k < nmaps; k++)
        for (u32 va = mstart[k]; va < mend[k]; va += 4096) {
            u8 e[8]; unsigned long long res; u32 pa;
            if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) < 0 || sc(SYS_READ, f, (long)e, 8, 0, 0) != 8) continue;
            if (!(pa = pm_phys(e, va)) || pread_(pa, tpg, 4096) < 0) continue;
            for (int j = 16; j + 4 <= 4096; j += 4) {
                u32 id = rd32(tpg + j);
                if (id >> 24 != 2 || rd32(tpg + j - 12) != 1 || rd32(tpg + j - 8) != 0) continue;
                if (texpaint(id, rd32(tpg + j - 4), rd32(tpg + j - 16)) > 0) changed++;
            }
        }
    return changed;
}

/* ---- the pictures' part of the UI patcher (patcher.c) ----
 * Before the font: the picture files mapped and locked, whatever the switches (a page read again from flash next to
 * one of ours: a broken picture), the colour tables and the text colours for the hue, and the way the pictures are
 * done: our lettering, the accent, both, or (both off) none, whatever they were (one ours another way is made
 * again from Sony's original, from flash: picorig). */
void picsetup(void) {
    pic.on = picsopen();
    pictabs(sw & SW_ACCENT ? swhue : 0);           /* the colour tables, and the text colours, for this hue */
    colsnew();
    picway = (sw & SW_FONT ? PW_FONT : 0) | (sw & SW_ACCENT && pichue ? PW_ACCENT : 0);
    picwh = pwhcode(picway, pichue);
}
/* after the font: the text colours Sony's without the accent, and none of ours in yet */
static u32 texd2;                     /* the next look at the textures (picrecheck) */
void picbegin(void) {
    if (!(sw & SW_ACCENT)) colours(0);                          /* the text colours: Sony's */
    picflush = 0;                     /* the label store gives up its copies of our pictures once all are in */
    pic.state = 0;
    pic.texd = -2; texd2 = 0;         /* textures brought up to date (-2: not looked yet, -1: can't), next look */
    pic.texe = pic.texa = -1;         /* -1: the first pictures (the first batch) aren't all in yet */
}
/* the text accent colour (status a) */
void colstep(void) { pic.acc = (sw & SW_ACCENT) ? colours(1) : 0; }
#define PIC_BATCH 100                   /* pictures per pass of the UI patcher (passes 10 ms apart while there are more) */
/* a batch of pictures; once all are in, a look at a slice of them. 1: they have just all come in (the label
 * store's copies go: picflush) */
int picstep(void) {
    pic.done = 0; pic.left = 0;
    if (pic.on && pic.state != 2) {         /* a batch at a time; once all are in, the label store's copies go */
        pic.done = picsdo(PIC_BATCH, &pic.left);
        if (pic.texa < 0 && pic.left) {                 /* the first batch is in: the menus' highlights on screen at once */
            int r = texpass(); pic.texa = r > 0 ? r : 0;
        }
        if (pic.texe < 0 && picfirstin && pic.left) {   /* the ones seen most are in: those already on screen too, now */
            int r = texpass(); pic.texe = r > 0 ? r : 0;
        }
        if (!pic.left) { pic.state = 2; picflush = 1; return 1; }
    } else if (pic.on) { int z; pic.done = picsdo(0, &z); }
    return 0;
}
/* once all are in: the pictures the UI unpacked before ours came (texpass), then once more ten minutes later */
void picrecheck(void) {
    if (pic.state == 2 && (pic.texd == -2 || (texd2 && secs() >= texd2))) {
        int r = texpass();
        if (r >= 0) pic.texd = (pic.texd > 0 ? pic.texd : 0) + r; else if (pic.texd == -2) pic.texd = r;
        texd2 = texd2 ? 0 : secs() + 600;        /* once more ten minutes later, then no more */
    }
}
