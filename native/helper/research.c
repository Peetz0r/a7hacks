/* research.c: liba7research.so, the research and test modes, not used by the app: memory dumps and watches, register reads, benchmarks,
 * OSD and timing tests, --android-font, --pic-census, --pic-bench, --pic-flash, --glyph-cache. */
#include "a7hacks.h"

#include "picpatch.h"                   /* (PIC_MAXRAW) */
/* M path: copies the UI's own data (its [heap] and anonymous mappings) to path, for looking at elsewhere.
 * Per mapping: u32 start, u32 end, then its bytes (pages that aren't there as zeros). Reads only. */
static int memdump(const char *path, int dev) {
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    int pid = pids[0];
    heaponly = dev ? 2 : 1; int r = readmaps(pid); heaponly = 0;
    if (r < 0) { out("error maps"); return 2; }
    int o = sc(SYS_OPEN, (long)path, 01 | 0100 | 01000, 0644, 0, 0);
    if (o < 0) { out("error open output"); return 2; }
    int f = pm_open(pid); u32 total = 0;
    for (int k = 0; k < nmaps; k++) {
        u8 hd[8]; wr32(hd, mstart[k]); wr32(hd + 4, mend[k]);
        sc(SYS_WRITE, o, (long)hd, 8, 0, 0);
        for (u32 va = mstart[k]; va < mend[k]; va += 4096) {
            u8 e[8]; unsigned long long res; u32 pa = 0;
            if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) >= 0 && sc(SYS_READ, f, (long)e, 8, 0, 0) == 8)
                pa = pm_phys(e, va);
            if (!pa || pread_(pa, spage, 4096) < 0) for (int i = 0; i < 4096; i++) spage[i] = 0;
            if (sc(SYS_WRITE, o, (long)spage, 4096, 0, 0) != 4096) { sc(SYS_CLOSE, o, 0, 0, 0, 0); out("error write"); return 2; }
            total++;
        }
    }
    sc(SYS_CLOSE, o, 0, 0, 0, 0);
    out("pid "); outn((u32)pid); out(": "); outn((u32)nmaps); out(" mappings, "); outn(total / 256); out(" MB");
    return 0;
}

/* --glyph-cache --list: lists the cached glyphs that aren't stale (drawn since the last --glyph-cache --mark-stale / --font-patcher), with their font's name and a
 * picture of each, straight to stdout. A glyph image: +24 width, +26 height, +28 bytes per row, +32 bits per
 * pixel, the pixels from +36; a scaled font's first word points at its font, whose first word points at its name */
static u8 gbuf[0x1400 + 64];
static void cachelist(int pid, u32 s) {
    if (vrw(pid, s, sbuf, SRV_SIZE, 0) != 1) return;
    for (int i = 0; i < FS_HASH; i++) {
        u32 e = rd32(sbuf + SRV_BUCKETS + 4 * i);
        for (int n = 0; e && n < 512; n++) {
            u8 ce[CE_SIZE];
            if ((e & 3) || !inrng(e) || vrw(pid, e, ce, CE_SIZE, 0) != 1 || ce[CE_TYPE + 1] != 0x7f) break;
            u32 data = rd32(ce + CE_DATA), sf = rd32(ce + 16);
            e = rd32(ce + CE_NEXT);
            if (ce[CE_FLAGS + 3] & 0x80) continue;
            say("glyph "); sayn(ce[6] | ce[7] << 8); say(" type "); sayx(ce[4] | ce[5] << 8); say(" scaled font "); sayx(sf);
            u8 t[48]; u32 fo, nm;
            if (inrng(sf) && vrw(pid, sf, t, 4, 0) == 1 && inrng(fo = rd32(t)) && vrw(pid, fo, t, 4, 0) == 1 &&
                inrng(nm = rd32(t)) && vrw(pid, nm, t, 47, 0) == 1) {
                t[47] = 0; for (int k = 0; t[k]; k++) if (t[k] < 32 || t[k] > 126) { t[k] = 0; break; }
                say(" font \""); say((const char *)t); say("\"");
            }
            if (!inrng(data) || vrw(pid, data, gbuf, 36, 0) != 1) { say("\n"); continue; }
            u32 size = rd32(gbuf + 4); int w = (short)(gbuf[24] | gbuf[25] << 8), h = (short)(gbuf[26] | gbuf[27] << 8);
            int bpl = (short)(gbuf[28] | gbuf[29] << 8), bpp = gbuf[32];
            say(" "); sayn((u32)w); say("x"); sayn((u32)h); say(" "); sayn((u32)bpp); say("bpp\n");
            if (w <= 0 || h <= 0 || w > 80 || h > 80 || (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8) ||
                bpl * 8 < w * bpp || size > sizeof gbuf || 36 + (u32)(bpl * h) > size || vrw(pid, data, gbuf, (int)size, 0) != 1) continue;
            for (int y = 0; y < h; y++) {
                char row[84]; int k = 0; row[k++] = '|';
                for (int x = 0; x < w; x++) {
                    int bit = x * bpp, v = (gbuf[36 + y * bpl + bit / 8] >> (8 - bpp - bit % 8)) & ((1 << bpp) - 1);
                    row[k++] = " .:-=+*#%@"[bpp == 1 ? v * 9 : bpp == 2 ? v * 3 : bpp == 4 ? v * 9 / 15 : v * 9 / 255];
                }
                row[k++] = '\n'; row[k] = 0; say(row);
            }
        }
    }
}

/* --glyph-cache: show the UI's glyph cache and label cache; --mark-stale: and mark the glyphs stale and take the drawn labels out
 * (the ones not in use right then); --list: list the glyphs drawn since */
static int cacheall;
static int cacheshow(int mark) {
    memfd = sc(SYS_OPEN, (long)"/dev/mem", mark == 1 ? 2 : 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(cacheall);
    if (!npids) { out("noui"); return 1; }
    int shown = 0;
    for (int k = 0; k < npids; k++) {
        int pid = pids[k];
        heaponly = 1; int r = readmaps(pid); heaponly = 0;
        if (r < 0) continue;
        findservers(pid);
        if (cacheall && !nsrv) continue;
        if (shown++) out("; ");
        out("pid "); outn((u32)pid);
        { char path[40], nm[20]; procpath(path, pid, "comm"); int h = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
          if (h >= 0) { int r = sc(SYS_READ, h, (long)nm, sizeof nm - 1, 0, 0); sc(SYS_CLOSE, h, 0, 0, 0, 0);
                        if (r > 0) { nm[r] = 0; for (int i = 0; nm[i]; i++) if (nm[i] == '\n') nm[i] = 0; out(" ("); out(nm); out(")"); } } }
        out(": "); outn((u32)nsrv); out(" font cache(s)");
        for (int s = 0; s < nsrv; s++) {
            u32 c = 0, st = 0, m = 0;
            int broken = walkcache(pid, srv[s], mark == 1, &c, &st, &m);
            out(", at "); outx(srv[s]); out(" heap "); outn(rd32(sbuf + SRV_USED)); out("/"); outn(rd32(sbuf + SRV_HEAP));
            out(" glyphs "); outn(c); out(" stale "); outn(st);
            if (mark == 1) { out(" marked "); outn(m); }
            if (broken) out(" (busy)");
            if (mark == 2) cachelist(pid, srv[s]);
        }
        if (cacheall && !nsrv) continue;
        findlabels(pid);
        if (!tcm) {          /* what the search saw: pages, entry-like spots, then the most named addresses */
            out(", no label cache (heap "); outn((u32)heapmap); out(" ranges "); outn((u32)nmaps); out(" pages "); outn(tcpages);
            out(" spots "); outn(tcmatch); out(":");
            for (int r = 0; r < 6; r++) {
                int b = -1;
                for (int c = 0; c < tcnc; c++) if ((cn[c] & 0xfffff) && (b < 0 || (cn[c] & 0xfffff) > (cn[b] & 0xfffff))) b = c;
                if (b < 0) break;
                out(" "); outx(cm[b]); out("x"); outn(cn[b] & 0xfffff);
                if (cn[b] >> 31) { out("/"); outn(cn[b] >> 20 & 0x7ff); }
                cn[b] = 0;
            }
            out(")"); continue;
        }
        u32 t = 0, taken = 0; nold = 0; int broken = tcwalk(pid, mark == 1 ? 1 : 2, &t, &taken);
        out(", labels at "); outx(tcm); out(" bytes "); outn(rd32(tbuf + TC_USED)); out(" texts "); outn(t);
        if (mark == 1) { out(" taken out "); outn(taken); out(" in use "); outn((u32)nold); }
        if (broken) out(" (busy)");
    }
    return 0;
}

/* --pic-census: which of our pictures the UI has unpacked right now (read only). Both kinds of texture header in
 * the UI's [heap] and anonymous memory: the views' own (as texpass) and the label store's (0xabcdef, as
 * picpaint). One line each: S (still Sony's picture) or N (not: ours, or changed since), the file (0 cmn, 1 EVF,
 * 2 DSLR, 3 DSC), the resource id, the size, the physical address; then "census N textures". For finding the
 * pictures that are on screen most (the patcher's order). */
static int census1(u32 res, u32 tpa, u32 dim) {
    int ki = picfind(0x1a000000u | (res & 0xffffff));
    if (ki < 0) return 0;
    int k = ki >> 16, i = ki & 0xffff;
    u32 raw = pps[k].raw[i] & PF_SIZE, tw = dim & 0xffff, th = dim >> 16;
    if (!tw || !th || tw * th * 2 != raw || raw > PIC_MAXRAW || (tpa & 3)) return 0;
    if (tpa < RAM_LO || tpa - RAM_LO > RAM_SIZE - raw) return 0;
    for (int j = 0; j < ntx; j++) if (txpa[j] == tpa) return 0;
    if (ntx < MAXTEX) txpa[ntx++] = tpa;
    if (pread_(tpa, pbuf, (int)raw) < 0) return 0;
    say(fnv(pbuf, raw) == pps[k].ohash[i] ? "S " : "N "); sayn((u32)k); say(" ");
    sayx(0x02000000u | (res & 0xffffff)); say(" "); sayn(tw); say("x"); sayn(th); say(" "); sayx(tpa); say("\n");
    return 1;
}
static int census(void) {
    if (!havedata) { out("error data file"); return 2; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    for (int k = 0; k < NPP; k++) { pps[k].on = 0; if (picmap(k, 0) == 0) pps[k].on = 1; }
    pictabs(75); picway = PW_FONT | PW_ACCENT;        /* every picture we may change, whatever the switches */
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    int pid = pids[0];
    nstreams = 0; heaponly = 1; int r = readmaps(pid); heaponly = 0;
    if (r < 0) { out("error maps"); return 2; }
    int f = pm_open(pid); if (f < 0) { out("error pagemap"); return 2; }
    int n = 0; ntx = 0;
    for (int k = 0; k < nmaps; k++)
        for (u32 va = mstart[k]; va < mend[k]; va += 4096) {
            u8 e[8]; unsigned long long res; u32 pa;
            if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) < 0 || sc(SYS_READ, f, (long)e, 8, 0, 0) != 8) continue;
            if (!(pa = pm_phys(e, va)) || pread_(pa, tpg, 4096) < 0) continue;
            for (int j = 0; j + 4 <= 4096; j += 4) {
                u32 w = rd32(tpg + j);
                if (j >= 16 && w >> 24 == 2 && rd32(tpg + j - 12) == 1 && rd32(tpg + j - 8) == 0)
                    n += census1(w, rd32(tpg + j - 4), rd32(tpg + j - 16));
                else if (w == 0xabcdefu && j + 0x2c <= 4096)
                    n += census1(rd32(tpg + j + 0x28), rd32(tpg + j + 0x24), rd32(tpg + j + 0x18));
            }
        }
    out("census "); outn((u32)n); out(" textures");
    return 0;
}

/* --pic-bench: where the font patcher's time goes with the pictures, measured on the camera, the way the switches
 * say (/android/dev/a7hacks.on: font, accentcolor and its hue): each of Sony's pictures made ours (picbuild:
 * unpacked, cleared, our pixels put in, coloured, packed, and made to fit if it doesn't), hashed, and "written" the
 * patcher's way (physical address, /dev/mem) into a buffer of our own; at nice 19, like the patcher. Counts how
 * each came out (no room, font only, exact, merged, padding, kept font only). Writes nothing of the camera's.
 * First: how many of the files' pages are in RAM (mincore). */
#define SYS_MINCORE 219
static u8 benchw[PIC_MAXRAW + PIC_MAXRAW / 8 + 4096];
static int bench(int hue) {
    if (!havedata) { out("error data file"); return 2; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    sc(SYS_NICE, 19, 0, 0, 0, 0);
    swread();                                  /* the way the switches say (accentcolor's hue too) */
    if (hue != 999) { sw |= SW_ACCENT; swhue = hue; if (!(hue % 360)) sw &= ~SW_ACCENT; }   /* or the hue given */
    pictabs(sw & SW_ACCENT ? swhue : 0);
    picway = (sw & SW_FONT ? PW_FONT : 0) | (sw & SW_ACCENT && pichue ? PW_ACCENT : 0);
    for (u32 j = 0; j < sizeof benchw; j += 4096) benchw[j] = 1;      /* its pages there */
    static u32 tt[3], kinds[6]; u32 t0 = usnow(), n = 0, bytes = 0, res = 0, pages = 0, notsony = 0;
    static u8 vec[8192];
    for (int k = 0; k < NPP; k++) {
        if (picmap(k, 0) < 0) continue;
        struct pp *P = &pps[k];
        u32 np = (P->size + 4095) / 4096;
        if (np <= sizeof vec && sc(SYS_MINCORE, (long)P->map, P->size, (long)vec, 0, 0) == 0)
            for (u32 j = 0; j < np; j++) { pages++; res += vec[j] & 1; }
        for (int i = 0; i < P->count; i++) {
            if (!picchanges(P->raw[i], picway)) continue;
            if (fnv(P->map + P->off[i], P->len[i]) != P->old[i]) { notsony++; continue; }   /* made from Sony's only */
            u32 a = usnow();
            int what = 0;
            int m = picbuild(P->map + P->off[i], P->len[i], P->raw[i], P->wh[i], P->runs + P->run[i], P->rlen[i], P->fnlen[i],
                             P->fnew[i], picway, &what);
            u32 b = usnow();
            if (m <= 0) { kinds[0]++; continue; }
            kinds[what]++;
            volatile u32 h = fnv(pout, (u32)m); (void)h;
            u32 c = usnow();
            vrw(mypid, (u32)(unsigned long)benchw, pout, m, 1);
            u32 d = usnow();
            tt[0] += b - a; tt[1] += c - b; tt[2] += d - c;
            n++; bytes += P->raw[i] & PF_SIZE;
        }
        picunmap(k);
    }
    u32 all = usnow() - t0;
    static const char *nm[3] = {" make ", ", hash ", ", write "};
    out("bench hue "); outn((u32)(pichue < 0 ? 360 + pichue : pichue)); out(", "); outn(n); out(" pictures, ");
    outn(bytes >> 10); out(" KB, "); outn(all / 1000u); out(" ms:");
    for (int x = 0; x < 3; x++) { out(nm[x]); outn(tt[x] / 1000u); out(" ms"); }
    static const char *kn[6] = {"; no room ", ", font only ", ", exact ", ", merged ", ", padding ", ", kept font only "};
    for (int x = 0; x < 6; x++) { out(kn[x]); outn(kinds[x]); }
    if (notsony) { out("; not Sony's (left out) "); outn(notsony); }
    out("; pages in RAM before: "); outn(res); out("/"); outn(pages);
    return 0;
}

/* --memory-changes start len [ms]: which 64 KB blocks of physical memory change (for finding the live view's
 * buffers, which av-cam fills from inside the kernel: no Linux process maps them). start and len in hex, whole blocks, in RAM;
 * ms (decimal, default 100) between the two passes. Read only: /dev/mem is opened read only; each block is read
 * twice and hashed. Prints one line per MB: its address, then one character per block: C changed, 0 all zero,
 * a untouched since power-on (DRAM's 0xaa pattern with a few bits flipped), . the same both times; and the time
 * one pass took. */
#define MCBLK 0x10000u
static u8 mcbuf[MCBLK];
static u32 mchash[9216];                     /* 576 MB in blocks */
static u8 mckind[9216];
static int mcpass(u32 start, u32 nb, int second) {
    for (u32 b = 0; b < nb; b++) {
        if (pread_(start + b * MCBLK, mcbuf, MCBLK) < 0) return -1;
        u32 h = 2166136261u, zero = 0, aa = 0;
        for (u32 i = 0; i < MCBLK; i += 4) {
            u32 w = rd32(mcbuf + i);
            h = (h ^ w) * 16777619u;
            if (!w) zero++;
            for (int k = 0; k < 32; k += 8) if ((w >> k & 255) == 0xaa) aa++;
        }
        if (!second) {
            mchash[b] = h;
            mckind[b] = zero == MCBLK / 4 ? '0' : aa >= MCBLK / 4 ? 'a' : '.';
        } else if (h != mchash[b]) mckind[b] = 'C';
    }
    return 0;
}
static int memchanges(const char *s, const char *l, const char *m) {
    u32 start = 0, len = 0, ms = 100;
    for (const char *p = s; *p; p++) { int v = hexv(*p); if (v < 0) { out("error usage"); return 1; } start = start << 4 | (u32)v; }
    for (const char *p = l; *p; p++) { int v = hexv(*p); if (v < 0) { out("error usage"); return 1; } len = len << 4 | (u32)v; }
    if (m && (!dec(m, &ms) || ms > 10000)) { out("error usage"); return 1; }
    if (!*s || !*l || !len || (start | len) & (MCBLK - 1) || len / MCBLK > sizeof mchash / 4) { out("error usage"); return 1; }
    if (start - RAM_LO >= RAM_SIZE || RAM_SIZE - (start - RAM_LO) < len) { out("error not in RAM"); return 2; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    u32 nb = len / MCBLK, t0 = usnow();
    if (mcpass(start, nb, 0) < 0) { out("error read"); return 2; }
    u32 t1 = usnow();
    long ts[2] = {(long)(ms / 1000), (long)(ms % 1000) * 1000000};
    sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    if (mcpass(start, nb, 1) < 0) { out("error read"); return 2; }
    u32 per = MCBLK * 16 > len ? nb : 16;
    for (u32 b = 0; b < nb; b += per) {
        sayx(start + b * MCBLK); say(" ");
        sc(SYS_WRITE, 1, (long)(mckind + b), (long)(nb - b < per ? nb - b : per), 0, 0); say("\n");
    }
    out("pass "); outn((t1 - t0) / 1000); out(" ms");
    return 0;
}

/* --ui-find hex: where in the camera UI's own data (its [heap] and anonymous writable memory, pages in
 * RAM only) a byte string (1..16 bytes, in hex) is; prints each hit's virtual address and the 32 bytes around
 * it. Read only. Hits that cross a page edge are missed. */
static int uifind(const char *h) {
    u8 pat[16]; int n = 0;
    for (const char *p = h; *p && p[1]; p += 2) {
        if (n >= 16 || hexv(p[0]) < 0 || hexv(p[1]) < 0) { out("error usage"); return 1; }
        pat[n++] = (u8)(hexv(p[0]) << 4 | hexv(p[1]));
    }
    if (!n) { out("error usage"); return 1; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 2; }
    int pid = pids[0], hits = 0;
    heaponly = 1; readmaps(pid); heaponly = 0;
    for (int k = 0; k < nmaps && hits < 64; k++)
        for (u32 va = mstart[k]; va < mend[k] && hits < 64; va += 4096) {
            u32 pa; if (v2p(pid, va, &pa) <= 0) continue;
            if (pread_(pa, spage + 32, 4096) < 0) continue;
            for (int j = 32; j + n <= 32 + 4096 && hits < 64; j++) {
                if (!same(spage + j, pat, n)) continue;
                hits++;
                sayx(va + (u32)(j - 32)); say(":");
                int a = j - 16 < 32 ? 32 : j - 16, b = j + 16 > 32 + 4096 ? 32 + 4096 : j + 16;
                for (int i = a; i < b; i++) { say(i == j ? " [" : " "); char c[3] = {"0123456789abcdef"[spage[i] >> 4], "0123456789abcdef"[spage[i] & 15], 0}; say(c); }
                say("\n");
            }
        }
    out("hits "); outn((u32)hits);
    return 0;
}

/* --mem-find hex start len: where in physical RAM (start, len in hex, whole pages) a byte string (1..16
 * bytes) is; prints each hit's address and the 32 bytes around it (at most 64 hits). Read only. */
static int memfind(const char *h, const char *s0, const char *l0) {
    u8 pat[16]; int n = 0; u32 st = 0, ln = 0;
    for (const char *p = h; *p && p[1]; p += 2) {
        if (n >= 16 || hexv(p[0]) < 0 || hexv(p[1]) < 0) { out("error usage"); return 1; }
        pat[n++] = (u8)(hexv(p[0]) << 4 | hexv(p[1]));
    }
    for (const char *p = s0; *p; p++) { if (hexv(*p) < 0) { out("error usage"); return 1; } st = st << 4 | (u32)hexv(*p); }
    for (const char *p = l0; *p; p++) { if (hexv(*p) < 0) { out("error usage"); return 1; } ln = ln << 4 | (u32)hexv(*p); }
    if (!n || !ln || (st | ln) & 0xfff) { out("error usage"); return 1; }
    if (st - RAM_LO >= RAM_SIZE || RAM_SIZE - (st - RAM_LO) < ln) { out("error not in RAM"); return 2; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    int hits = 0;
    for (u32 a = st; a - st < ln && hits < 64; a += 4096) {
        if (pread_(a, spage + 32, 4096) < 0) { out("error read"); return 2; }
        for (int j = 32; j + n <= 32 + 4096 && hits < 64; j++) {
            if (!same(spage + j, pat, n)) continue;
            hits++;
            sayx(a + (u32)(j - 32)); say(":");
            int x = j - 16 < 32 ? 32 : j - 16, y = j + 16 > 32 + 4096 ? 32 + 4096 : j + 16;
            for (int i = x; i < y; i++) { say(i == j ? " [" : " "); char c[3] = {"0123456789abcdef"[spage[i] >> 4], "0123456789abcdef"[spage[i] & 15], 0}; say(c); }
            say("\n");
        }
    }
    out("hits "); outn((u32)hits);
    return 0;
}

/* the page with the registers S (address) .. N of them (L), as --reg-read says: 0 = refused, said why, *err to return */
static const volatile u32 *regmap(const char *s, const char *l, u32 *ap, u32 *np, int *err) {
    u32 a = 0, n = 0;
    *err = 1;
    for (const char *p = s; *p; p++) { int v = hexv(*p); if (v < 0) { out("error usage"); return 0; } a = a << 4 | (u32)v; }
    for (const char *p = l; *p; p++) { int v = hexv(*p); if (v < 0) { out("error usage"); return 0; } n = n << 4 | (u32)v; }
    if (!*s || !*l || !n || a & 3 || n > 1024) { out("error usage"); return 0; }
    if (a < 0xf0000000u || (a & 0xfffu) + n * 4 > 0x1000u) { out("error not in one page of I/O space"); *err = 2; return 0; }
    *err = 2;
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) { out("error open /dev/mem"); return 0; }
    long m = sc6(SYS_MMAP2, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, f, (long)(a >> 12));
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((unsigned long)m >= 0xfffff000ul) { out("error mmap"); return 0; }
    *ap = a; *np = n;
    return (const volatile u32 *)(m + (a & 0xfffu));
}
static void regunmap(const volatile u32 *r) { sc(SYS_MUNMAP, (long)r & ~0xfffl, 0x1000, 0, 0, 0); }

/* --reg-read addr n: n 32-bit hardware registers from addr on (hex both; for the display hardware's peaking and
 * zebra registers at 0xf3445100 / 0xf3446100, set by av-cam). Read only: /dev/mem opened read only, one page mapped
 * uncached (O_SYNC) and read, and only I/O space (0xf0000000 and up, never RAM) within that one page. /dev/mem's
 * read() refuses addresses above RAM ("Bad address"), hence the mapping. Prints "addr value" per register. */
static int regread(const char *s, const char *l) {
    u32 a, n;
    int e;
    const volatile u32 *r = regmap(s, l, &a, &n, &e);
    if (!r) return e;
    for (u32 i = 0; i < n; i++) { u32 v = r[i]; sayx(a + i * 4); say(" "); sayx(v); say("\n"); }
    regunmap(r);
    return 0;
}

/* --adc-read [unit [channel]]: the SoC's ADC results (decimal both; no unit = units 0 and 1, no channel = all 12).
 * Kernel arch/arm/mach-cxd90014/adc.c: unit base 0xf2406000 + 0x1000 * unit, mode at +8 (0 = off), result of
 * channel c at +0x14 + 4 * c, 10 bits. The units convert continuously, so reading a result is all it takes. Read
 * only, like --reg-read: one page mapped uncached per unit, 16-bit reads. Prints "unit channel value" per channel,
 * or "unit off" for a unit that isn't running. Known lines: unit 0 ch3 AS_TEMPERATURE, ch8 AD_JACK_IN (Multi
 * terminal; Loader3 boots into adjust mode at 309..437); unit 1 ch2/ch3 mode dial, ch9 CHARGE_MOTOR_TEMP, ch11
 * IMAGER_TEMP1. */
#define ADC_UNITS 3
#define ADC_CHANNELS 12
static int adcread(int argc, char **argv) {
    u32 u0 = 0, u1 = 1, c0 = 0, c1 = ADC_CHANNELS - 1;
    if (argc >= 3) { if (!dec(argv[2], &u0) || u0 >= ADC_UNITS) { out("error usage"); return 1; } u1 = u0; }
    if (argc >= 4) { if (!dec(argv[3], &c0) || c0 >= ADC_CHANNELS) { out("error usage"); return 1; } c1 = c0; }
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) { out("error open /dev/mem"); return 2; }
    for (u32 u = u0; u <= u1; u++) {
        long m = sc6(SYS_MMAP2, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, f, (long)((0xf2406000u + 0x1000u * u) >> 12));
        if ((unsigned long)m >= 0xfffff000ul) { sc(SYS_CLOSE, f, 0, 0, 0, 0); out("error mmap"); return 2; }
        const volatile u16 *r = (const volatile u16 *)m;
        if (!r[8 / 2]) { sayn(u); say(" off\n"); }
        else for (u32 c = c0; c <= c1; c++) { sayn(u); say(" "); sayn(c); say(" "); sayn(r[(0x14 + 4 * c) / 2] & 0x3ffu); say("\n"); }
        sc(SYS_MUNMAP, m, 0x1000, 0, 0, 0);
    }
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    return 0;
}

static u32 waitnext(u32 t0, u32 next) {              /* until next us after t0; returns the time (us after t0) */
    u32 t;
    while ((t = usnow() - t0) < next) {
        if (next - t > 20000u) { long ts[2] = {0, (long)(next - t - 20000u) * 1000L}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
        else sc(158 /* sched_yield */, 0, 0, 0, 0, 0);
    }
    return t;
}

/* --adc-log path unit channel seconds [ms]: one ADC channel (as --adc-read; all decimal) every ms (default 5) for
 * seconds (at most 600), to path (/android/dev is RAM), one "us value" line a sample, us since the start ("off"
 * instead of a value while the unit isn't running). At the end, on stdout: how often each value was seen, lowest
 * first ("value count"). Read only.
 * Made for the EVF panel's temperature (unit 1 ch10, EVF_TEMP): with the EVF on, av-cam should have the panel put
 * out a reference for ~4 frames and then the temperature, once a second, ~1 mV/K apart (static analysis).
 * The kernel's sleeps are in 10 ms ticks (no high resolution timers), so the last 20 ms of every wait is polled:
 * under 20 ms a sample one core is busy all along. */
static u32 adcseen[1024];
static int adclog(int argc, char **argv) {
    u32 u, c, s, ms = 5;
    if (!dec(argv[3], &u) || u >= ADC_UNITS || !dec(argv[4], &c) || c >= ADC_CHANNELS || !dec(argv[5], &s) || !s || s > 600 ||
        (argc == 7 && (!dec(argv[6], &ms) || !ms || ms > 1000))) { out("error usage"); return 1; }
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) { out("error open /dev/mem"); return 2; }
    long m = sc6(SYS_MMAP2, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, f, (long)((0xf2406000u + 0x1000u * u) >> 12));
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((unsigned long)m >= 0xfffff000ul) { out("error mmap"); return 2; }
    const volatile u16 *r = (const volatile u16 *)m;
    int o = sc(SYS_OPEN, (long)argv[2], 01 | 0100 | 01000, 0644, 0, 0);
    if (o < 0) { sc(SYS_MUNMAP, m, 0x1000, 0, 0, 0); out("error open output"); return 2; }
    char b[4096], d[12];
    int k = 0, bad = 0;
    u32 t0 = usnow(), n = 0, off = 0, prev = 0, gap = 0, end = s * 1000000u, step = ms * 1000u;
    for (u32 next = 0; next < end && !bad; next += step) {
        u32 t = waitnext(t0, next);
        int on = r[8 / 2] != 0;
        u32 v = r[(0x14 + 4 * c) / 2] & 0x3ffu;
        if (n && t - prev > gap) gap = t - prev;
        prev = t; n++;
        if (on) adcseen[v]++; else off++;
        for (const char *p = dstr(t, d); *p; p++) b[k++] = *p;
        b[k++] = ' ';
        for (const char *p = on ? dstr(v, d) : "off"; *p; p++) b[k++] = *p;
        b[k++] = '\n';
        if (k > (int)sizeof b - 32) { bad = sc(SYS_WRITE, o, (long)b, k, 0, 0) != k; k = 0; }
        while (next + step <= t) next += step;          /* held up: no burst of samples to catch up */
    }
    if (k && !bad) bad = sc(SYS_WRITE, o, (long)b, k, 0, 0) != k;
    sc(SYS_CLOSE, o, 0, 0, 0, 0);
    sc(SYS_MUNMAP, m, 0x1000, 0, 0, 0);
    if (bad) { out("error write"); return 2; }
    for (u32 v = 0; v < 1024; v++) if (adcseen[v]) { sayn(v); say(" "); sayn(adcseen[v]); say("\n"); }
    if (off) { say("off "); sayn(off); say("\n"); }
    out("logged "); outn(n); out(" samples to "); out(argv[2]); out(", longest gap "); outn(gap); out(" us");
    return 0;
}

/* --reg-log path addr n seconds [ms]: n hardware registers from addr on (hex both, limits as --reg-read), looked at
 * every ms (default 5) for seconds (at most 600; decimal), to path (/android/dev is RAM): "us addr value" for each
 * at the start and then for every change, us since the start (the clock stands still in a suspend). Changes that
 * come and go between two looks are missed: see the longest gap, on stdout at the end. Read only; the waiting is
 * --adc-log's (under 20 ms one core is busy all along).
 * Made for the shown OSD buffer (f3441320 1): does Android flip it while the shutdown screen is up? */
static int reglog(int argc, char **argv) {
    static u32 was[1024];
    u32 a, n, s, ms = 5;
    int e;
    if (!dec(argv[5], &s) || !s || s > 600 || (argc == 7 && (!dec(argv[6], &ms) || !ms || ms > 1000))) { out("error usage"); return 1; }
    const volatile u32 *r = regmap(argv[3], argv[4], &a, &n, &e);
    if (!r) return e;
    int o = sc(SYS_OPEN, (long)argv[2], 01 | 0100 | 01000, 0644, 0, 0);
    if (o < 0) { regunmap(r); out("error open output"); return 2; }
    char b[4096], d[12];
    int bad = 0;
    u32 t0 = usnow(), looks = 0, changes = 0, prev = 0, gap = 0, end = s * 1000000u, step = ms * 1000u;
    for (u32 next = 0; next < end && !bad; next += step) {
        u32 t = waitnext(t0, next);
        int k = 0;
        if (looks && t - prev > gap) gap = t - prev;
        prev = t;
        for (u32 i = 0; i < n && !bad; i++) {
            u32 v = r[i];
            if (looks && v == was[i]) continue;
            if (looks) changes++;
            was[i] = v;
            for (const char *p = dstr(t, d); *p; p++) b[k++] = *p;
            b[k++] = ' ';
            for (const char *p = xstr(a + i * 4, d); *p; p++) b[k++] = *p;
            b[k++] = ' ';
            for (const char *p = xstr(v, d); *p; p++) b[k++] = *p;
            b[k++] = '\n';
            if (k > (int)sizeof b - 32) { bad = sc(SYS_WRITE, o, (long)b, k, 0, 0) != k; k = 0; }
        }
        if (k && !bad) bad = sc(SYS_WRITE, o, (long)b, k, 0, 0) != k;   /* (at once: nothing lost if it is stopped) */
        looks++;
        while (next + step <= t) next += step;          /* held up: no burst of looks to catch up */
    }
    sc(SYS_CLOSE, o, 0, 0, 0, 0);
    regunmap(r);
    if (bad) { out("error write"); return 2; }
    out("logged "); outn(changes); out(" changes in "); outn(looks); out(" looks to "); out(argv[2]);
    out(", longest gap "); outn(gap); out(" us");
    return 0;
}

/* --off-watch path seconds: a log of what changes around a switch-off (which suspends the camera to RAM, so the
 * log in /android/dev survives it), for the shutdown screen. Every 20 ms: both OSD buffers (every 8th row: a hash and
 * how many pixels aren't fully transparent), whether the live view runs, the UI's process state, the GPIO and
 * indicator (LEDs) lines of /proc/udm, and the display registers below ("R" lines). One line per change: ms since start (CLOCK_BOOTTIME, which counts through a
 * suspend), ms spent suspended so far, then the values; GPIO/LED lines that changed follow it. Read only. */
#define OWROWS 8
/* display registers (av-cam's display output, "VPH": the pages its code refers to most): read uncached; those that
 * change by themselves in the first 3 s count as noisy and are left out; read only until 1 s after the switch-off
 * (OSD blank, live view stopped), in case the display's clocks are stopped after that */
static const u32 owrp[] = {0xf3400000u, 0xf3440000u, 0xf3441000u, 0xf3445000u, 0xf3446000u};   /* 0xf3400000 first: the
                                                  display path's clock enables (0x15 -> 0 at the switch-off) */
#define OWNR (sizeof owrp / sizeof owrp[0])
static u32 owrv[OWNR][1024];
static u8 ownoisy[OWNR][1024];
static char owg[2][4096];
static char owi[2][1024];
static int owlog = -1;
static int owlines;
static void owsay(const char *s) { int n = 0; while (s[n]) n++; if (owlog >= 0) sc(SYS_WRITE, owlog, (long)s, n, 0, 0); }
static void owsayn(u32 v) { char b[12]; owsay(dstr(v, b)); }
static void owsayx(u32 v) { char b[9]; owsay(xstr(v, b)); }
static int rdfile(const char *path, char *b, int max) {
    int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0), n = 0, r;
    if (f < 0) { b[0] = 0; return -1; }
    while (n < max - 1 && (r = sc(SYS_READ, f, (long)(b + n), max - 1 - n, 0, 0)) > 0) n += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    b[n] = 0; return n;
}
/* the lines of b that differ from the same line of a (indicator: skips the clock line "now SYSCNT") */
static void owdiff(const char *tag, const char *a, const char *b) {
    while (*b) {
        const char *ea = a, *eb = b;
        while (*ea && *ea != '\n') ea++;
        while (*eb && *eb != '\n') eb++;
        int d = (ea - a) != (eb - b);
        for (const char *p = a, *q = b; !d && q < eb; p++, q++) if (*p != *q) d = 1;
        if (d && !(eb - b > 3 && b[0] == 'n' && b[1] == 'o' && b[2] == 'w')) {
            owsay("    "); owsay(tag); owsay(" "); sc(SYS_WRITE, owlog, (long)b, eb - b, 0, 0); owsay("\n");
        }
        a = *ea ? ea + 1 : ea; b = *eb ? eb + 1 : eb;
    }
}
static int offwatch(const char *path, const char *s) {
    u32 secs_ = 0;
    if (!dec(s, &secs_) || !secs_ || secs_ > 3600) { out("error usage"); return 1; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    int pid = pids[0];
    nstreams = 0; wantstream = 1; int r = readmaps(pid); wantstream = 0;
    if (r < 0) { out("error maps"); return 2; }
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) { out("error "); outn((u32)nb); out(" OSD buffers"); return 2; }
    for (int k = 0; k < 2; k++)
        if ((buf[k] & 4095) || (u32)(buf[k] - RAM_LO) >= RAM_SIZE || RAM_SIZE - (buf[k] - RAM_LO) < OSDLEN) { out("error OSD buffer not in RAM"); return 2; }
    if ((u32)(LVA - RAM_LO) >= RAM_SIZE || RAM_SIZE - (LVB - RAM_LO) < LVLEN) { out("error live view not in RAM"); return 2; }
    owlog = sc(SYS_OPEN, (long)path, 01 | 0100 | 01000, 0644, 0, 0);
    if (owlog < 0) { out("error open output"); return 2; }
    char stp[32]; procpath(stp, pid, "stat");
    char st[512];
    int bt = msclock(7) != 0 || msclock(1) == 0 ? 7 : 1;         /* CLOCK_BOOTTIME if the kernel has it */
    u32 b0 = msclock(bt), m0 = msclock(1), lvw[2] = {0, 0}, lvt = 0, last[8], cur = 0, pr = 0;
    for (int i = 0; i < 8; i++) last[i] = 0xffffffffu;
    owsay("# off-watch: OSD "); owsayx(buf[0]); owsay(" "); owsayx(buf[1]); owsay(", UI pid "); owsayn((u32)pid);
    const volatile u32 *rg[OWNR];
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (rf < 0) { owsay("error open /dev/mem for registers\n"); sc(SYS_CLOSE, owlog, 0, 0, 0, 0); out("error registers"); return 2; }
    for (u32 k = 0; k < OWNR; k++) {
        long m = sc6(SYS_MMAP2, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, rf, (long)(owrp[k] >> 12));
        if ((unsigned long)m >= 0xfffff000ul) { owsay("error mmap registers\n"); sc(SYS_CLOSE, owlog, 0, 0, 0, 0); out("error registers"); return 2; }
        rg[k] = (const volatile u32 *)m;
        for (u32 i = 0; i < 1024; i++) { owrv[k][i] = rg[k][i]; ownoisy[k][i] = 0; }
    }
    sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    int regs = 1, armed = 0; u32 offat = 0, learned = 0;
    owsay(bt == 7 ? ", boottime\n# ms slept | OSD A hash shown | OSD B hash shown | lv | UI state cpu\n" : ", NO boottime (monotonic only)\n");
    for (;;) {
        u32 now = msclock(bt), mono = msclock(1), v[8];
        if (now - b0 > secs_ * 1000u || owlines > 3000) break;
        for (int k = 0; k < 2; k++) {
            u32 h = 2166136261u, shown = 0;
            for (int y = 0; y < OSDH; y += OWROWS) {
                if (pread_(buf[k] + y * OSDW * 2, rowa, OSDW * 2) < 0) { owsay("error read OSD\n"); goto done; }
                for (int x = 0; x < OSDW * 2; x += 2) { u32 p = rowa[x] | rowa[x + 1] << 8; h = (h ^ p) * 16777619u; if (p & 15) shown++; }
            }
            v[2 * k] = h; v[2 * k + 1] = shown;
        }
        int lvmoved = 0;
        for (int k = 0; k < 2; k++) { u8 w[4]; if (pread_((k ? LVB : LVA) + LVLEN / 2, w, 4) == 0 && rd32(w) != lvw[k]) { lvw[k] = rd32(w); lvmoved = 1; } }
        if (lvmoved) lvt = now;
        v[4] = now - lvt < 300;                                  /* the live view ran in the last 300 ms */
        int n = rdfile(stp, st, sizeof st);
        char state = '?'; u32 ticks = 0;
        if (n > 0) {                                             /* "pid (comm) S ... field 14 utime 15 stime" */
            const char *p = st; while (*p && *p != ')') p++;
            if (*p) { p += 2; state = *p; int f = 3;
                while (*p && f < 14) { if (*p == ' ') f++; p++; }
                u32 a = 0, b = 0; while (*p >= '0' && *p <= '9') a = a * 10 + (u32)(*p++ - '0');
                if (*p == ' ') p++; while (*p >= '0' && *p <= '9') b = b * 10 + (u32)(*p++ - '0');
                ticks = a + b; }
        }
        int rch = 0;
        if (v[4]) armed = 1;
        if (armed && !offat && !v[4] && (!v[1] || !v[3])) offat = now ? now : 1;
        if (regs && offat && now - offat > 1000) { regs = 0; owsay("# registers: no more reads (1 s after the switch-off)\n"); }
        if (regs) {
            int learn = now - b0 < 3000;
            if (!learn && !learned) { learned = 1; u32 nn = 0; for (u32 k = 0; k < OWNR; k++) for (u32 i = 0; i < 1024; i++) nn += ownoisy[k][i];
                owsay("# registers: "); owsayn(nn); owsay(" noisy ones left out; watching the rest\n"); }
            for (u32 k = 0; k < OWNR; k++) for (u32 i = 0; i < 1024; i++) {
                u32 x = rg[k][i];
                if (x == owrv[k][i]) continue;
                if (learn) ownoisy[k][i] = 1;
                else if (!ownoisy[k][i]) {
                    if (!rch) { owsay("    R at "); owsayn(now - b0); owsay(":\n"); }
                    rch = 1; owsay("    R "); owsayx(owrp[k] + i * 4); owsay(" "); owsayx(owrv[k][i]); owsay(" > "); owsayx(x); owsay("\n");
                }
                owrv[k][i] = x;
            }
        }
        v[5] = (u32)state; v[6] = (int)((now - b0) - (mono - m0)) < 50 ? 0 : (now - b0) - (mono - m0);   /* ms suspended (the clocks differ by a ms) */
        rdfile("/proc/udm/gpio", owg[cur], sizeof owg[0]);
        rdfile("/proc/udm/indctr", owi[cur], sizeof owi[0]);
        int ch = 0;
        for (int i = 0; i < 6; i++) if (v[i] != last[i]) ch = 1;   /* not the cpu ticks */
        if (v[6] != last[6]) ch = 1;
        int gch = 0, ich = 0;
        if (owlines) {
            for (int i = 0; owg[cur][i] || owg[!cur][i]; i++) if (owg[cur][i] != owg[!cur][i]) { gch = 1; break; }
            const char *a = owi[cur], *b = owi[!cur];            /* the indicator file, without its clock line */
            for (;;) {
                while (*a == 'n' && a[1] == 'o' && a[2] == 'w') { while (*a && *a != '\n') a++; if (*a) a++; }
                while (*b == 'n' && b[1] == 'o' && b[2] == 'w') { while (*b && *b != '\n') b++; if (*b) b++; }
                if (*a != *b) { ich = 1; break; }
                if (!*a) break;
                a++; b++;
            }
        }
        if (ch || gch || ich || !owlines) {
            owsayn(now - b0); owsay(" "); owsayn(v[6]);
            owsay(" | "); owsayx(v[0]); owsay(" "); owsayn(v[1]); owsay(" | "); owsayx(v[2]); owsay(" "); owsayn(v[3]);
            owsay(" | "); owsay(v[4] ? "lv" : "--"); owsay(" | "); char sc_[2] = {state, 0}; owsay(sc_); owsay(" "); owsayn(ticks - pr);
            owsay("\n");
            if (!owlines) { owsay("    gpio at start:\n"); owdiff("G", "", owg[cur]); owsay("    indctr at start:\n"); owdiff("I", "", owi[cur]); }
            else { if (gch) owdiff("G", owg[!cur], owg[cur]); if (ich) owdiff("I", owi[!cur], owi[cur]); }
            owlines++; pr = ticks;
            for (int i = 0; i < 7; i++) last[i] = v[i];
        }
        cur = !cur;
        long ts[2] = {0, 20000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
done:
    for (u32 k = 0; k < OWNR; k++) sc(SYS_MUNMAP, (long)rg[k], 0x1000, 0, 0, 0);
    owsay("# end\n");
    sc(SYS_CLOSE, owlog, 0, 0, 0, 0);
    out("logged "); outn((u32)owlines); out(" lines to "); out(path);
    return 0;
}

/* --off-timing path seconds: the order of things at a switch-off, to ~1 ms, for the shutdown screen: does the display
 * change before or after the UI logs "setCautionOffFactor() OffFactor : ..." (libObj's M_ROOT power-off action)?
 * Polls without sleeping (one core busy, `seconds` long): the display registers of --off-watch (noisy ones learned in
 * the first 3 s), one row of each OSD buffer (how many pixels aren't fully transparent), and Sony's print buffer
 * (new lines from M_ROOT, INPUTSERVICE, M_POWER and ObjDisplay, with their own kernel timestamps). Times are
 * CLOCK_MONOTONIC in us, absolute, so they compare with the print buffer's [seconds.us] stamps (also logged: how
 * late we saw a line). Registers are read only until 1.2 s after the power-off line. Read only. */
static u8 otpb[2][0x8000];
static u32 otus(void) { long ts[2] = {0, 0}; sc(SYS_CLOCK_GETTIME, 1, (long)ts, 0, 0, 0); return (u32)ts[0] * 1000000u + (u32)ts[1] / 1000u; }
static void otsayt(u32 us) { owsayn(us / 1000000u); owsay("."); char b[7]; u32 f = us % 1000000u; for (int i = 5; i >= 0; i--) { b[i] = '0' + f % 10; f /= 10; } b[6] = 0; owsay(b); }
static int othas(const char *p, const char *e, const char *k) {
    for (; p < e; p++) { int i = 0; while (k[i] && p + i < e && p[i] == k[i]) i++; if (!k[i]) return 1; }
    return 0;
}
static int offtiming(const char *path, const char *s) {
    u32 secs_ = 0;
    if (!dec(s, &secs_) || !secs_ || secs_ > 120) { out("error usage"); return 1; }
    char ul[2048]; u32 pba = 0, pbn = 0;
    rdfile("/proc/osal/ulogio", ul, sizeof ul);
    for (char *p = ul; *p; p++) {
        u32 *t = 0;
        if (othas(p, p + 20, "Print Buffer Address")) t = &pba; else if (othas(p, p + 17, "Print Buffer Size")) t = &pbn;
        if (!t) continue;
        while (*p && *p != ':') p++;
        if (*p) p++;
        while (*p == ' ' || *p == '\t') p++;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
        u32 v = 0; for (;; p++) { int d = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : *p >= 'A' && *p <= 'F' ? *p - 'A' + 10 : -1; if (d < 0) break; v = v << 4 | (u32)d; }
        *t = v;
    }
    if (!pba || pbn != sizeof otpb[0]) { out("error print buffer not found in /proc/osal/ulogio"); return 2; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);               /* cached: the OSD and the print buffer */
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
    const volatile u32 *rg[OWNR];
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (rf < 0) { out("error open /dev/mem for registers"); return 2; }
    for (u32 k = 0; k < OWNR; k++) {
        long m = sc6(SYS_MMAP2, 0, 0x1000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, rf, (long)(owrp[k] >> 12));
        if ((unsigned long)m >= 0xfffff000ul) { sc(SYS_CLOSE, rf, 0, 0, 0, 0); out("error mmap registers"); return 2; }
        rg[k] = (const volatile u32 *)m;
        for (u32 i = 0; i < 1024; i++) { owrv[k][i] = rg[k][i]; ownoisy[k][i] = 0; }
    }
    sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    if (pread_(pba, otpb[0], sizeof otpb[0]) < 0) { out("error read print buffer"); return 2; }
    owlog = sc(SYS_OPEN, (long)path, 01 | 0100 | 01000, 0644, 0, 0);
    if (owlog < 0) { out("error open output"); return 2; }
    u32 t0 = otus(), b0 = msclock(7), cur = 0, last[2] = {0xffffffffu, 0xffffffffu}, rounds = 0, prev = t0, maxgap = 0, offat = 0;
    int regs = 1, learned = 0, lines = 0;
    owsay("# off-timing: monotonic us; print buffer "); owsayx(pba); owsay(", OSD "); owsayx(buf[0]); owsay(" "); owsayx(buf[1]);
    owsay("\n# start "); otsayt(t0); owsay("\n");
    for (;;) {
        u32 t = otus();
        if (msclock(7) - b0 > secs_ * 1000u || lines > 2000) break;
        if (t - prev > maxgap && t - prev < 1000000u) maxgap = t - prev;
        if (t - prev >= 50000u) { owsay("gap "); otsayt(prev); owsay(" .. "); otsayt(t); owsay("\n"); lines++; }
        prev = t; rounds++;
        /* registers */
        if (regs && offat && t - offat > 1200000u) { regs = 0; owsay("# registers: no more reads (1.2 s after the power-off line)\n"); }
        if (regs) {
            int learn = t - t0 < 3000000u;
            if (!learn && !learned) { learned = 1; u32 nn = 0; for (u32 k = 0; k < OWNR; k++) for (u32 i = 0; i < 1024; i++) nn += ownoisy[k][i];
                owsay("# registers: "); owsayn(nn); owsay(" noisy ones left out; switch off now\n"); }
            for (u32 k = 0; k < OWNR; k++) for (u32 i = 0; i < 1024; i++) {
                u32 x = rg[k][i];
                if (x == owrv[k][i]) continue;
                if (learn) ownoisy[k][i] = 1;
                else if (!ownoisy[k][i]) { otsayt(t); owsay(" R "); owsayx(owrp[k] + i * 4); owsay(" "); owsayx(owrv[k][i]); owsay(" > "); owsayx(x); owsay("\n"); lines++; }
                owrv[k][i] = x;
            }
        }
        /* OSD: rows 20 and 240 of both buffers */
        for (int k = 0; k < 2; k++) {
            u32 n = 0;
            for (int y = 20; y <= 240; y += 220) {
                if (pread_(buf[k] + y * OSDW * 2, rowa, OSDW * 2) < 0) { owsay("error read OSD\n"); goto done; }
                for (int x = 0; x < OSDW * 2; x += 2) if (rowa[x] & 15) n++;
            }
            if (n != last[k]) { if (learned) { otsayt(t); owsay(k ? " OSD B " : " OSD A "); owsayn(n); owsay("\n"); lines++; } last[k] = n; }
        }
        /* print buffer: lines that changed since the last round, from the tags we care about */
        u8 *nb_ = otpb[!cur], *ob = otpb[cur];
        if (pread_(pba, nb_, sizeof otpb[0]) < 0) { owsay("error read print buffer\n"); goto done; }
        u32 lo = 0, hi = sizeof otpb[0];
        while (lo < hi && nb_[lo] == ob[lo]) lo++;
        if (lo < hi) {
            while (hi > lo && nb_[hi - 1] == ob[hi - 1]) hi--;
            while (lo > 0 && nb_[lo - 1] != '\n') lo--;
            while (hi < sizeof otpb[0] && nb_[hi] != '\n') hi++;
            const char *p = (const char *)nb_ + lo, *e = (const char *)nb_ + hi;
            while (p < e) {
                const char *q = p; while (q < e && *q != '\n') q++;
                if (othas(p, q, "[M_ROOT]") || othas(p, q, "[INPUTSERVICE]") || othas(p, q, "[M_POWER]") || othas(p, q, "[ObjDisplay]")) {
                    if (!offat && othas(p, q, "OffFactor : ") && !othas(p, q, "OFF_BY_NOTHING")) offat = t;
                    const char *a = p; while (a < q && *a != '[') a++;      /* skip the colour escape */
                    otsayt(t); owsay(" P "); sc(SYS_WRITE, owlog, (long)a, q - a, 0, 0); owsay("\n"); lines++;
                }
                p = q + 1;
            }
            cur = !cur;
        }
        sc(158 /* sched_yield */, 0, 0, 0, 0, 0);
    }
done:
    for (u32 k = 0; k < OWNR; k++) sc(SYS_MUNMAP, (long)rg[k], 0x1000, 0, 0, 0);
    owsay("# end: "); owsayn(rounds); owsay(" rounds, longest gap (not suspended) "); owsayn(maxgap); owsay(" us\n");
    sc(SYS_CLOSE, owlog, 0, 0, 0, 0);
    out("logged "); outn((u32)lines); out(" lines to "); out(path);
    return 0;
}

/* --osd-mark shown|hidden seconds: a test of the display register 0xf3441320, which holds the OSD buffer the
 * display shows. Paints a 48x48 magenta square in the middle of the shown (or the other) OSD buffer, through our own
 * mapping of /dev/stream, and after `seconds` puts the pixels back (only where our magenta still is). The UI flips
 * its two buffers when it redraws, so on a still screen the shown one stays shown. Prints the register before and
 * after. */
#define MARK 48
static u16 marksave[MARK * MARK];
static int osdmark(const char *which, const char *s) {
    u32 secs_ = 0, want = eq(which, "shown") ? 1 : eq(which, "hidden") ? 2 : 0;
    if (!want || !dec(s, &secs_) || !secs_ || secs_ > 60) { out("error usage"); return 1; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    nstreams = 0; wantstream = 1; int r = readmaps(pids[0]); wantstream = 0;
    if (r < 0) { out("error maps"); return 2; }
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) { out("error "); outn((u32)nb); out(" OSD buffers"); return 2; }
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (rf < 0) { out("error open /dev/mem"); return 2; }
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3441000u >> 12));
    sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    if ((unsigned long)rm >= 0xfffff000ul) { out("error mmap register"); return 2; }
    const volatile u32 *reg = (const volatile u32 *)(rm + 0x320);
    u32 on = *reg;
    int k = on == buf[0] ? 0 : on == buf[1] ? 1 : -1;
    if (k < 0) { out("error register "); outx(on); out(" is neither OSD buffer"); return 2; }
    if (want == 2) k = !k;
    for (int j = 0; j < 2; j++)
        if ((buf[j] & 4095) || (u32)(buf[j] - RAM_LO) >= RAM_SIZE || RAM_SIZE - (buf[j] - RAM_LO) < OSDLEN) { out("error OSD buffer not in RAM"); return 2; }
    int sf = sc(SYS_OPEN, (long)"/dev/stream", 2 | 0x101000 /* O_RDWR | O_SYNC */, 0, 0, 0);
    if (sf < 0) { out("error open /dev/stream"); return 2; }
    long m = sc6(SYS_MMAP2, 0, OSDLEN, 3, 1, sf, (long)(buf[k] >> 12));
    if ((unsigned long)m >= (unsigned long)-4095L) { out("error mmap"); return 2; }
    volatile u16 *o = (volatile u16 *)m;
    u32 x0 = (OSDW - MARK) / 2, y0 = (OSDH - MARK) / 2;
    const u16 mag = 0xf0ff;                                  /* RGBA4444: R 15, G 0, B 15, A 15 */
    for (u32 y = 0; y < MARK; y++) for (u32 x = 0; x < MARK; x++) { u32 i = (y0 + y) * OSDW + x0 + x; marksave[y * MARK + x] = o[i]; o[i] = mag; }
    long ts[2] = {(long)secs_, 0};
    sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    u32 after = *reg, kept = 0;
    for (u32 y = 0; y < MARK; y++) for (u32 x = 0; x < MARK; x++) { u32 i = (y0 + y) * OSDW + x0 + x; if (o[i] == mag) { o[i] = marksave[y * MARK + x]; kept++; } }
    sc(SYS_MUNMAP, m, OSDLEN, 0, 0, 0); sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0); sc(SYS_CLOSE, sf, 0, 0, 0, 0);
    out("marked "); out(want == 1 ? "shown" : "hidden"); out(" buffer "); outx(buf[k]); out(" (register before "); outx(on);
    out(", after "); outx(after); out("); "); outn(kept); out(" of "); outn(MARK * MARK); out(" mark pixels were still ours");
    return 0;
}

/* --toast-test seconds: a test for on-screen messages of our own (toasts) over Sony's UI. Paints a box into BOTH
 * OSD buffers at the same place: a rounded rectangle in grey at alpha 4/15 (~27 %) with a smaller one in white at
 * alpha 11/15 (~73 %) inside, standing in for the text. Each pixel is blended over what Sony has there (straight
 * alpha, "over"), so its icons still show through the grey. Then, every 20 ms for `seconds`, counts how many of
 * our pixels each buffer still holds (Sony's redraws paint over some) and which one is shown; prints a line
 * whenever that changes (ms since start, shown buffer A|B, kept in A, kept in B, of how many). At the end, puts
 * Sony's pixels back where ours still are. Writes only those pixels, through /dev/stream.
 * Found 2026-12-12: Sony repaints a whole buffer at every redraw (~0.6 s apart on a still live view), so the box
 * is gone at once. With "repaint": every ~1 ms, 16 of the box's pixels are looked at in both buffers; where
 * any isn't ours, the box goes in again (blended over Sony's new pixels); the hidden buffer too, so that it
 * is usually there before Sony flips to it. Prints each repaint (ms, which buffer, shown or hidden). */
#define TTW 240
#define TTH 60
#define TTN (TTW * TTH)
static u16 ttsave[2][TTN];
static u16 ttours[2][TTN];
static u32 ttt[1000];
static u32 ttk[1000][2];
static u8 tts[1000];
static u32 ttrt[2000];
static u32 ttrd[2000];
static u8 ttrb[2000];
/* "cached": Sony's pixels read for a repaint through a cached /dev/mem mapping (writes stay uncached); first this
 * is read through, to push out cache lines left from an earlier read (else the cache would answer with Sony's
 * pixels of 0.6 s ago). Its size: well over the caches (Cortex-A5 L1 32 KB, and any L2). */
static u32 ttev[131072];
/* the fast way (after a slow-motion video, 2026-12-12: blending pixel by pixel took ~470 ms for 240 x 240, and
 * the box was seen filling in from the top after each of Sony's redraws, which flip 20-45 ms after drawing):
 * the box's own pixel per place worked out once (ttsrc: 0 outside the rounded corners, else 1 grey or 2 the inner
 * shape), and "src over Sony's pixel" as a table for each of the two (all 65536 RGBA4444 values). */
static u8 ttsrc[TTN];
static u16 tttab[2][65536];
/* the box into buffer row by row, two pixels per 32-bit access, only where it isn't ours: the pixels written */
static u32 ttpaint(volatile u16 *ob, const volatile u16 *rb, int j, int x0, int y0) {
    u32 w = 0;
    for (int y = 0; y < TTH; y++) {
        volatile u32 *row = (volatile u32 *)(ob + (u32)(y0 + y) * OSDW + (u32)x0);   /* x0 even: aligned */
        const volatile u32 *rrow = (const volatile u32 *)(rb + (u32)(y0 + y) * OSDW + (u32)x0);
        u32 q = (u32)y * TTW;
        for (int x = 0; x < TTW; x += 2, q += 2) {
            if (!ttsrc[q] && !ttsrc[q + 1]) continue;
            u32 v = rrow[x / 2], nv = v;
            u16 d0 = (u16)v, d1 = (u16)(v >> 16);
            if (ttsrc[q] && d0 != ttours[j][q]) { ttsave[j][q] = d0; ttours[j][q] = tttab[ttsrc[q] - 1][d0]; nv = (nv & 0xffff0000u) | ttours[j][q]; w++; }
            if (ttsrc[q + 1] && d1 != ttours[j][q + 1]) { ttsave[j][q + 1] = d1; ttours[j][q + 1] = tttab[ttsrc[q + 1] - 1][d1]; nv = (nv & 0xffffu) | (u32)ttours[j][q + 1] << 16; w++; }
            if (nv != v) row[x / 2] = nv;
        }
    }
    return w;
}
static int toasttest(const char *s, const char *mode) {
    u32 secs_ = 0;
    int cached = mode && eq(mode, "cached"), again = cached || (mode && eq(mode, "repaint"));
    if (!dec(s, &secs_) || !secs_ || secs_ > 60 || (mode && !again)) { out("error usage"); return 1; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    nstreams = 0; wantstream = 1; int r = readmaps(pids[0]); wantstream = 0;
    if (r < 0) { out("error maps"); return 2; }
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) { out("error "); outn((u32)nb); out(" OSD buffers"); return 2; }
    for (int j = 0; j < 2; j++)
        if ((buf[j] & 4095) || (u32)(buf[j] - RAM_LO) >= RAM_SIZE || RAM_SIZE - (buf[j] - RAM_LO) < OSDLEN) { out("error OSD buffer not in RAM"); return 2; }
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (rf < 0) { out("error open /dev/mem"); return 2; }
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3441000u >> 12));
    sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    if ((unsigned long)rm >= 0xfffff000ul) { out("error mmap register"); return 2; }
    const volatile u32 *reg = (const volatile u32 *)(rm + 0x320);
    u32 on = *reg;
    if (on != buf[0] && on != buf[1]) { out("error register "); outx(on); out(" is neither OSD buffer"); return 2; }
    int sf = sc(SYS_OPEN, (long)"/dev/stream", 2 | 0x101000 /* O_RDWR | O_SYNC */, 0, 0, 0);
    if (sf < 0) { out("error open /dev/stream"); return 2; }
    volatile u16 *o[2];
    for (int j = 0; j < 2; j++) {
        long m = sc6(SYS_MMAP2, 0, OSDLEN, 3, 1, sf, (long)(buf[j] >> 12));
        if ((unsigned long)m >= (unsigned long)-4095L) { out("error mmap"); return 2; }
        o[j] = (volatile u16 *)m;
    }
    const volatile u16 *rd[2] = {o[0], o[1]};
    if (cached) {
        int cf = sc(SYS_OPEN, (long)"/dev/mem", 0 /* O_RDONLY, cached */, 0, 0, 0);
        if (cf < 0) { out("error open /dev/mem"); return 2; }
        for (int j = 0; j < 2; j++) {
            long m = sc6(SYS_MMAP2, 0, OSDLEN, 1, 1, cf, (long)(buf[j] >> 12));
            if ((unsigned long)m >= (unsigned long)-4095L) { out("error mmap cached"); return 2; }
            rd[j] = (const volatile u16 *)m;
        }
        sc(SYS_CLOSE, cf, 0, 0, 0, 0);
    }
    u32 stale = 0;
    /* the box: centred, its top 64 rows down (below Sony's top row of icons); the inner shape 160 x 24 */
    const int x0 = (OSDW - TTW) / 2, y0 = 64, iw = 160, ih = 40, ix = (TTW - iw) / 2, iy = (TTH - ih) / 2;
    const u16 grey = 0x8884, white = 0xfffb;            /* R, G, B 8 (136) at alpha 4; 15 (255) at alpha 11 */
    u32 n = 0, tt0 = usnow();
    u16 inner = over4(white, grey);
    for (u32 d = 0; d < 65536; d++) { tttab[0][d] = over4(grey, (u16)d); tttab[1][d] = over4(inner, (u16)d); }
    for (int y = 0; y < TTH; y++) for (int x = 0; x < TTW; x++) {
        u32 q = (u32)(y * TTW + x);
        ttsrc[q] = !inround(x, y, TTW, TTH, 12) ? 0 : inround(x - ix, y - iy, iw, ih, 6) && x >= ix && x < ix + iw && y >= iy && y < iy + ih ? 2 : 1;
        if (ttsrc[q]) { n++; ttours[0][q] = ttours[1][q] = (u16)~o[0][(u32)(y0 + y) * OSDW + (u32)(x0 + x)]; }
    }
    for (u32 q = 0; q < TTN; q++) if (ttsrc[q]) ttours[1][q] = (u16)~o[1][(u32)(y0 + q / TTW) * OSDW + (u32)(x0 + q % TTW)];
    u32 prep = (usnow() - tt0) / 1000;
    for (int j = 0; j < 2; j++) ttpaint(o[j], o[j], j, x0, y0);
    /* repaint: every ~1 ms, until secs; damage looked for at every 12th row and column (400 places) */
    u32 t0 = usnow(), ne = 0, last[3] = {9, ~0u, ~0u}, nr = 0, rp[2] = {0, 0};
    while (again) {
        u32 t = (usnow() - t0) / 1000;
        if (t >= secs_ * 1000) break;
        u32 shown = *reg == buf[1];
        for (int j = 0; j < 2; j++) {
            int bad = 0;
            for (int y = 6; y < TTH && !bad; y += 12) for (int x = 6; x < TTW && !bad; x += 12) {
                u32 q = (u32)(y * TTW + x);
                bad = ttsrc[q] && o[j][(u32)(y0 + y) * OSDW + (u32)(x0 + x)] != ttours[j][q];
            }
            if (!bad) continue;
            u32 p0 = usnow();
            if (cached) { volatile u32 sum = 0; for (u32 e = 0; e < 131072; e += 8) sum += ttev[e]; }
            ttpaint(o[j], rd[j], j, x0, y0);
            rp[j]++;
            int bad2 = 0;                                       /* right after: all ours (uncached)? */
            for (int y = 6; y < TTH && !bad2; y += 12) for (int x = 6; x < TTW && !bad2; x += 12) {
                u32 q = (u32)(y * TTW + x);
                bad2 = ttsrc[q] && o[j][(u32)(y0 + y) * OSDW + (u32)(x0 + x)] != ttours[j][q];
            }
            stale += (u32)bad2;
            if (nr < 2000) { ttrt[nr] = t; ttrd[nr] = usnow() - p0; ttrb[nr] = (u8)(j | ((u32)j == shown) << 1); nr++; }
        }
        long ts[2] = {0, 1000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
    /* watch */
    for (;;) {
        u32 t = (usnow() - t0) / 1000;
        u32 k[2] = {0, 0};
        for (int y = 0; y < TTH; y++) for (int x = 0; x < TTW; x++) {
            if (!inround(x, y, TTW, TTH, 12)) continue;
            u32 i = (u32)(y0 + y) * OSDW + (u32)(x0 + x), q = (u32)(y * TTW + x);
            for (int j = 0; j < 2; j++) if (o[j][i] == ttours[j][q]) k[j]++;
        }
        u32 sh = *reg == buf[0] ? 0 : *reg == buf[1] ? 1 : 2;
        if ((sh != last[0] || k[0] != last[1] || k[1] != last[2]) && ne < 1000) {
            ttt[ne] = t; tts[ne] = (u8)sh; ttk[ne][0] = k[0]; ttk[ne][1] = k[1]; ne++;
            last[0] = sh; last[1] = k[0]; last[2] = k[1];
        }
        if (again || t >= secs_ * 1000) break;
        long ts[2] = {0, 20000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
    /* Sony's pixels back where ours still are */
    u32 back[2] = {0, 0};
    for (int y = 0; y < TTH; y++) for (int x = 0; x < TTW; x++) {
        if (!inround(x, y, TTW, TTH, 12)) continue;
        u32 i = (u32)(y0 + y) * OSDW + (u32)(x0 + x), q = (u32)(y * TTW + x);
        for (int j = 0; j < 2; j++) if (o[j][i] == ttours[j][q]) { o[j][i] = ttsave[j][q]; back[j]++; }
    }
    for (int j = 0; j < 2; j++) sc(SYS_MUNMAP, (long)o[j], OSDLEN, 0, 0, 0);
    sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0); sc(SYS_CLOSE, sf, 0, 0, 0, 0);
    say("# A "); sayx(buf[0]); say(", B "); sayx(buf[1]); say("; "); sayn(n); say(" box pixels; ms shown keptA keptB\n");
    for (u32 e = 0; e < ne; e++) {
        sayn(ttt[e]); say(" "); say(tts[e] == 0 ? "A" : tts[e] == 1 ? "B" : "?"); say(" "); sayn(ttk[e][0]); say(" "); sayn(ttk[e][1]); say("\n");
    }
    for (u32 e = 0; e < nr; e++) {
        say("repaint "); sayn(ttrt[e]); say(" "); say(ttrb[e] & 1 ? "B" : "A"); say(ttrb[e] & 2 ? " shown " : " hidden ");
        sayn(ttrd[e]); say(" us\n");
    }
    say("# tables "); sayn(prep); say(" ms\n");
    if (again) { out("repaints: A "); outn(rp[0]); out(", B "); outn(rp[1]); out(" (not all ours right after: "); outn(stale); out("); "); }
    if (cached) for (int j = 0; j < 2; j++) sc(SYS_MUNMAP, (long)rd[j], OSDLEN, 0, 0, 0);
    out("toast test: "); outn(n); out(" pixels per buffer; at the end Sony's put back in "); outn(back[0]); out(" (A) and ");
    outn(back[1]); out(" (B); "); outn(ne); out(" changes logged");
    return 0;
}

/* --gif-bench: test: how long each step of showing SDPIC's frames takes here (decode, scale, blend over a
 * half-transparent made-up OSD), in us per frame, averaged over every frame (twice round) */
static int gifbench(void) {
    if (!sdload() || !sd.gif) { out("error no GIF in " SDPIC); return 1; }
    for (u32 i = 0; i < OSDW * OSDH / 2; i++) sdf.snap[i] = 0x88868886u;
    u32 td = 0, tr = 0, tc = 0, n = 0, maxd = 0;
    for (int round = 0; round < 2; round++) {
        greset();
        for (u32 i = 0; i < sd.n; i++) {
            u32 a = usnow(); if (!gstep()) break;
            u32 b = usnow(); if (gif.direct) sd.cur = gif.cvw; else { grender(); sd.cur = gif.raw; }
            u32 c = usnow(); sdcompose();
            u32 d = usnow();
            td += b - a; tr += c - b; tc += d - c; n++; if (b - a > maxd) maxd = b - a;
        }
    }
    out("frames "); outn(n); out(" (of "); outn(gif.w); out("x"); outn(gif.h); out("): per frame decode "); outn(n ? td / n : 0);
    out(" us (max "); outn(maxd); out("), scale "); outn(n ? tr / n : 0); out(" us, blend "); outn(n ? tc / n : 0); out(" us");
    return 0;
}
/* --mem-bench: test: how fast 600 KB (an OSD buffer) can be copied, in us (best of 5) and MB/s: the shown OSD buffer
 * through an uncached mapping (as the OSD loop writes it) and a cached one, read into RAM and written back (the
 * same pixels: nothing changes on screen, unless Sony draws in those ~0.1 s), and RAM to RAM; each a word at a time
 * and in 32-byte bursts (ldm/stm, as memcpy) */
static void mbsay(const char *what, u32 us) {
    out(what); outn(us); out(" us ("); outn(us ? OSDLEN / us : 0); out(" MB/s)\n");
}
static u32 mbtime(void (*f)(volatile u32 *, const volatile u32 *, u32), volatile u32 *d, const volatile u32 *s) {
    u32 best = ~0u;
    for (int k = 0; k < 5; k++) { u32 a = usnow(); f(d, s, OSDLEN / 4); u32 t = usnow() - a; if (t < best) best = t; }
    return best;
}
static int membench(void) {
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    nstreams = 0; wantstream = 1; int r = readmaps(pids[0]); wantstream = 0;
    if (r < 0) { out("error maps"); return 2; }
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) { out("error OSD buffers"); return 2; }
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000, 0, 0, 0);
    long rm = rf < 0 ? -1 : sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3441000u >> 12));
    if ((unsigned long)rm >= 0xfffff000ul) { out("error register"); return 2; }
    u32 shown = *(const volatile u32 *)(rm + 0x320) == buf[1] ? buf[1] : buf[0];
    volatile u32 *m[2];
    for (int c = 0; c < 2; c++) {                     /* 0: uncached (O_SYNC, as the loop), 1: cached */
        int sf = sc(SYS_OPEN, (long)"/dev/stream", c ? 2 : 2 | 0x101000, 0, 0, 0);
        long mp = sf < 0 ? -1 : sc6(SYS_MMAP2, 0, OSDLEN, 3, 1, sf, (long)(shown >> 12));
        if ((unsigned long)mp >= (unsigned long)-4095L) { out("error mmap /dev/stream"); return 2; }
        m[c] = (volatile u32 *)mp;
    }
    out("OSD buffer "); outx(shown); out(", 600 KB:\n");
    mbsay("  uncached read, words   ", mbtime(cpw, gif.raw, m[0]));
    mbsay("  uncached read, bursts  ", mbtime(cpb, gif.raw, m[0]));
    mbsay("  uncached write, words  ", mbtime(cpw, m[0], gif.raw));      /* (gif.raw: what was read: the same pixels) */
    mbsay("  uncached write, bursts ", mbtime(cpb, m[0], gif.raw));
    mbsay("  cached read, words     ", mbtime(cpw, gif.raw, m[1]));
    mbsay("  cached read, bursts    ", mbtime(cpb, gif.raw, m[1]));
    mbsay("  RAM to RAM, words      ", mbtime(cpw, sdf.comp, gif.raw));
    mbsay("  RAM to RAM, bursts     ", mbtime(cpb, sdf.comp, gif.raw));
    return 0;
}
/* --osd-probe: for telling the clock's places apart (LCD, EVF, menu). For 1 s, read only: how often the live
 * view's buffer register (0xf3441220) and the OSD's (0xf3441320) change, with the shortest, longest and average
 * time between changes; then Sony's pixels in the shown OSD buffer at the menu check's places (y 436 and 476,
 * x 16..120 in steps of 8: the black bar above and below the clock's menu place). */
static int osdprobe(void) {
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) { out("error open /dev/mem"); return 2; }
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, f, (long)(0xf3441000u >> 12));
    if ((unsigned long)rm >= 0xfffff000ul) { out("error mmap"); return 2; }
    const volatile u32 *r[2] = {(const volatile u32 *)(rm + 0x220), (const volatile u32 *)(rm + 0x320)};
    u32 last[2] = {r[0][0], r[1][0]}, at[2] = {0, 0}, n[2] = {0, 0}, mn[2] = {~0u, ~0u}, mx[2] = {0, 0}, first[2] = {0, 0};
    u32 t0 = usnow(), t;
    while ((t = usnow() - t0) < 1000000) {
        for (int k = 0; k < 2; k++) {
            u32 v = r[k][0];
            if (v == last[k]) continue;
            last[k] = v;
            if (n[k]) { u32 d = t - at[k]; if (d < mn[k]) mn[k] = d; if (d > mx[k]) mx[k] = d; } else first[k] = t;
            at[k] = t; n[k]++;
        }
    }
    static const char *const nm[2] = {"live view 0x220", "OSD 0x320"};
    for (int k = 0; k < 2; k++) {
        say(nm[k]); say(": "); sayn(n[k]); say(" changes in 1 s");
        if (n[k] > 1) { say(", us between: min "); sayn(mn[k]); say(" max "); sayn(mx[k]); say(" avg "); sayn((at[k] - first[k]) / (n[k] - 1)); }
        say(", now "); sayx(last[k]); say("\n");
    }
    u32 osd = last[1];
    if ((osd & 4095) || (u32)(osd - RAM_LO) >= RAM_SIZE || RAM_SIZE - (osd - RAM_LO) < OSDLEN) { out("OSD register not in RAM"); return 2; }
    long m = sc6(SYS_MMAP2, 0, OSDLEN, 1, 1, f, (long)(osd >> 12));
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((unsigned long)m >= (unsigned long)-4095L) { out("error mmap OSD"); return 2; }
    const volatile u16 *o = (const volatile u16 *)m;
    for (int k = 0; k < 2; k++) {
        say(k ? "y 476:" : "y 436:");
        for (int x = 16; x < 16 + CKW; x += 8) { char b[6]; u16 v = o[(u32)(k ? 476 : 436) * OSDW + (u32)x];
            for (int i = 0; i < 4; i++) b[1 + i] = "0123456789abcdef"[v >> (12 - 4 * i) & 15]; b[0] = ' '; b[5] = 0; say(b); }
        say("\n");
    }
    sc(SYS_MUNMAP, m, OSDLEN, 0, 0, 0); sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0);
    out("osd probe done");
    return 0;
}

/* --osd-trace secs: how Sony redraws its OSD pair, for the toasts (see --toast-test). Paints --toast-test's box
 * into both OSD buffers, then for `secs` (at most 5) looks as fast as it can (~0.1 ms): at the display register
 * 0xf3441320 and its copy 0xf34413a0, and per buffer at how many of the box's 64 rows are no longer ours (two
 * pixels per row). Prints a line at every change: us since start, the two registers as A|B|?, rows lost in A, in
 * B. A buffer whose box is all gone and then left alone for 100 ms gets the box again (a line "rearm A|B"), so
 * every redraw is seen. At the end, Sony's pixels back where ours still are. */
#define OTMAX 6000
static u32 otu[OTMAX];
static u8 otr[OTMAX];
static u8 otl[OTMAX][2];
static int osdtrace(const char *s) {
    u32 secs_ = 0;
    if (!dec(s, &secs_) || !secs_ || secs_ > 5) { out("error usage"); return 1; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    findprocs(0);
    if (!npids) { out("noui"); return 1; }
    nstreams = 0; wantstream = 1; int r = readmaps(pids[0]); wantstream = 0;
    if (r < 0) { out("error maps"); return 2; }
    u32 buf[2]; int nb = 0;
    for (int k = 0; k < nstreams; k++) if (streamlen[k] == OSDLEN && nb < 3) { if (nb < 2) buf[nb] = streampa[k]; nb++; }
    if (nb != 2) { out("error "); outn((u32)nb); out(" OSD buffers"); return 2; }
    for (int j = 0; j < 2; j++)
        if ((buf[j] & 4095) || (u32)(buf[j] - RAM_LO) >= RAM_SIZE || RAM_SIZE - (buf[j] - RAM_LO) < OSDLEN) { out("error OSD buffer not in RAM"); return 2; }
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (rf < 0) { out("error open /dev/mem"); return 2; }
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3441000u >> 12));
    sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    if ((unsigned long)rm >= 0xfffff000ul) { out("error mmap register"); return 2; }
    const volatile u32 *reg = (const volatile u32 *)(rm + 0x320), *reg2 = (const volatile u32 *)(rm + 0x3a0);
    if ((*reg != buf[0] && *reg != buf[1])) { out("error register "); outx(*reg); out(" is neither OSD buffer"); return 2; }
    int sf = sc(SYS_OPEN, (long)"/dev/stream", 2 | 0x101000 /* O_RDWR | O_SYNC */, 0, 0, 0);
    if (sf < 0) { out("error open /dev/stream"); return 2; }
    volatile u16 *o[2];
    for (int j = 0; j < 2; j++) {
        long m = sc6(SYS_MMAP2, 0, OSDLEN, 3, 1, sf, (long)(buf[j] >> 12));
        if ((unsigned long)m >= (unsigned long)-4095L) { out("error mmap"); return 2; }
        o[j] = (volatile u16 *)m;
    }
    const int x0 = (OSDW - TTW) / 2, y0 = 64, iw = 160, ih = 40, ix = (TTW - iw) / 2, iy = (TTH - ih) / 2;
    const u16 grey = 0x8884, white = 0xfffb;
    #define OTPAINT(j) for (int y = 0; y < TTH; y++) for (int x = 0; x < TTW; x++) { \
        if (!inround(x, y, TTW, TTH, 12)) continue; \
        u32 i_ = (u32)(y0 + y) * OSDW + (u32)(x0 + x), q_ = (u32)(y * TTW + x); u16 d_ = o[j][i_]; \
        if (d_ == ttours[j][q_]) continue; \
        u16 src_ = inround(x - ix, y - iy, iw, ih, 6) && x >= ix && x < ix + iw && y >= iy && y < iy + ih ? over4(white, grey) : grey; \
        ttsave[j][q_] = d_; ttours[j][q_] = over4(src_, d_); o[j][i_] = ttours[j][q_]; }
    for (int j = 0; j < 2; j++) { OTPAINT(j) }
    u32 t0 = usnow(), ne = 0, polls = 0, lastr = 99, lastl[2] = {99, 99}, quiet[2] = {0, 0};
    u8 rearm[OTMAX / 8];
    for (u32 e = 0; e < sizeof rearm; e++) rearm[e] = 0;
    for (;;) {
        u32 t = usnow() - t0;
        if (t >= secs_ * 1000000u) break;
        polls++;
        u32 a = *reg, b = *reg2;
        u32 rc = (a == buf[0] ? 0 : a == buf[1] ? 1 : 2) * 3 + (b == buf[0] ? 0 : b == buf[1] ? 1 : 2);
        u32 l[2];
        for (int j = 0; j < 2; j++) {
            l[j] = 0;
            for (int y = 2; y < TTH - 2; y++) {          /* rows 2..61: inside the rounded corners at x 20 and 120 */
                u32 i = (u32)(y0 + y) * OSDW + (u32)x0, q = (u32)(y * TTW);
                if (o[j][i + 20] != ttours[j][q + 20] || o[j][i + 120] != ttours[j][q + 120]) l[j]++;
            }
        }
        if ((rc != lastr || l[0] != lastl[0] || l[1] != lastl[1]) && ne < OTMAX) {
            otu[ne] = t; otr[ne] = (u8)rc; otl[ne][0] = (u8)l[0]; otl[ne][1] = (u8)l[1]; ne++;
        }
        for (int j = 0; j < 2; j++) {
            if (l[j] != lastl[j]) quiet[j] = t;
            else if (l[j] == TTH - 4 && t - quiet[j] > 100000 && ne < OTMAX) {   /* all gone, quiet 100 ms: again */
                OTPAINT(j)
                rearm[ne / 8] |= (u8)(1 << (ne % 8));
                otu[ne] = usnow() - t0; otr[ne] = (u8)(10 + j); otl[ne][0] = otl[ne][1] = 0; ne++;
                quiet[j] = t; l[j] = 0;
            }
        }
        lastr = rc; lastl[0] = l[0]; lastl[1] = l[1];
    }
    u32 back = 0;
    for (int y = 0; y < TTH; y++) for (int x = 0; x < TTW; x++) {
        if (!inround(x, y, TTW, TTH, 12)) continue;
        u32 i = (u32)(y0 + y) * OSDW + (u32)(x0 + x), q = (u32)(y * TTW + x);
        for (int j = 0; j < 2; j++) if (o[j][i] == ttours[j][q]) { o[j][i] = ttsave[j][q]; back++; }
    }
    for (int j = 0; j < 2; j++) sc(SYS_MUNMAP, (long)o[j], OSDLEN, 0, 0, 0);
    sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0); sc(SYS_CLOSE, sf, 0, 0, 0, 0);
    say("# A "); sayx(buf[0]); say(", B "); sayx(buf[1]); say("; us reg320 reg3a0 lostA lostB (of 60 rows)\n");
    static const char *const ab = "AB?";
    for (u32 e = 0; e < ne; e++) {
        sayn(otu[e]);
        if (otr[e] >= 10) { say(otr[e] == 10 ? " rearm A\n" : " rearm B\n"); continue; }
        char c[6] = {' ', ab[otr[e] / 3], ' ', ab[otr[e] % 3], ' ', 0};
        say(c); sayn(otl[e][0]); say(" "); sayn(otl[e][1]); say("\n");
    }
    out("osd trace: "); outn(polls); out(" looks in "); outn(secs_); out(" s, "); outn(ne); out(" lines; Sony's pixels back in "); outn(back);
    return 0;
}

/* --lv-timing ms: when the live view's buffers change, for `ms` milliseconds (at most 5000), read only. Watched in a
 * tight loop, all uncached: the display register 0xf3441220 (the compressed live view buffer the panel shows), one
 * word in each of those three buffers (when the camera writes them), and the middle word of each UYVY buffer (LVA,
 * LVB: the copy --screenshot uses). Prints each change (us since start, what, value), then per source the number of
 * changes and the first and last time. */
#define LVTN 7
#define LVTMAX 6000
static u32 lvtt[LVTMAX];
static u32 lvtv[LVTMAX];
static u8 lvtw[LVTMAX];
static int lvtiming(const char *s) {
    u32 ms = 0;
    if (!dec(s, &ms) || !ms || ms > 5000) { out("error usage"); return 1; }
    static const u32 cbuf[3] = {0x8eb00000u, 0x8ec34000u, 0x8ed68000u};
    static const char *names[LVTN] = {"shown", "C0", "C1", "C2", "LVA", "LVB", "pos"};
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) { out("error open /dev/mem"); return 2; }
    long rm = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, f, (long)(0xf3441000u >> 12));
    if ((unsigned long)rm >= 0xfffff000ul) { out("error mmap"); return 2; }
    const volatile u32 *w[LVTN];
    w[0] = (const volatile u32 *)(rm + 0x220);
    w[6] = (const volatile u32 *)(rm + 0x210);
    u32 pa[5] = {cbuf[0] + 0x40000, cbuf[1] + 0x40000, cbuf[2] + 0x40000, LVA + LVLEN / 2, LVB + LVLEN / 2};
    long pm[5];
    for (int k = 0; k < 5; k++) {
        if ((u32)(pa[k] - RAM_LO) >= RAM_SIZE) { out("error not in RAM"); return 2; }
        pm[k] = sc6(SYS_MMAP2, 0, 0x1000, 1, 1, f, (long)(pa[k] >> 12));
        if ((unsigned long)pm[k] >= 0xfffff000ul) { out("error mmap"); return 2; }
        w[1 + k] = (const volatile u32 *)(pm[k] + (pa[k] & 0xfff));
    }
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    u32 last[LVTN], cnt[LVTN], first[LVTN], prev[LVTN]; int n = 0;
    for (int k = 0; k < LVTN; k++) { last[k] = w[k][0]; cnt[k] = 0; first[k] = prev[k] = 0; }
    u32 t0 = usnow(), loops = 0;
    for (;;) {
        u32 t = usnow() - t0;
        if (t > ms * 1000u) break;
        loops++;
        for (int k = 0; k < LVTN; k++) {
            u32 v = w[k][0];
            if (v == last[k]) continue;
            last[k] = v;
            if (!cnt[k]) first[k] = t;
            cnt[k]++; prev[k] = t;
            if (k != 6 && n < LVTMAX) { lvtt[n] = t; lvtv[n] = v; lvtw[n] = (u8)k; n++; }
        }
    }
    for (int i = 0; i < n; i++) { sayn(lvtt[i]); say(" "); say(names[lvtw[i]]); say(" "); sayx(lvtv[i]); say("\n"); }
    for (int k = 0; k < LVTN; k++) {
        say("# "); say(names[k]); say(": "); sayn(cnt[k]); say(" changes");
        if (cnt[k] > 1) { say(", first at "); sayn(first[k]); say(" us, last at "); sayn(prev[k]); say(" us"); }
        say("\n");
    }
    for (int k = 0; k < 5; k++) sc(SYS_MUNMAP, pm[k], 0x1000, 0, 0, 0);
    sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0);
    out("loops "); outn(loops); out(" in "); outn(ms); out(" ms");
    return 0;
}

/* --ram-watch path seconds start:len ...: which words of physical RAM change, and when (for the shutdown screen:
 * av-cam's panel data around a switch-off). start and len in hex, words, at most 16 KB in all, RAM only; read
 * every ~2 ms with plain reads of /dev/mem (opened read only). Words that change 3 times or more in the first
 * 3 s are noisy and left out. As a time mark it also logs the display register 0xf3440770 (its 0x20000 bit goes
 * off at a switch-off). One line per change: ms since start, the address, old > new. Read only. */
#define RWMAX 4096
static u32 rwv[RWMAX];
static u8 rwn[RWMAX];
static int ramwatch(int argc, char **argv) {
    u32 secs_ = 0, ra[16], rl[16], nr = 0, tot = 0;
    if (!dec(argv[3], &secs_) || !secs_ || secs_ > 3600) { out("error usage"); return 1; }
    for (int i = 4; i < argc && nr < 16; i++) {
        u32 a = 0, l = 0; const char *p = argv[i];
        for (; *p && *p != ':'; p++) { if (hexv(*p) < 0) { out("error usage"); return 1; } a = a << 4 | (u32)hexv(*p); }
        if (*p++ != ':') { out("error usage"); return 1; }
        for (; *p; p++) { if (hexv(*p) < 0) { out("error usage"); return 1; } l = l << 4 | (u32)hexv(*p); }
        a &= ~3u; l = (l + 3) & ~3u;
        if (!l || a - RAM_LO >= RAM_SIZE || RAM_SIZE - (a - RAM_LO) < l || tot + l / 4 > RWMAX) { out("error range"); return 1; }
        ra[nr] = a; rl[nr] = l; nr++; tot += l / 4;
    }
    if (!nr) { out("error usage"); return 1; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    int rf = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    long rm = rf < 0 ? -1 : sc6(SYS_MMAP2, 0, 0x1000, 1, 1, rf, (long)(0xf3440000u >> 12));
    if (rf >= 0) sc(SYS_CLOSE, rf, 0, 0, 0, 0);
    if ((unsigned long)rm >= 0xfffff000ul) { out("error mmap register"); return 2; }
    const volatile u32 *mark = (const volatile u32 *)(rm + 0x770);
    owlog = sc(SYS_OPEN, (long)argv[2], 01 | 0100 | 01000, 0644, 0, 0);
    if (owlog < 0) { out("error open output"); return 2; }
    static u8 buf[RWMAX * 4];
    u32 k = 0;
    for (u32 r = 0; r < nr; r++) { if (pread_(ra[r], buf, (int)rl[r]) < 0) { out("error read"); return 2; } for (u32 i = 0; i < rl[r] / 4; i++) { rwv[k] = rd32(buf + 4 * i); rwn[k++] = 0; } }
    u32 t0 = msclock(1), lastmark = *mark, lines = 0, learned = 0;
    owsay("# ram-watch: "); owsayn(nr); owsay(" ranges, "); owsayn(tot); owsay(" words; mark f3440770 = "); owsayx(lastmark); owsay("\n");
    for (;;) {
        u32 now = msclock(1), dt = now - t0;
        if (dt > secs_ * 1000u || lines > 4000) break;
        int learn = dt < 3000;
        if (!learn && !learned) { learned = 1; u32 nn = 0; for (u32 i = 0; i < tot; i++) nn += rwn[i] >= 3; owsay("# "); owsayn(nn); owsay(" noisy words left out\n"); }
        u32 m = *mark;
        if (m != lastmark) { owsayn(dt); owsay(" mark f3440770 "); owsayx(lastmark); owsay(" > "); owsayx(m); owsay("\n"); lastmark = m; lines++; }
        k = 0;
        for (u32 r = 0; r < nr; r++) {
            if (pread_(ra[r], buf, (int)rl[r]) < 0) { owsay("error read\n"); goto done; }
            for (u32 i = 0; i < rl[r] / 4; i++, k++) {
                u32 v = rd32(buf + 4 * i);
                if (v == rwv[k]) continue;
                if (learn) { if (rwn[k] < 255) rwn[k]++; }
                else if (rwn[k] < 3) { owsayn(dt); owsay(" "); owsayx(ra[r] + 4 * i); owsay(" "); owsayx(rwv[k]); owsay(" > "); owsayx(v); owsay("\n"); lines++; }
                rwv[k] = v;
            }
        }
        long ts[2] = {0, 2000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
done:
    owsay("# end\n");
    sc(SYS_CLOSE, owlog, 0, 0, 0, 0);
    sc(SYS_MUNMAP, rm, 0x1000, 0, 0, 0);
    out("logged "); outn(lines); out(" changes to "); out(argv[2]);
    return 0;
}

/* --arm7-sram path: the 16 KB SRAM of the SoC's small ARM7 core (physical 0x0-0x3fff, /proc/iomem "arm7sram") to
 * path, read twice 100 ms apart through an uncached read-only mapping, in words; says how many words differ
 * between the two reads (something running there changes some). Only this SRAM is read, not arm7io. */
static int arm7sram(const char *path) {
    static u32 a[0x1000], b2[0x1000];
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) { out("error open /dev/mem"); return 2; }
    long m = sc6(SYS_MMAP2, 0, 0x4000, 1 /* PROT_READ */, 1 /* MAP_SHARED */, f, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((unsigned long)m >= 0xfffff000ul) { out("error mmap "); outn((u32)-m); return 2; }
    const volatile u32 *r = (const volatile u32 *)m;
    for (u32 i = 0; i < 0x1000; i++) a[i] = r[i];
    long ts[2] = {0, 100000000};
    sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    u32 diff = 0, zero = 0, ff = 0;
    for (u32 i = 0; i < 0x1000; i++) { b2[i] = r[i]; if (b2[i] != a[i]) diff++; if (!a[i]) zero++; if (a[i] == 0xffffffffu) ff++; }
    sc(SYS_MUNMAP, m, 0x4000, 0, 0, 0);
    int o = sc(SYS_OPEN, (long)path, 01 | 0100 | 01000, 0644, 0, 0);
    if (o < 0) { out("error open output"); return 2; }
    sc(SYS_WRITE, o, (long)a, sizeof a, 0, 0);
    sc(SYS_CLOSE, o, 0, 0, 0, 0);
    out("written "); out(path); out(": "); outn(diff); out(" of 4096 words changed in 100 ms; "); outn(zero); out(" zero, "); outn(ff); out(" all ones");
    return 0;
}

/* --android-font: Comic Relief into Android's fonts only (by hand, to try it), then keeps its pages locked until
 * stopped, saying "on N" (ranges written) on stdout; --android-font --off: Sony's back from flash, "off" or
 * "error N left". Not the file we know: "badfile", nothing written. */
static int afont(int on) {
    if (!havedata) { say("error data file\n"); return 2; }
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (memfd < 0) { say("error open /dev/mem\n"); return 2; }
    mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    for (int f = AF; f < NPF; f++) {
        int r = fontmap(f, on);
        if (r < 0) { say(pfs[f].path); say(r == -2 ? " badfile\n" : " error map\n"); return r == -2 ? 3 : 2; }
        for (int i = 0; i < pfs[f].count; i++) if (frange(f, i) < 0) { say(pfs[f].path); say(" badfile\n"); return 3; }
    }
    int n = 0, left = 0;
    for (int f = AF; f < NPF; f++) for (int i = 0; i < pfs[f].count; i++) {
        int st = frange(f, i);
        if (on ? st == 1 : st == 0) continue;
        if (on ? fset(f, i) < 0 : funset(f, i) < 0) { if (on) { say("error write\n"); return 2; } } else n++;
    }
    if (!on) {
        for (int f = AF; f < NPF; f++) for (int i = 0; i < pfs[f].count; i++) if (frange(f, i) != 0) left++;
        if (left) { say("error "); sayn((u32)left); say(" left\n"); return 2; }
        say("off "); sayn((u32)n); say("\n"); return 0;
    }
    say("on "); sayn((u32)n); say("\n");
    for (;;) { long ts[2] = {3600, 0}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
}

/* --pic-flash: every picture's original read from flash and checked (changes nothing) */
static int picflash(void) {
    if (!havedata) { out("error data file"); return 2; }
    u32 t0 = usnow(), ok = 0, bad = 0;
    for (int k = 0; k < NPP; k++) for (int i = 0; i < pps[k].count; i++) { if (picorig(k, i)) ok++; else bad++; }
    out("flash "); outn(ok); out(" originals as Sony made them, "); outn(bad); out(" not, in "); outn((usnow() - t0) / 1000u);
    out(" ms (block size "); outn(pbsz); out(pbdev < 0 ? ", no block device)" : ")");
    return bad ? 1 : 0;
}

/* ---- liba7research.so: its own main ---- */
#ifndef A7_BUILT
#define A7_BUILT "unknown"
#endif
static const char rbuilt[] = "a7hacks research tools built " A7_BUILT;

/* --help: the research and test modes (the helper's own modes: liba7hacks.so --help) */
static const char rusage[] =
    "Usage (as root): the research and test modes of the α7-hacks helper (the app uses none of them)\n"
    "  liba7research.so --label-find [--all]         menu label, read only: show where the label is\n"
    "  liba7research.so --android-font [--off]       test: Comic in Android's fonts only (Univers, Roboto Bold, the\n"
    "                                                icons), held until stopped (--off: Sony's back, from flash)\n"
    "  liba7research.so --memory-dump path [--all]   copy the UI's own data to path (for study elsewhere;\n"
    "                                                --all: and the driver memory it has mapped, RAM pages only)\n"
    "  liba7research.so --memory-changes start len [ms]  which 64 KB blocks of physical memory change (read only)\n"
    "  liba7research.so --reg-read addr n            n 32-bit hardware registers from addr on (read only)\n"
    "  liba7research.so --reg-log path addr n secs [ms]\n"
    "                                                those registers' changes to path, looked at every ms (default 5;\n"
    "                                                read only)\n"
    "  liba7research.so --adc-read [unit [channel]]  SoC ADC values, decimal (default units 0+1, all channels; read only)\n"
    "  liba7research.so --adc-log path unit channel secs [ms]\n"
    "                                                one ADC channel every ms (default 5) to path, and how often each\n"
    "                                                value was seen (read only)\n"
    "  liba7research.so --mem-find hex start len     where a byte string is in physical RAM (read only)\n"
    "  liba7research.so --off-watch path seconds     log what changes around a switch-off (read only)\n"
    "  liba7research.so --off-timing path seconds    display vs power-off log line at a switch-off, ~1 ms (read only)\n"
    "  liba7research.so --gif-bench                  test: time per frame of the shutdown GIF (decode, scale, blend)\n"
    "  liba7research.so --mem-bench                  test: copy speeds into/out of the shown OSD buffer and RAM\n"
    "  liba7research.so --lv-timing ms               when the live view buffers change and flip (read only)\n"
    "  liba7research.so --ram-watch path secs start:len ...\n"
    "                                                which words of physical RAM change, and when (read only)\n"
    "  liba7research.so --arm7-sram path             the ARM7 core's 16 KB SRAM to path (read only)\n"
    "  liba7research.so --osd-mark shown|hidden secs test: a magenta square in the shown/hidden OSD buffer\n"
    "  liba7research.so --toast-test secs [repaint|cached] test: a translucent box in both OSD buffers; how Sony's redraws\n"
    "                                                treat it (printed), then Sony's pixels back where ours still are;\n"
    "                                                repaint: put it back every ~1 ms where Sony painted over it;\n"
    "                                                cached: the same, reading Sony's pixels through the cache\n"
    "  liba7research.so --clock-test secs            test: the same for secs (at most 600), printing what it did\n"
    "  liba7research.so --osd-probe                  the live view's and OSD's flips for 1 s, and Sony's pixels where\n"
    "                                                the clock looks for a menu (read only)\n"
    "  liba7research.so --osd-trace secs             test: how Sony redraws its OSD pair (registers, box rows lost),\n"
    "                                                at ~0.1 ms, at most 5 s; Sony's pixels back at the end\n"
    "  liba7research.so --ui-find hex                where a byte string is in the UI's own data (read only)\n"
    "  liba7research.so --screenshot [osd.png lv.png] both.png\n"
    "                                                Sony's own screen as a PNG: its OSD over the live view (LCD or\n"
    "                                                EVF, as shown); with three names also each on its own\n"
    "  liba7research.so --pic-census                 which of our pictures the UI has unpacked now (read only)\n"
    "  liba7research.so --pic-flash                  read every picture's original from flash and check it (changes nothing)\n"
    "  liba7research.so --pic-bench [HUE]            time the picture patcher on the camera, the switches' way, or with the\n"
    "                                                accent in HUE (-999 .. 999; changes nothing)\n"
    "  liba7research.so --glyph-cache [--mark-stale | --list] [--all]\n"
    "                                                UI font: show the UI's glyph cache (--mark-stale: and mark it\n"
    "                                                stale; --list: and list, with pictures, the glyphs drawn since;\n"
    "                                                --all: look in every process, not just the UI)\n"
    "  liba7research.so --version                       when this was built (UTC)\n"
    "  liba7research.so --help                          this text\n"
    "\n"
    "Each mode is described in native/helper/: the comment above its code (most in research.c). The answer is\n"
    "one line on stdout; some modes print more before it.\n"
    "\n"
    "This help text was written by an LLM\n";
static int rrun(int argc, char **argv) {
    const char *o = argc >= 2 ? argv[1] : "";
    const char *o2 = argc >= 3 ? argv[2] : "";
    if (argc == 2 && (eq(o, "--help") || eq(o, "-h"))) { say(rusage); return 0; }
    if (argc == 2 && eq(o, "--version")) { out(rbuilt); out(" UTC"); return 0; }
    if (argc == 2 && eq(o, "--android-font")) return afont(1);
    if (argc == 3 && eq(o, "--android-font") && eq(o2, "--off")) return afont(0);
    if (eq(o, "--screenshot") && (argc == 3 || argc == 5)) return screenshot(argc, argv);
    if (argc == 2 && eq(o, "--pic-census")) return census();
    if (argc == 2 && eq(o, "--pic-bench")) return bench(999);
    if (argc == 2 && eq(o, "--pic-flash")) return picflash();
    if (argc == 3 && eq(o, "--pic-bench")) {
        const char *a = argv[2]; int neg = *a == '-', h = 0, any = 0;
        for (a += neg; *a >= '0' && *a <= '9' && h < 1000; a++, any = 1) h = h * 10 + *a - '0';
        if (!any || *a) { out("--pic-bench: a hue, -999 .. 999"); return 1; }
        return bench(neg ? -h : h);
    }
    if (eq(o, "--memory-dump") && (argc == 3 || (argc == 4 && eq(argv[3], "--all")))) return memdump(argv[2], argc == 4);
    if (eq(o, "--memory-changes") && (argc == 4 || argc == 5)) return memchanges(argv[2], argv[3], argc == 5 ? argv[4] : 0);
    if (argc == 4 && eq(o, "--reg-read")) return regread(argv[2], argv[3]);
    if ((argc == 6 || argc == 7) && eq(o, "--reg-log")) return reglog(argc, argv);
    if (argc >= 2 && argc <= 4 && eq(o, "--adc-read")) return adcread(argc, argv);
    if ((argc == 6 || argc == 7) && eq(o, "--adc-log")) return adclog(argc, argv);
    if (argc == 4 && eq(o, "--off-watch")) return offwatch(argv[2], argv[3]);
    if (argc == 4 && eq(o, "--off-timing")) return offtiming(argv[2], argv[3]);
    if (argc == 2 && eq(o, "--gif-bench")) return gifbench();
    if (argc == 2 && eq(o, "--mem-bench")) return membench();
    if (argc == 3 && eq(o, "--lv-timing")) return lvtiming(argv[2]);
    if (argc >= 5 && eq(o, "--ram-watch")) return ramwatch(argc, argv);
    if (argc == 3 && eq(o, "--arm7-sram")) return arm7sram(argv[2]);
    if (argc == 4 && eq(o, "--osd-mark")) return osdmark(argv[2], argv[3]);
    if (argc == 3 && eq(o, "--osd-trace")) return osdtrace(argv[2]);
    if (argc == 3 && eq(o, "--clock-test")) return clocktest(argv[2]);
    if (argc == 2 && eq(o, "--osd-probe")) return osdprobe();
    if ((argc == 3 || argc == 4) && eq(o, "--toast-test")) return toasttest(argv[2], argc == 4 ? argv[3] : 0);
    if (argc == 3 && eq(o, "--ui-find")) return uifind(argv[2]);
    if (argc == 5 && eq(o, "--mem-find")) return memfind(argv[2], argv[3], argv[4]);
    if (eq(o, "--glyph-cache")) {
        int mode = 0;
        for (int i = 2; i < argc; i++) {
            if (eq(argv[i], "--mark-stale")) mode = 1;
            else if (eq(argv[i], "--list")) mode = 2;
            else if (eq(argv[i], "--all")) cacheall = 1;
            else { out("error usage"); return 1; }
        }
        return cacheshow(mode);
    }
    if (eq(o, "--label-find") && (argc == 2 || (argc == 3 && eq(o2, "--all")))) return labshow(argc == 3);
    out("error usage"); return 1;
}
/* prints the answer line (none after --help) */
int main(int argc, char **argv) {
    dataopen();
    int code = rrun(argc, argv);
    if (mlen == 11 && same(msg, "error usage", 11)) out(" (see --help)");
    if (argc == 2 && (eq(argv[1], "--help") || eq(argv[1], "-h"))) return code;
    msg[mlen++] = '\n';
    sc(SYS_WRITE, 1, (long)msg, mlen, 0, 0);
    return code;
}
