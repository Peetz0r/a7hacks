/* ---- the pictures' colours, and making a picture (part of pics.c; no system calls, so it builds on a PC too) ----
 * Sony's orange accent turned around the colour wheel by the hue chosen in the app (A7HACKS.INI's accentcolor,
 * -999 .. 999 degrees, any whole turn being the same; 0: Sony's colours): only the warm colours (red through orange to amber), so greys, blues
 * and shading stay. Two kinds of picture follow rules of their own (generate/pics/hue.py, which does exactly the
 * same, has them too):
 *   the warnings (the empty battery, ERROR, ...)  the accent for a hue of -60 .. 0 (around Sony's orange and
 *                                                red), else pulled 30 degrees towards red (WARNING_HUE)
 *   the level's marks (tilted)                  Sony's own orange (LEVEL_HUE) for a hue of +45 .. +120 (around
 *                                                green: Sony's "level" is green), else the accent
 * Integers only (the helper has no floating point): with d = max - min of a colour's channels, its hue is a whole
 * number of 1/(60 d) of a sector, so a turn by whole degrees is exact and only the new channel is rounded. No
 * division by anything but a constant either (no divide instruction, no library): those are loops here. */
#define WARM_LO 340                       /* the warm hues: 340 .. 360 and 0 .. 70 degrees */
#define WARM_HI 70
#define WARNING_HUE (-30)
#define WARN_ACC_LO (-60)
#define WARN_ACC_HI 0
#define LEVEL_HUE 0
#define LEVEL_OWN_LO 45
#define LEVEL_OWN_HI 120
/* one colour (channels 0 .. any) with its hue changed if it is warm: kind 1 turned deg degrees, kind 2 pulled deg
 * (negative) towards red but not past it (340 .. 360 is red already, nothing goes below 0) */
static void hturn(int *r, int *g, int *b, int kind, int deg) {
    int R = *r, G = *g, B = *b;
    int mx = R > G ? (R > B ? R : B) : (G > B ? G : B), mn = R < G ? (R < B ? R : B) : (G < B ? G : B), d = mx - mn;
    if (!d) return;
    int h;
    if (mx == R) { h = G - B; if (h < 0) h += 6 * d; }
    else if (mx == G) h = 2 * d + B - R;
    else h = 4 * d + R - G;
    h *= 60;                                       /* 0 .. 360 d: degrees times d */
    if (!(h >= WARM_LO * d || h < WARM_HI * d)) return;
    if (kind == 1) { h += deg * d; while (h < 0) h += 360 * d; while (h >= 360 * d) h -= 360 * d; }
    else if (h < WARM_LO * d) { h += deg * d; if (h < 0) h = 0; }
    int sec = 0;
    while (h >= 60 * d) { h -= 60 * d; sec++; }
    int x = (h + 30) / 60;                         /* d times the part of the sector, rounded */
    int v = mx, p = mn, q = mx - x, t = mn + x;
    switch (sec) {
        case 0: *r = v; *g = t; *b = p; break;
        case 1: *r = q; *g = v; *b = p; break;
        case 2: *r = p; *g = v; *b = t; break;
        case 3: *r = p; *g = q; *b = v; break;
        case 4: *r = t; *g = p; *b = v; break;
        default: *r = v; *g = p; *b = q; break;
    }
}
static int hnorm(int h) { h %= 360; if (h < 0) h += 360; return h > 180 ? h - 360 : h; }
/* the tables RGB444 -> RGB444: the accent's, the warnings', the level's; ptabon[t] 0: that one changes nothing */
static u16 ptab[3][4096];
static u8 ptabon[3];
static int pichue;                               /* the accent's hue the tables are for (0: Sony's colours) */
static void pictabs(int hue) {
    pichue = hnorm(hue);
    int kind[3] = {0, 0, 0}, deg[3] = {0, 0, 0};
    if (pichue) {
        kind[0] = 1; deg[0] = pichue;
        if (pichue >= WARN_ACC_LO && pichue <= WARN_ACC_HI) { kind[1] = 1; deg[1] = pichue; }
        else { kind[1] = 2; deg[1] = WARNING_HUE; }
        if (pichue >= LEVEL_OWN_LO && pichue <= LEVEL_OWN_HI) { kind[2] = LEVEL_HUE ? 1 : 0; deg[2] = LEVEL_HUE; }
        else { kind[2] = 1; deg[2] = pichue; }
    }
    for (int t = 0; t < 3; t++) {
        ptabon[t] = 0;
        for (int c = 0; c < 4096; c++) {
            int r = c >> 8 & 15, g = c >> 4 & 15, b = c & 15;
            if (kind[t]) hturn(&r, &g, &b, kind[t], deg[t]);
            ptab[t][c] = (u16)(r << 8 | g << 4 | b);
            if (ptab[t][c] != c) ptabon[t] = 1;
        }
    }
}
/* an RGBA colour (bytes R, G, B, A as a little endian u32) turned like the accent: the text colours */
static u32 hturn8(u32 v) {
    if (!pichue) return v;
    int r = v & 255, g = v >> 8 & 255, b = v >> 16 & 255;
    hturn(&r, &g, &b, 1, pichue);
    return (u32)r | (u32)g << 8 | (u32)b << 16 | (v & 0xff000000u);
}

/* A picture as picpatch.h has it: _raw is its size unpacked with these flags */
#define PF_ACCENT (1u << 31)                     /* it takes the accent colour */
#define PF_WARNING (1u << 30)                    /* ... and is a warning */
#define PF_LEVEL (1u << 29)                      /* ... or the level */
#define PF_LETTERED (1u << 28)                   /* it has our lettering (its runs) */
#define PF_SIZE ((1u << 28) - 1)
#define PW_FONT 1                                /* a way of doing the pictures: our lettering, the accent colour */
#define PW_ACCENT 2
/* its table this way, or 0 */
static const u16 *pictab(u32 R, int way) {
    if (!(way & PW_ACCENT) || !(R & PF_ACCENT)) return 0;
    int t = R & PF_WARNING ? 1 : R & PF_LEVEL ? 2 : 0;
    return ptabon[t] ? ptab[t] : 0;
}
/* does it change at all this way? */
static int picchanges(u32 R, int way) { return ((way & PW_FONT) && (R & PF_LETTERED)) || pictab(R, way); }

static u8 pbuf[PIC_MAXRAW + 16], pout[PIC_MAXRAW + PIC_MAXRAW / 8 + 4096], prunb[PIC_MAXRUNS + 16];
#define PIC_MERGE_MAX 16384u                     /* pictures bigger than this (unpacked) get no shades merged */
static u8 pmrg[PIC_MERGE_MAX];
static u16 mcol[256]; static u32 mcnt[256]; static u8 mto[256], cidx[65536];
static u8 mor[64][2];                            /* the order of the pixels in an 8x8 tile (Morton): x, y */
/* how it was made (picbuild's *what) */
#define PB_FONTONLY 1                            /* our lettering in Sony's colours: known here, length and hash */
#define PB_EXACT 2                               /* in the chosen colours */
#define PB_MERGED 3                              /* ... with the least used shades merged into others, to fit */
#define PB_PADDING 4                             /* ... with black outside the picture (inside its tiles), to fit */
#define PB_KEPTFONT 5                            /* the colours didn't fit at all: our lettering in Sony's colours */

/* puts our pixels (runs, packed: u16 skip, u16 count, the pixels; ending with 0, 0) into pbuf: 0, or -1 */
static int picruns(const u8 *rz, u32 rl, u32 raw) {
    if (rl > PIC_MAXRUNS || lz_decode(rz, 0x7fffffff, prunb, (int)rl) != (int)rl) return -1;
    const u8 *q = prunb, *qe = prunb + rl;
    u32 pos = 0;
    for (;;) {
        if (q + 4 > qe) return -1;
        u32 skip = q[0] | q[1] << 8, cnt = q[2] | q[3] << 8; q += 4;
        if (!skip && !cnt) return 0;
        pos += skip;
        if ((pos + cnt) * 2 > raw || q + 2 * cnt > qe) return -1;
        for (u32 j = 0; j < cnt; j++, pos++, q += 2) { pbuf[2 * pos] = q[0]; pbuf[2 * pos + 1] = q[1]; }
    }
}
static u32 pfnv(const u8 *p, u32 n) { u32 h = 0x811c9dc5u; for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193u; return h; }
/* the least used shades merged, one more each time, until it fits room (packed into pout): the length, or 0.
 * The colours in order of use (most first, then by value); each one dropped goes to the nearest kept one (the
 * sum of the squared differences of R, G, B and alpha), on a tie the one used most. */
static int picmerge(u32 raw, u32 room) {
    if (raw > PIC_MERGE_MAX) return 0;
    int n = 0;
    for (u32 j = 0; j < raw; j += 2) {
        u16 v = (u16)(pbuf[j] | pbuf[j + 1] << 8);
        int c = -1;
        for (int m = 0; m < n; m++) if (mcol[m] == v) { c = m; break; }
        if (c < 0) { if (n == 256) return 0; mcol[n] = v; mcnt[n] = 0; c = n++; }
        mcnt[c]++;
    }
    for (int a = 1; a < n; a++)                        /* most used first, then by value */
        for (int b = a; b > 0 && (mcnt[b] > mcnt[b - 1] || (mcnt[b] == mcnt[b - 1] && mcol[b] < mcol[b - 1])); b--) {
            u16 tc = mcol[b]; mcol[b] = mcol[b - 1]; mcol[b - 1] = tc;
            u32 tn = mcnt[b]; mcnt[b] = mcnt[b - 1]; mcnt[b - 1] = tn;
        }
    for (int m = 0; m < n; m++) cidx[mcol[m]] = (u8)m;
    for (int k = n - 1; k >= 2; k--) {
        for (int j = 0; j < n; j++) {
            if (j < k) { mto[j] = (u8)j; continue; }
            int best = 0; u32 bd = 0xffffffffu;
            for (int m = 0; m < k; m++) {
                u32 dd = 0;
                for (int s = 0; s < 16; s += 4) { int e = (int)(mcol[j] >> s & 15) - (int)(mcol[m] >> s & 15); dd += (u32)(e * e); }
                if (dd < bd) { bd = dd; best = m; }
            }
            mto[j] = (u8)best;
        }
        for (u32 j = 0; j < raw; j += 2) {
            u16 v = mcol[mto[cidx[pbuf[j] | pbuf[j + 1] << 8]]];
            pmrg[j] = (u8)v; pmrg[j + 1] = (u8)(v >> 8);
        }
        int m = lz_encode(pmrg, (int)raw, pout, LZ_CHEAPEST);
        if ((u32)m <= room) return m;
    }
    return 0;
}
/* black (0x000f) where the tiles go past the picture (w x h): packed into pout if it fits room, else 0 */
static int picpad(u32 raw, u32 wh, u32 room) {
    u32 w = wh & 0xffff, h = wh >> 16, aw = (w + 7) & ~7u, ah = (h + 7) & ~7u, any = 0;
    if (aw * ah * 2 != raw || raw > PIC_MERGE_MAX) return 0;
    if (!mor[1][0]) for (int i = 0; i < 64; i++) {
        int x = 0, y = 0;
        for (int bit = 0; bit < 3; bit++) { x |= (i >> (2 * bit) & 1) << bit; y |= (i >> (2 * bit + 1) & 1) << bit; }
        mor[i][0] = (u8)x; mor[i][1] = (u8)y;
    }
    for (u32 j = 0; j < raw; j++) pmrg[j] = pbuf[j];
    for (u32 ty = 0, t = 0; ty < ah / 8; ty++)
        for (u32 tx = 0; tx < aw / 8; tx++, t++)
            for (u32 i = 0; i < 64; i++)
                if (tx * 8 + mor[i][0] >= w || ty * 8 + mor[i][1] >= h) { pmrg[2 * (t * 64 + i)] = 0x0f; pmrg[2 * (t * 64 + i) + 1] = 0; any = 1; }
    if (!any) return 0;
    int m = lz_encode(pmrg, (int)raw, pout, LZ_CHEAPEST);
    return (u32)m <= room ? m : 0;
}
/* a picture made the way way (PW_FONT, PW_ACCENT) into pout, from orig (Sony's, packed, room bytes): R its _raw,
 * wh its size, rz/rl our pixels, fnlen/fnew its font only way. Returns the packed length (*what: how it was made,
 * PB_*), 0 if it stays Sony's this way (nothing to change, or the colours don't fit and there is no lettering),
 * -1 if something isn't as expected. pbuf holds it unpacked (pmrg if merged or padded). */
static int picbuild(const u8 *orig, u32 room, u32 R, u32 wh, const u8 *rz, u32 rl, u32 fnlen, u32 fnew, int way, int *what) {
    u32 raw = R & PF_SIZE;
    const u16 *tab = pictab(R, way);
    int font = (way & PW_FONT) && (R & PF_LETTERED);
    if (!font && !tab) return 0;
    if (raw > PIC_MAXRAW || lz_decode(orig, (int)room, pbuf, (int)raw) != (int)raw) return -1;
    for (u32 j = 0; j + 1 < raw; j += 2) if (!(pbuf[j] & 15)) pbuf[j] = pbuf[j + 1] = 0;   /* clear: transparent, colour 0 */
    if (font && picruns(rz, rl, raw) < 0) return -1;
    if (!tab) {                                    /* Sony's colours: known here */
        int n = lz_encode(pbuf, (int)raw, pout, (int)(fnlen >> 30));   /* how: LZ_CHEAPEST, LZ_QUICK, LZ_MEDIUM */
        if ((u32)n != (fnlen & 0x3fffffffu) || pfnv(pout, (u32)n) != fnew) return -1;
        *what = PB_FONTONLY; return n;
    }
    for (u32 j = 0; j + 1 < raw; j += 2) {
        u32 a = pbuf[j] & 15;
        if (!a) continue;
        u32 c = tab[(pbuf[j] | (u32)pbuf[j + 1] << 8) >> 4];
        pbuf[j] = (u8)((c & 15) << 4 | a); pbuf[j + 1] = (u8)(c >> 4);
    }
    static const int hows[3] = {LZ_QUICK, LZ_MEDIUM, LZ_CHEAPEST};
    for (int h = 0; h < 3; h++) {
        int n = lz_encode(pbuf, (int)raw, pout, hows[h]);
        if ((u32)n <= room) { *what = PB_EXACT; return n; }
    }
    int n = picmerge(raw, room);
    if (n > 0) { *what = PB_MERGED; return n; }
    n = picpad(raw, wh, room);
    if (n > 0) { *what = PB_PADDING; return n; }
    if (!font) return 0;
    n = picbuild(orig, room, R, wh, rz, rl, fnlen, fnew, way & ~PW_ACCENT, what);
    if (n > 0) *what = PB_KEPTFONT;
    return n;
}
