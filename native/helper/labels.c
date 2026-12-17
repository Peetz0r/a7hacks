/* labels.c: the menu labels (--label-patcher, --label-find): "Manual Focal Length" and "Custom" in the UI's own copy
 * of its strings. */
#include "a7hacks.h"

/* ---- menu label (--label-patcher and --label-find) ---- */
#define LREC 24                /* the longest string record we look for: u32 id + 19 characters + NUL */
static const u8 lab_old[LREC] = {0x5a,0xf8,0x04,0x1e,'S','t','e','a','d','y','S','.',' ','F','o','c','a','l',' ','L','e','n','.',0};
static const u8 lab_new[LREC] = {0x5a,0xf8,0x04,0x1e,'M','a','n','u','a','l',' ','F','o','c','a','l',' ','L','e','n','g','t','h',0};
/* the peaking colour menu's third choice (its own record, after "Peaking Color"): its colour is ours (codepatch.c, peaking.c) */
static const u8 pkl_old[11] = {0x66,0xe5,0x04,0x1e,'Y','e','l','l','o','w',0};
static const u8 pkl_new[11] = {0x66,0xe5,0x04,0x1e,'C','u','s','t','o','m',0};
struct lab { int n; const u8 *old, *nw; };
static const struct lab labs[] = {{LREC, lab_old, lab_new}, {11, pkl_old, pkl_new}};
#define NLAB ((int)(sizeof labs / sizeof labs[0]))

/* the label records found so far */
#define MAXHITS 8
static int hpid[MAXHITS];
static int hlab[MAXHITS];
static u32 hva[MAXHITS];
static int nhits;
static void addhit(int pid, u32 va, int l) {
    for (int i = 0; i < nhits; i++) if (hpid[i] == pid && hva[i] == va) return;
    if (nhits < MAXHITS) { hpid[nhits] = pid; hva[nhits] = va; hlab[nhits] = l; nhits++; }
}
/* every label found (at least one copy each)? */
static int labsfound(void) {
    for (int l = 0; l < NLAB; l++) { int f = 0; for (int i = 0; i < nhits; i++) if (hlab[i] == l) f = 1; if (!f) return 0; }
    return 1;
}
static void delhit(int i) { for (; i + 1 < nhits; i++) { hpid[i] = hpid[i + 1]; hva[i] = hva[i + 1]; hlab[i] = hlab[i + 1]; } nhits--; }

/* The present pages seen by the last walk through the UI's memory, sorted by address, so that the next walk
 * can tell which pages are new (or now sit in a different frame): that is where freshly loaded strings land.
 * Bit 0 of a stored frame address marks a page that was new last time: it gets one more look, in case it
 * was still being filled. */
#define MAXPG 65536
static u32 pgva[2][MAXPG];
static u32 pgpa[2][MAXPG];
static int pgn[2];
static int pgcur;
static int pgok;
static int pgpid = -1;

static void findin(int pid, u32 va, int from, int to) {
    for (int j = from; j <= to; j++)
        for (int l = 0; l < NLAB; l++)
            if (pg[j] == labs[l].old[0] && (same(pg + j, labs[l].old, labs[l].n) || same(pg + j, labs[l].nw, labs[l].n)))
                addhit(pid, va - 32 + (u32)j, l);
}

/* walks the present pages of the mappings in rs/rend of process pid looking for the label record (old or
 * new text): full = in every page, otherwise only in the pages that are new since the last walk */
static int scanpid(int pid, int full) {
    int f = pm_open(pid); if (f < 0) return -1;
    int prev = pgcur, cur = pgcur ^ 1, oi = 0, nn = 0, over = 0;
    int inc = !full && pgok && pgpid == pid;
    for (int k = 0; k < nrng; k++) {
        int carry = 0;         /* full: pg starts with the last LREC-1 bytes of the page before */
        u32 va = rs[k];
        while (va < rend[k]) {
            u32 np = (rend[k] - va) >> 12; if (np > 512) np = 512;
            unsigned long long res;
            if (sc(SYS_LLSEEK, f, 0, (long)((va >> 12) * 8), (long)&res, 0) < 0) break;
            int got = sc(SYS_READ, f, (long)pme, (long)(np * 8), 0, 0) / 8;
            if (got <= 0) break;
            for (int i = 0; i < got; i++, va += 4096) {
                u32 pa = pm_phys(pme + 8 * i, va);
                if (!pa) { carry = 0; continue; }
                int fresh = 0;     /* 2 = new page, 1 = new last time */
                if (inc) {
                    while (oi < pgn[prev] && pgva[prev][oi] < va) oi++;
                    if (oi >= pgn[prev] || pgva[prev][oi] != va || (pgpa[prev][oi] & ~1u) != pa) fresh = 2;
                    else if (pgpa[prev][oi] & 1) fresh = 1;
                }
                if (nn < MAXPG) { pgva[cur][nn] = va; pgpa[cur][nn] = pa | (fresh == 2); nn++; } else over = 1;
                if (full) {
                    if (pread_(pa, pg + 32, 4096) < 0) { carry = 0; continue; }
                    scanned++;
                    findin(pid, va, carry ? 32 - (LREC - 1) : 32, 32 + 4096 - LREC);
                    for (int j = 0; j < LREC - 1; j++) pg[32 - (LREC - 1) + j] = pg[32 + 4096 - (LREC - 1) + j];
                    carry = 1;
                } else if (fresh) {
                    if (pread_(pa, pg + 32, 4096) < 0) continue;
                    scanned++;
                    int from = 32, to = 32 + 4096 - LREC;     /* plus records that cross into a neighbour */
                    if (vrw(pid, va - (LREC - 1), pg + 32 - (LREC - 1), LREC - 1, 0) == 1) from = 32 - (LREC - 1);
                    if (vrw(pid, va + 4096, pg + 32 + 4096, LREC - 1, 0) == 1) to = 32 + 4096 - 1;
                    findin(pid, va, from, to);
                }
            }
        }
    }
    pgcur = cur; pgn[cur] = nn; pgok = !over; pgpid = pid;
    return 0;
}

/* finds the label in those processes (adds to the hits); returns how many processes it looked in */
static int search(int all) {
    findprocs(all);
    scanned = 0;
    for (int i = 0; i < np_; i++) if (readmaps(plist[i]) == 0) scanpid(plist[i], 1);
    return np_;
}

/* what a hit (of label l) holds now: 2 = the new text, 3 = the old text, 0 = something else / gone, -1/-2 errors (vrw) */
static int labstate(int pid, u32 va, int l) {
    u8 b[LREC]; const struct lab *L = &labs[l];
    int r = vrw(pid, va, b, L->n, 0);
    if (r <= 0) return r;
    return same(b, L->nw, L->n) ? 2 : same(b, L->old, L->n) ? 3 : 0;
}
/* is label l wanted (its switch: manuallens for the focal length's, peaking for "Custom")? */
static int labwant(int l) { return (sw & (l == 0 ? SW_LENS : SW_PEAKING)) != 0; }
/* like labstate, but writes the text wanted (labwant: ours, else Sony's) over the other: 1 = changed just now */
static int labfix(int pid, u32 va, int l) {
    int r = labstate(pid, va, l), w = labwant(l);
    if (r != (w ? 3 : 2)) return r;
    const u8 *t = w ? labs[l].nw : labs[l].old;
    r = vrw(pid, va + 4, (u8 *)t + 4, labs[l].n - 4, 1);    /* the text only, the id stays */
    if (r <= 0) return r;
    return labstate(pid, va, l) == (w ? 2 : 3) ? 1 : -2;
}

static void uistatus(const char *s) { statusto(UISTATUS, UISTATUS ".t", s); }
int scat(char *b, int k, const char *s) { while (*s && k < 78) b[k++] = *s++; b[k] = 0; return k; }   /* status lines: up to 78 characters (buffers of 80) */
int scatn(char *b, int k, u32 v) {
    char d[12]; int i = 11; d[i] = 0;
    do { d[--i] = '0' + v % 10; v /= 10; } while (v && i > 0);
    return scat(b, k, d + i);
}

int label(void) {
    swread();
    fd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (fd < 0) { uistatus("error open /dev/mem"); out("error open /dev/mem"); return 2; }
    char last[40]; last[0] = 0;
    u32 next = 0, wait = 5, mb = 0;        /* in 2 s ticks: search again after 10, 20, 40, 80, 160, 300, 300 ... s */
    int procs = 0;
    for (u32 t = 0; ; t++) {
        if (t >= next) {
            procs = search(0);
            mb = scanned >> 8;
            if (!procs) next = t + 5;                       /* no UI yet */
            else if (labsfound()) { next = t + 150; wait = 5; }   /* found: look for other copies every 5 minutes */
            else { next = t + wait; wait = wait < 75 ? wait * 2 : 150; }
        } else if (!labsfound() && t % 5 == 0 && np_ == 1 && readmaps(plist[0]) == 0 && isui) {
            /* every 10 s in between: look only at memory the UI has just taken into use (where newly loaded strings
             * are; the whole search, some 2.5 s of the CPU, backs off to every 5 minutes: it is for strings that land
             * in pages the UI already had) */
            scanpid(plist[0], 0);
            if (labsfound()) { next = t + 150; wait = 5; }
        }
        int on = 0, err = 0;              /* on: the copies that read as their switch wants */
        for (int i = 0; i < nhits; ) {
            int r = labfix(hpid[i], hva[i], hlab[i]);
            if (r == -2) { err = 1; i++; continue; }
            if (r <= 0) { delhit(i); if (!nhits) { next = t + 1; wait = 5; } continue; }
            on++; i++;
        }
        char st[80]; int k = 0; st[0] = 0;
        if (err) k = scat(st, k, "error write");
        else if (on) { k = scat(st, k, "on "); k = scatn(st, k, (u32)on); }
        else if (procs) { k = scat(st, k, "waiting "); k = scatn(st, k, mb); }
        else k = scat(st, k, "noui");
        int changed = 0;
        for (int i = 0; ; i++) { if (st[i] != last[i]) { changed = 1; break; } if (!st[i]) break; }
        if (changed) { uistatus(st); for (int i = 0; i <= k; i++) last[i] = st[i]; }
        long ts[2] = {2, 0};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
}

/* S: search once, change nothing, list what was found */
int labshow(int all) {
    fd = sc(SYS_OPEN, (long)"/dev/mem", 0, 0, 0, 0);
    if (fd < 0) { out("error open /dev/mem"); return 2; }
    int procs = search(all);
    out("label: "); outn((u32)nhits); out(" found in "); outn(scanned >> 8); out(" MB of ");
    outn((u32)procs); out(all ? " processes" : " UI process(es)");
    for (int i = 0; i < nhits; i++) {
        u32 pa = 0; v2p(hpid[i], hva[i], &pa);
        int s = labstate(hpid[i], hva[i], hlab[i]);
        out("; pid "); outn((u32)hpid[i]); out(" va "); outx(hva[i]); out(" pa "); outx(pa);
        out(s == 2 ? " new" : s == 3 ? " old" : " gone");
    }
    return 0;
}
