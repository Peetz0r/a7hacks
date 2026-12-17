/* uicache.c: the UI's caches of what it has drawn: the glyph cache (font servers) and the label cache, marked stale
 * once our font and pictures are in. */
#include "a7hacks.h"

/* The UI's glyph cache. The camera starts from a memory snapshot that Sony made after the UI had drawn a few
 * screens, so the font engine (Monotype iType, inside libObj.so) begins with a cache of Univers glyph images for
 * the characters on those screens and would go on using them instead of the file. Once the file has the new
 * outlines, the font patcher marks every entry in that cache as stale: it sets the top bit of the entry's flags word. Lookups
 * compare that word in full and only ever ask for flags within 0x005dbfff, and nothing else reads it (it isn't
 * even used while an entry sits free in the engine's pool), so the next lookup misses and the engine draws the
 * character afresh from the file. The marked entries stay where they are, unused, until the engine wants
 * their room and frees them itself; nothing in its lists is moved or freed by us.
 * The cache hangs off the engine's server structure: 1021 hash buckets at +0x1c, its heap limit at +0x1010
 * and bytes in use at +0x1014, and +0x104c holds 0x4012c from when the server is set up. An entry: u16 type
 * at +4 (0x7fxx), u16 glyph at +6, u32 flags at +8, the glyph image at +12 (whose first word points back at
 * the entry), the scaled font at +16, the next entry in its bucket at +0x2c. */
#define SRV_TAG 0x104c
#define SRV_TAGVAL 0x0004012cu
u32 srv[MAXSRV];
int nsrv;
static int srvpid = -1;
u8 sbuf[SRV_SIZE];

/* in the mappings read last (readmaps with heaponly)? */
int inrng(u32 a) { for (int k = 0; k < nmaps; k++) if (a >= mstart[k] && a < mend[k]) return 1; return 0; }
/* is there a font server at va? (leaves it in sbuf) */
static int srvok(int pid, u32 va) {
    if (vrw(pid, va, sbuf, SRV_SIZE, 0) != 1) return 0;
    u32 heap = rd32(sbuf + SRV_HEAP), used = rd32(sbuf + SRV_USED);
    if (rd32(sbuf + SRV_TAG) != SRV_TAGVAL || heap < 0x10000 || heap > 0x10000000 || used > heap) return 0;
    for (int i = 0; i < FS_HASH; i++) {
        u32 b = rd32(sbuf + SRV_BUCKETS + 4 * i);
        if (b && ((b & 3) || !inrng(b))) return 0;
    }
    return 1;
}
static void srvscan(int pid, int k) {
    int f = pm_open(pid); if (f < 0) return;
    u32 va = mstart[k];
    while (va < mend[k] && nsrv < MAXSRV) {
        u32 np = (mend[k] - va) >> 12; if (np > 512) np = 512;
        unsigned long long res;
        if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) < 0) return;
        int got = sc(SYS_READ, f, (long)pmbuf, (long)(np * 8), 0, 0) / 8;
        if (got <= 0) return;
        for (int i = 0; i < got; i++, va += 4096) {
            u32 pa = pm_phys(pmbuf + 8 * i, va);
            if (!pa || pread_(pa, spage, 4096) < 0) continue;
            for (int o = 0; o < 4096 && nsrv < MAXSRV; o += 4) {
                if (rd32(spage + o) != SRV_TAGVAL || va + o < mstart[k] + SRV_TAG) continue;
                u32 x = va + o - SRV_TAG; int dup = 0;
                for (int s = 0; s < nsrv; s++) if (srv[s] == x) dup = 1;
                if (!dup && srvok(pid, x)) srv[nsrv++] = x;
            }
        }
    }
}
/* finds the font servers in the UI's data (readmaps with heaponly first): the [heap], then the rest */
void findservers(int pid) {
    nsrv = 0; srvpid = pid;
    if (heapmap >= 0) srvscan(pid, heapmap);
    for (int k = 0; k < nmaps && nsrv < MAXSRV; k++) if (k != heapmap) srvscan(pid, k);
}
/* walks one server's cache: counts its entries (and the stale ones), and with mark marks the others stale.
 * Everything is checked before it is used, and a bucket is left alone at the first thing that doesn't fit
 * (the UI may be changing it right then): returns 1 if that happened */
int walkcache(int pid, u32 s, int mark, u32 *cnt, u32 *stale, u32 *marked) {
    if (vrw(pid, s, sbuf, SRV_SIZE, 0) != 1 || rd32(sbuf + SRV_TAG) != SRV_TAGVAL) return 1;
    int broken = 0;
    for (int i = 0; i < FS_HASH; i++) {
        u32 e = rd32(sbuf + SRV_BUCKETS + 4 * i);
        for (int n = 0; e; n++) {
            u8 ce[CE_SIZE], d[4];
            if (n >= 512 || (e & 3) || !inrng(e) || vrw(pid, e, ce, CE_SIZE, 0) != 1) { broken = 1; break; }
            u32 data = rd32(ce + CE_DATA);
            if (ce[CE_TYPE + 1] != 0x7f || !data || (data & 3) || !inrng(data) ||
                vrw(pid, data, d, 4, 0) != 1 || rd32(d) != e) { broken = 1; break; }
            (*cnt)++;
            if (ce[CE_FLAGS + 3] & 0x80) (*stale)++;
            else if (mark) {
                u8 v = ce[CE_FLAGS + 3] | 0x80;          /* one byte: the UI sees the old or the new word */
                if (vrw(pid, e + CE_FLAGS + 3, &v, 1, 1) == 1) (*marked)++;
            }
            e = rd32(ce + CE_NEXT);
        }
    }
    return broken;
}
/* marks the UI's cached glyphs stale: how many it marked, -1 if it found no cache */
int flushcache(void) {
    findprocs(0);
    int found = 0; u32 marked = 0;
    for (int k = 0; k < npids; k++) {
        int pid = pids[k];
        heaponly = 1; int r = readmaps(pid); heaponly = 0;
        if (r < 0) continue;
        int ok = srvpid == pid && nsrv > 0;
        for (int s = 0; ok && s < nsrv; s++) if (!srvok(pid, srv[s])) ok = 0;
        if (!ok) findservers(pid);
        if (!nsrv) continue;
        found = 1;
        for (int pass = 0; pass < 3; pass++) {       /* again if the UI was busy with a bucket */
            int broken = 0;
            for (int s = 0; s < nsrv; s++) { u32 c = 0, st = 0; broken |= walkcache(pid, srv[s], 1, &c, &st, &marked); }
            if (!broken) break;
        }
    }
    return found ? (int)marked : -1;
}
/* The UI's label cache (libra in libObj.so). Every text it draws (a menu item, a page number, the lettering of an
 * icon) is drawn once into a texture and kept: when the same text is wanted again, the texture is used, so a font
 * change never reaches it. The cache: 16 bucket heads, +0x48 bytes in use. An entry (0x28 bytes): +0 the next in its
 * bucket, +4 the cache, +8 0x80, +9 1 = drawn text (2 = a picture from the UI's files), +0xc u16 users, +0x10 its key
 * record. A lookup only walks the chain of bucket (key id & 15) and compares (key id & 0x3ffffff, plus some bits
 * from the key's source); a text key's id has 1 in bits 24..25. So a drawn text that is taken out of its bucket's
 * chain is never found again: the UI draws it once more (in the font it has now) and keeps that instead. The old
 * entry stays where it also is, on the list of unused entries, until the cache throws it out the usual way
 * (taking it out of its bucket finds nothing there and goes on). Only entries nobody uses are taken out; the ones
 * in use right then are remembered (entry and key id) and taken out once they aren't. */
#define TC_HEADS 16
#define TE_SIZE 0x28
#define TE_OWNER 4
#define TE_TAG 8
#define TE_KIND 9
#define TE_USERS 0xc
#define TE_KEY 0x10
#define MAXOLD 512
u32 tcm;
static int tcpid = -1;
static u32 oldv[MAXOLD];
static u32 oldk[MAXOLD];
static u8 olds[MAXOLD];
int nold;
u8 tbuf[TC_SIZE];
u32 tctaken;               /* entries taken out since the font patcher started */

/* is there a label cache at m? (tcwhy: why not, for C) */
static int tcwhy;
static int tcok(int pid, u32 m) {
    tcwhy = 1; if (!m || (m & 3) || !inrng(m)) return 0;
    tcwhy = 2; if (vrw(pid, m, tbuf, TC_SIZE, 0) != 1) return 0;
    tcwhy = 3; if (rd32(tbuf + TC_USED) > 0x10000000u) return 0;
    int n = 0;
    for (int i = 0; i < TC_HEADS; i++) {
        u32 e = rd32(tbuf + 4 * i); u8 te[TE_KIND + 1];
        if (!e) continue;
        tcwhy = 10 + i * 10 + 1; if ((e & 3) || !inrng(e)) return 0;
        tcwhy++; if (vrw(pid, e, te, sizeof te, 0) != 1) return 0;
        tcwhy++; if (rd32(te + TE_OWNER) != m) return 0;
        n++;
    }
    tcwhy = 4; if (n < 4) return 0;
    tcwhy = 0; return 1;
}
/* finds it: every entry names its cache, so the address most entries name (in the [heap], else anywhere) */
u32 cm[MAXCAND];
u32 cn[MAXCAND];
u32 tcmatch;
u32 tcpages;
int tcnc;
static void tccount(int pid, int k, int *nc) {
    int f = pm_open(pid); if (f < 0) return;
    u32 va = mstart[k];
    while (va < mend[k]) {
        u32 np = (mend[k] - va) >> 12; if (np > 512) np = 512;
        unsigned long long res;
        if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) < 0) return;
        int got = sc(SYS_READ, f, (long)pmbuf, (long)(np * 8), 0, 0) / 8;
        if (got <= 0) return;
        for (int i = 0; i < got; i++, va += 4096) {
            u32 pa = pm_phys(pmbuf + 8 * i, va);
            if (!pa || pread_(pa, spage, 4096) < 0) continue;
            tcpages++;
            for (int o = 0; o + TE_SIZE <= 4096; o += 4) {
                if (spage[o + TE_TAG] != 0x80 || (spage[o + TE_KIND] != 1 && spage[o + TE_KIND] != 2)) continue;
                u32 m = rd32(spage + o + TE_OWNER);
                if (!m || (m & 3)) continue;
                tcmatch++;
                int c = 0; while (c < *nc && cm[c] != m) c++;
                if (c < *nc) cn[c]++;
                else if (*nc < MAXCAND) { cm[*nc] = m; cn[*nc] = 1; (*nc)++; }
                else {                       /* full: the least counted one makes room (and passes on its count) */
                    int lo = 0; for (int x = 1; x < MAXCAND; x++) if (cn[x] < cn[lo]) lo = x;
                    cm[lo] = m; cn[lo]++;
                }
            }
        }
    }
}
static int tcpick(int pid, int nc) {
    tcnc = nc;
    for (;;) {
        int b = -1;
        for (int c = 0; c < nc; c++) if (!(cn[c] >> 31) && cn[c] >= 8 && (b < 0 || cn[c] > cn[b])) b = c;
        if (b < 0) return 0;
        u32 keep = cn[b];
        if (tcok(pid, cm[b])) { tcm = cm[b]; tcpid = pid; return 1; }
        cn[b] = 0x80000000u | tcwhy << 20 | (keep & 0xfffff);       /* tried: why not, and its count (for C) */
    }
}
void findlabels(int pid) {
    tcm = 0; tcpid = -1; int nc = 0; tcmatch = tcpages = 0;
    if (heapmap >= 0) { tccount(pid, heapmap, &nc); if (tcpick(pid, nc)) return; }
    nc = 0;
    for (int k = 0; k < nmaps; k++) tccount(pid, k, &nc);
    tcpick(pid, nc);
}
static int isold(u32 e, u32 id) { for (int i = 0; i < nold; i++) if (oldv[i] == e && oldk[i] == id) return i; return -1; }
static void dropold(int i) { for (; i + 1 < nold; i++) { oldv[i] = oldv[i + 1]; oldk[i] = oldk[i + 1]; olds[i] = olds[i + 1]; } nold--; }
/* walks the cache. fresh: every drawn text there now is out of date; otherwise only the remembered ones.
 * Counts the drawn texts and the ones taken out; 1 if a chain didn't look right (the UI may be changing it) */
int tcwalk(int pid, int fresh, u32 *txt, u32 *taken) {
    int broken = 0;
    u32 want = fresh ? 0xffff : 0;   /* the buckets to walk: all, or those of the remembered entries (fresh 2: count only) */
    for (int i = 0; i < nold; i++) { olds[i] = 0; want |= (oldk[i] >> 24) == 0x1a ? 0xffff : 1u << (oldk[i] & 15); }
    for (int i = 0; i < TC_HEADS; i++) {
        if (!(want >> i & 1)) continue;
        u32 link = tcm + 4 * (u32)i, lw;
        if (vrw(pid, link, (u8 *)&lw, 4, 0) != 1) { broken = 1; continue; }
        u32 e = lw;
        for (int n = 0; e; n++) {
            u8 te[TE_SIZE];
            if (n >= 1000 || (e & 3) || !inrng(e) || vrw(pid, e, te, TE_SIZE, 0) != 1 ||
                rd32(te + TE_OWNER) != tcm) { broken = 1; break; }   /* (+8 is mostly 0x80, but not always) */
            u32 next = rd32(te);
            if (te[TE_KIND] == 2 && picflush) {          /* a picture: its key is its record in the mapped file */
                u32 key = rd32(te + TE_KEY), id; u8 kb[4];
                if (!(key & 3) && vrw(pid, key, kb, 4, 0) == 1 && ispic(id = rd32(kb))) {
                    (*txt)++;
                    int o = isold(e, id);
                    if (o >= 0) olds[o] = 1;
                    if (fresh == 1 || o >= 0) {
                        /* in use (a view that stays keeps it): our pixels where it is, if it is Sony's picture;
                         * and it still goes, as below, once nothing uses it */
                        if (te[TE_USERS] | te[TE_USERS + 1]) picpaint(pid, e, id);
                        if ((te[TE_USERS] | te[TE_USERS + 1]) == 0 && te[TE_TAG] == 0x80) {
                            u32 cur, nv = next;
                            if (vrw(pid, link, (u8 *)&cur, 4, 0) == 1 && cur == e && vrw(pid, link, (u8 *)&nv, 4, 1) == 1) {
                                (*taken)++;
                                if (o >= 0) dropold(o);
                                e = next;
                                continue;
                            }
                        } else if (o < 0 && nold < MAXOLD) { oldv[nold] = e; oldk[nold] = id; olds[nold] = 1; nold++; }
                    }
                }
            } else if (te[TE_KIND] == 1) {
                u32 key = rd32(te + TE_KEY), id; u8 kb[4];
                if ((key & 3) || !inrng(key) || vrw(pid, key, kb, 4, 0) != 1) { broken = 1; break; }
                id = rd32(kb);
                if ((id >> 24 & 3) == 1 && (id & 15) == (u32)i) {
                    (*txt)++;
                    int o = isold(e, id);
                    if (o >= 0) olds[o] = 1;
                    if (fresh == 1 || o >= 0) {
                        if ((te[TE_USERS] | te[TE_USERS + 1]) == 0 && te[TE_TAG] == 0x80) {   /* unused, settled */
                            u32 cur, nv = next;          /* one aligned word: the UI sees the old or the new link */
                            if (vrw(pid, link, (u8 *)&cur, 4, 0) == 1 && cur == e && vrw(pid, link, (u8 *)&nv, 4, 1) == 1) {
                                (*taken)++;
                                if (o >= 0) dropold(o);
                                e = next;
                                continue;                /* the link now points past it */
                            }
                        } else if (o < 0 && nold < MAXOLD) { oldv[nold] = e; oldk[nold] = id; olds[nold] = 1; nold++; }
                    }
                }
            }
            link = e; e = next;
        }
    }
    if (!broken) for (int i = nold - 1; i >= 0; i--) if (!olds[i]) dropold(i);   /* gone (thrown out, or reused) */
    return broken;
}
/* takes the out-of-date drawn texts out of the UI's label cache: how many, -1 if it found no cache */
int labelflush(int fresh) {
    findprocs(0);
    int found = 0; u32 taken = 0;
    for (int k = 0; k < npids; k++) {
        int pid = pids[k];
        heaponly = 1; int r = readmaps(pid); heaponly = 0;
        if (r < 0) continue;
        if (!(tcpid == pid && tcok(pid, tcm))) { if (tcpid != pid) nold = 0; findlabels(pid); }
        if (!tcm) continue;
        found = 1;
        for (int pass = 0; pass < 3; pass++) { u32 t = 0; if (!tcwalk(pid, fresh, &t, &taken)) break; }
        break;                                  /* there is one UI */
    }
    if (!found) { nold = 0; return -1; }
    tctaken += taken;
    return (int)taken;
}
