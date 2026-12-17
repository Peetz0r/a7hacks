/* text.c: our own text on Sony's OSD: the toast font (toastfont.h, or the app's Univers) and drawing with it. */
#include "a7hacks.h"

/* ---- our own text on Sony's OSD (the clock, toasts) ----
 * Text from toastfont.h (gen.py toast: Comic Relief Bold, 4-bit coverage), drawn into a box of our own design:
 * grey at alpha 6/15 (40 %) behind white at alpha 11/15 (times the glyph's coverage), each pixel blended over Sony's
 * ("over", straight alpha). Sony repaints a whole OSD buffer at each redraw and flips to it 20-45 ms later; we
 * look for damage every ~1 ms and paint the box again into that buffer (--toast-test: a 240x60 box takes
 * 2-7 ms, which mostly beats the flip). */
#include "toastfont.h"
static u16 fr[226];                       /* fr[a] = 65536 / a: the blend's division as a multiplication */
/* S over D (RGBA4444), straight alpha, with fr */
u16 overf(u16 s, u16 d) {
    u32 as = s & 15, ad = d & 15, ao = as * 15 + ad * (15 - as);
    if (!ao) return 0;
    if (!fr[1]) for (u32 a = 1; a < 226; a++) fr[a] = (u16)(a == 1 ? 65535 : udiv(65536 + a / 2, a));
    u16 o = (u16)((ao + 7) / 15);
    for (int sh = 4; sh <= 12; sh += 4) {
        u32 c = ((s >> sh & 15) * as * 15 + (d >> sh & 15) * ad * (15 - as)) * fr[ao] + 32768;
        o |= (u16)((c >> 16 > 15 ? 15 : c >> 16) << sh);
    }
    return o;
}
/* a size of toastfont.h: TF (22 px, the LCD and menus), TS (18 px, the EVF's top bar) */
const struct tffont tfbig = {tf_glyph, TF_COUNT, tf_px, TF_DIGIT_ADV, TF_DIGIT_TOP, TF_DIGIT_BOTTOM};
const struct tffont tfsmall = {ts_glyph, TS_COUNT, ts_px, TS_DIGIT_ADV, TS_DIGIT_TOP, TS_DIGIT_BOTTOM};
/* Univers, for when A7HACKS.INI's font is off (Sony's text is in Univers then): the app renders it on the camera
 * from Android's copy (OsdGlyphs.java; Sony's font can't ship with us) into a file in RAM, read here at the loop's
 * start: "A7GL", then per size (the LCD's, the EVF's) the widest digit's advance, the digits' top and bottom
 * (signed), the glyph count (16 bits LE); per glyph code point (16 bits LE), advance, left, top (signed), width,
 * height, width x height coverage bytes (0..15). Everything checked; anything off: Comic Relief. */
#define UNIVFILE "/android/mnt/wv_cache/a7hacks-univers.bin"
static u8 univbuf[65536];
static struct tfglyph univg[2][128];
struct tffont univ[2];
int univload(void) {
    int f = sc(SYS_OPEN, (long)UNIVFILE, 0, 0, 0, 0);
    if (f < 0) return 0;
    int n = 0, r;
    while (n < (int)sizeof univbuf && (r = sc(SYS_READ, f, (long)(univbuf + n), (long)sizeof univbuf - n, 0, 0)) > 0) n += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (n < 4 || n >= (int)sizeof univbuf || univbuf[0] != 'A' || univbuf[1] != '7' || univbuf[2] != 'G' || univbuf[3] != 'L') return 0;
    int p = 4;
    for (int k = 0; k < 2; k++) {
        if (p + 5 > n) return 0;
        int adv = univbuf[p], top = (signed char)univbuf[p + 1], bottom = (signed char)univbuf[p + 2], cnt = univbuf[p + 3] | univbuf[p + 4] << 8;
        p += 5;
        if (!cnt || cnt > 128 || !adv || top >= bottom) return 0;
        for (int i = 0; i < cnt; i++) {
            if (p + 7 > n) return 0;
            struct tfglyph *g = &univg[k][i];
            g->cp = (unsigned short)(univbuf[p] | univbuf[p + 1] << 8); g->adv = univbuf[p + 2];
            g->x = (signed char)univbuf[p + 3]; g->y = (signed char)univbuf[p + 4]; g->w = univbuf[p + 5]; g->h = univbuf[p + 6];
            p += 7;
            g->off = (unsigned)p;
            u32 len = (u32)g->w * g->h;
            if (len > (u32)(n - p)) return 0;
            for (u32 j = 0; j < len; j++) if (univbuf[p + j] > 15) return 0;
            p += (int)len;
        }
        univ[k].g = univg[k]; univ[k].n = cnt; univ[k].px = univbuf; univ[k].digadv = adv; univ[k].digtop = top; univ[k].digbottom = bottom;
    }
    return p == n;
}
static int tfindex(const struct tffont *f, u32 cp) { for (int i = 0; i < f->n; i++) if (f->g[i].cp == cp) return i; return -1; }
/* TEXT (ASCII) in font F into SRC (w x h, RGBA4444 per pixel, 0 = nothing) at pen X, baseline Y, white at alpha
 * A/15 times the coverage, over what is there; digits in cells of the widest digit. The pen after it. */
int tftext(const struct tffont *f, u16 *src, int w, int h, int x, int y, u32 a, const char *text) {
    for (const char *c = text; *c; c++) {
        int g = tfindex(f, (u8)*c);
        if (g < 0) continue;
        const struct tfglyph *G = &f->g[g];
        int dig = *c >= '0' && *c <= '9', gx = x + G->x + (dig ? (f->digadv - G->adv) / 2 : 0);
        for (int r = 0; r < G->h; r++) for (int k = 0; k < G->w; k++) {
            int px = gx + k, py = y + G->y + r;
            u32 cov = f->px[G->off + (u32)(r * G->w + k)];
            if (px < 0 || py < 0 || px >= w || py >= h || !cov) continue;
            u16 white = (u16)(0xfff0 | udiv(a * cov + 7, 15));
            src[py * w + px] = overf(white, src[py * w + px]);
        }
        x += dig ? f->digadv : G->adv;
    }
    return x;
}
int tfwidth(const struct tffont *f, const char *text) {
    int x = 0;
    for (const char *c = text; *c; c++) { int g = tfindex(f, (u8)*c); if (g >= 0) x += *c >= '0' && *c <= '9' ? f->digadv : f->g[g].adv; }
    return x;
}
