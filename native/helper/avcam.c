/* avcam.c: av-cam's memory (the camera's image processing, in RAM from 0x83541000): the manual lens block for EXIF
 * (--lens-read, --lens-write) and ISO AUTO's focal length (--exposure-patcher, --exposure-restore). */
#include "a7hacks.h"

/* physical addresses (av-cam is loaded at 0x83541000) */
#define BLOCK 0x83f22c10u   /* av-cam settings + 0x5ac */
#define BLEN 0x60           /* u32 state, name[0x41], pad[3], 6 x u32 */
#define NAME 4
#define NAMELEN 0x41
#define NUMS 0x48

struct sig { u32 addr; int n; const u8 *bytes; };
/* command 0x4102 handler (stores into the block) */
static const u8 sig1[] = {0x38,0xb5,0x04,0x46,0x36,0x4d,0x41,0x22,0x03,0x7a,0x04,0xf1,0x09,0x01,0x7d,0x44,
                          0x05,0xf5,0xb6,0x60,0xc5,0xf8,0xac,0x35,0x27,0xf2,0x8e,0xec,0x94,0xf8,0x4b,0x20};
/* capture setup (reads the block) */
static const u8 sig2[] = {0xd3,0xf8,0xf8,0x25,0x00,0x92,0x03,0xf5,0xb6,0x62,0xd3,0xf8,0xac,0x15,0xd3,0xf8,
                          0xf4,0x35,0x15,0xf3,0x06,0xfb,0x07,0xa8};
/* EXIF builder: "use the manual lens info?" */
static const u8 sig3[] = {0x08,0xb5,0xcd,0xf7,0xd9,0xf2,0x60,0xb1,0xcd,0xf7,0x0e,0xf3,0x02,0x28,0x07,0xdc,
                          0xf4,0xf4,0x6a,0xfe,0xa0,0xf1,0x01,0x03,0x58,0x42,0x40,0xeb,0x03,0x00,0x08,0xbd};
static const struct sig sigs[] = {
    {0x837cf924u, sizeof sig1, sig1}, {0x83827560u, sizeof sig2, sig2}, {0x83b3cb08u, sizeof sig3, sig3},
};

static int sane(const u8 *b) {
    if (rd32(b) > 1) return 0;
    int nul = 0;
    for (int i = 0; i < NAMELEN; i++) if (!b[NAME + i]) { nul = 1; break; }
    if (!nul) return 0;
    for (int k = 1; k < 6; k += 2) {                 /* the three denominators */
        u32 d = rd32(b + NUMS + 4 * k);
        if (d == 0 || d > 100000) return 0;
    }
    return 1;
}

static void show(const u8 *b) {
    out(" state="); outn(rd32(b));
    out(" focal="); outn(rd32(b + NUMS)); out("/"); outn(rd32(b + NUMS + 4));
    out(" f="); outn(rd32(b + NUMS + 8)); out("/"); outn(rd32(b + NUMS + 12));
    out(" fmin="); outn(rd32(b + NUMS + 16)); out("/"); outn(rd32(b + NUMS + 20));
    out(" name=\""); int n = 0; while (n < NAMELEN - 1 && b[NAME + n]) n++;
    outb(b + NAME, n); out("\"");
}

#define SITE 0x83775b96u       /* "bl 0x1e2f98" in the exposure code's lens update */
#define MAILBOX 0x83774ef6u    /* alignment padding after a "bx lr" */
static const u8 site_orig[] = {0xae,0xf7,0xff,0xf9};
static const u8 site_patch[] = {0x3f,0xf8,0xa2,0x0c};        /* ldrh.w r0, [pc, #-0xca2] -> MAILBOX */
static const u8 mailbox_orig[] = {0x00,0xbf};
static const u8 ctx1[] = {0xe3,0x58,0x1a,0x70,0xba,0xf0,0xf5,0xff};   /* 8 bytes before SITE */
static const u8 ctx2[] = {0x06,0xf0,0x93,0xf9};                       /* 4 bytes after SITE */
static const u8 ctx3[] = {0x12,0x88,0x1a,0x80,0x70,0x47};             /* 6 bytes before MAILBOX */
static const u8 ctx4[] = {0x9a,0x48,0x88,0x00,0xa2,0x48,0x88,0x00};   /* 8 bytes after MAILBOX */

int checksigs(void) {
    u8 buf[64];
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) {
        if (pread_(sigs[i].addr, buf, sigs[i].n) < 0) return -1;
        if (!same(buf, sigs[i].bytes, sigs[i].n)) return 0;
    }
    return 1;
}

static void exstatus(const char *s) { statusto(EXSTATUS, EXSTATUS ".t", s); }

/* SteadyShot focal length from the sampler's bk.elf output ("... data:\n1C,00,"), 0 if unavailable */
u32 steadyshot(void) {
    char t[256];
    int f = sc(SYS_OPEN, (long)SSFILE, 0, 0, 0, 0);
    if (f < 0) return 0;
    int n = sc(SYS_READ, f, (long)t, sizeof t - 1, 0, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (n <= 0) return 0;
    while (n > 0 && (t[n - 1] == '\n' || t[n - 1] == '\r' || t[n - 1] == ' ' || t[n - 1] == '\t')) n--;
    int s = n;
    while (s > 0 && t[s - 1] != '\n' && t[s - 1] != ' ' && t[s - 1] != '\t') s--;
    /* expect "LO,HI," or "LO,HI" */
    if (n - s < 5 || t[s + 2] != ',') return 0;
    int a = hexv(t[s]), b = hexv(t[s + 1]), c = hexv(t[s + 3]), d = hexv(t[s + 4]);
    if (a < 0 || b < 0 || c < 0 || d < 0) return 0;
    u32 v = (u32)((c << 4 | d) << 8 | (a << 4 | b));
    return v < 10000 ? v : 0;
}

/* The camera empties the lens block when it wakes up (libObj's SeqSetExifInfo: state 0, name "----", focal length 0),
 * and the app looks only every 10 s: put back what was in it. A block switched off by the app keeps its name and
 * numbers, so that one stays off. Only for the loop: checksigs passed. */
static void keepblock(void) {
    static u8 good[BLEN];                            /* the block as last seen switched on; state 0: none */
    u8 b[BLEN];
    if (pread_(BLOCK, b, BLEN) < 0 || !sane(b)) return;
    if (rd32(b)) { for (int i = 0; i < BLEN; i++) good[i] = b[i]; return; }
    static const u8 none[] = {'-', '-', '-', '-', 0};
    if (!same(b + NAME, none, 5) || rd32(b + NUMS)) { wr32(good, 0); return; }
    if (!rd32(good)) return;
    /* contents first, then switch it on */
    if (pwrite_(BLOCK + 4, good + 4, BLEN - 4) >= 0) pwrite_(BLOCK, good, 4);
}

/* keep: run forever (--exposure-patcher); 0: put the camera's own back and end (--exposure-restore), as the
 * patcher does with the manuallens switch off */
int exposure(int keep) {
    swread();
    int off = !keep || !(sw & SW_LENS);
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (memfd < 0) { exstatus("error open /dev/mem"); out("error open /dev/mem"); return 2; }
    int ok = checksigs();
    u8 b1[8], b2[6], b3[8], b4[4];
    if (ok > 0) {
        if (pread_(SITE - 8, b1, 8) < 0 || pread_(SITE + 4, b4, 4) < 0 ||
            pread_(MAILBOX - 6, b2, 6) < 0 || pread_(MAILBOX + 2, b3, 8) < 0) ok = -1;
        else if (!same(b1, ctx1, 8) || !same(b4, ctx2, 4) || !same(b2, ctx3, 6) || !same(b3, ctx4, 8)) ok = 0;
    }
    if (ok < 0) { exstatus("error read"); out("error read"); return 2; }
    if (!ok) { exstatus("badsig"); out("badsig"); return 3; }
    char last[24]; last[0] = 0;
    for (;;) {
        u8 site[4], mbx[2], mnt[4];
        if (pread_(SITE, site, 4) < 0 || pread_(MAILBOX, mbx, 2) < 0 || pread_(MOUNT, mnt, 4) < 0) {
            exstatus("error read"); out("error read"); return 2;
        }
        int patched = same(site, site_patch, 4);
        if (!patched && !same(site, site_orig, 4)) { exstatus("badsite"); out("badsite"); return 3; }
        u32 mm = steadyshot();
        int lens = rd32(mnt) != 0;
        u32 want = (!off && !lens && mm > 0) ? mm : 0;
        char st[24]; int k = 0;
        if (want) {
            u8 v[2] = {(u8)want, (u8)(want >> 8)};
            if (!same(mbx, v, 2) && pwrite_(MAILBOX, v, 2) < 0) { exstatus("error write"); out("error write"); return 2; }
            if (!patched && pwrite_(SITE, site_patch, 4) < 0) { exstatus("error write"); out("error write"); return 2; }
            const char *p = "on "; while (*p) st[k++] = *p++;
            char d[12];
            for (const char *s = dstr(want, d); *s; ) st[k++] = *s++;
        } else {
            if (patched && pwrite_(SITE, site_orig, 4) < 0) { exstatus("error write"); out("error write"); return 2; }
            if (!same(mbx, mailbox_orig, 2) && pwrite_(MAILBOX, mailbox_orig, 2) < 0) { exstatus("error write"); out("error write"); return 2; }
            const char *p = lens ? "lens" : "off"; while (*p) st[k++] = *p++;
        }
        st[k] = 0;
        int changed = 0;
        for (int i = 0; ; i++) { if (st[i] != last[i]) { changed = 1; break; } if (!st[i]) break; }
        if (changed) { exstatus(st); for (int i = 0; i <= k; i++) last[i] = st[i]; }
        if (off) { out(st); return 0; }
        keepblock();
        long ts[2] = {0, 250000000};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
}

/* --lens-read id, --lens-write id 0|1 ... (m: R, L): the manual lens block (see the top of a7hacks.c) */
int lens(int argc, char **argv, char m) {
    memfd = sc(SYS_OPEN, (long)"/dev/mem", m == 'L' ? 2 : 0, 0, 0, 0);
    if (memfd < 0) { out("error open /dev/mem"); return 2; }
    u8 buf[64];
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) {
        if (pread_(sigs[i].addr, buf, sigs[i].n) < 0) { out("error read"); return 2; }
        for (int k = 0; k < sigs[i].n; k++) if (buf[k] != sigs[i].bytes[k]) { out("badsig"); return 3; }
    }
    u8 cur[BLEN];
    if (pread_(BLOCK, cur, BLEN) < 0) { out("error read"); return 2; }
    if (!sane(cur)) { out("badblk"); show(cur); return 3; }
    if (m == 'R') { out("block"); show(cur); return 0; }

    u32 st;
    if (argc < 4 || !dec(argv[3], &st) || st > 1) { out("error args"); return 1; }
    if (st == 0) {
        if (rd32(cur) == 0) { out("off"); return 0; }
        u8 z[4] = {0, 0, 0, 0};
        if (pwrite_(BLOCK, z, 4) < 0) { out("error write"); return 2; }
        out("disabled"); return 0;
    }
    if (argc < 10) { out("error args"); return 1; }
    u8 nb[BLEN];
    for (int i = 0; i < BLEN; i++) nb[i] = cur[i];
    for (int i = 0; i < 6; i++) {
        u32 v;
        if (!dec(argv[4 + i], &v)) { out("error args"); return 1; }
        wr32(nb + NUMS + 4 * i, v);
    }
    for (int k = 1; k < 6; k += 2) if (rd32(nb + NUMS + 4 * k) == 0) { out("error zero denominator"); return 1; }
    for (int i = 0; i < NAMELEN; i++) nb[NAME + i] = 0;
    if (argc > 10) {
        const char *h = argv[10]; int n = 0;
        while (h[0] && h[1] && n < NAMELEN - 1) {
            int a = hexv(h[0]), c = hexv(h[1]);
            if (a < 0 || c < 0) { out("error name"); return 1; }
            nb[NAME + n++] = (u8)(a << 4 | c); h += 2;
        }
    }
    wr32(nb, 1);
    int same = 1;
    for (int i = 0; i < BLEN; i++) if (nb[i] != cur[i]) { same = 0; break; }
    if (same) { out("same"); return 0; }
    /* contents first, then switch it on */
    if (pwrite_(BLOCK + 4, nb + 4, BLEN - 4) < 0 || pwrite_(BLOCK, nb, 4) < 0) { out("error write"); return 2; }
    u8 chk[BLEN];
    if (pread_(BLOCK, chk, BLEN) < 0) { out("error read"); return 2; }
    for (int i = 0; i < BLEN; i++) if (chk[i] != nb[i]) { out("error verify"); return 2; }
    out("written"); show(nb);
    return 0;
}
