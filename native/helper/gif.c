/* gif.c: SHUTDOWN.GIF decoded for the shutdown screen. */
#include "a7hacks.h"

/* ---- SHUTDOWN.GIF, decoded here (as the app's GifDecoder.java, which matches Pillow pixel for pixel) ----
 * The picture as the GIF's own size (sw x sh, at most SDMAXPX pixels), RGBA4444: sdcv; sdpv the one before a frame
 * whose disposal is "back to the previous"; scaled to fit 640 x 480 (nearest pixel, black around: sdxm, sdym) into
 * sdraw. */
const u8 *gd;
u32 gn;
static u32 gi;
static u32 gfirst;   /* the GIF's bytes, its length, where we read, its first block */
u32 gw;
u32 gh;
static u32 gct;
static u32 gctn;                     /* its size; its global colour table (offset, colours) */
u32 sdcvw[SDMAXPX / 2];
static u32 sdpvw[SDMAXPX / 2];
static u32 sdlut[256];   /* (word aligned: copied in bursts) */
#define sdcv ((u16 *)sdcvw)
#define sdpv ((u16 *)sdpvw)
static u8 lzsuf[4096];
static u8 lzstk[4097];
static u16 lzpre[4096];
int gdirect;                               /* a 640 x 480 GIF: sdcv is the frame itself (no scaling) */
u32 sdraw[OSDW * OSDH / 2];
static short sdxm[OSDW];
static short sdym[OSDH];
static u32 gdisp;
static u32 gdx;
static u32 gdy;
static u32 gdw;
static u32 gdh;             /* the last frame's disposal, to do before the next one, and where */
static u32 gsub;
static u32 gend;                            /* image data: bytes left in this sub-block; ended */
static u32 g16(u32 i) { return i + 1 < gn ? (u32)gd[i] | (u32)gd[i + 1] << 8 : 0; }
static void gskip(void) { while (gi < gn) { u32 n = gd[gi++]; if (!n) break; gi += n; } }   /* sub-blocks to their end */
static int gbyte(void) {                          /* the image data's next byte, -1 at its end */
    while (!gsub) {
        if (gend || gi >= gn) { gend = 1; return -1; }
        gsub = gd[gi++];
        if (!gsub) { gend = 1; return -1; }
    }
    if (gi >= gn) { gend = 1; return -1; }
    gsub--;
    return gd[gi++];
}
/* GIF's LZW, written straight into the picture: each colour index through sdlut (RGBA4444, or above 0xffff for
 * the transparent index and ones the colour table doesn't have: left as it is), the frame's FW x FH at FX, FY (its
 * rows in order, or interlaced: every 8th from 0, every 8th from 4, every 4th from 2, every 2nd from 1); what's
 * missing at its end stays as it was */
static void lzw(u32 min, u32 fx, u32 fy, u32 fw, u32 fh, int il) {
    if (min < 1 || min > 11 || !fw || !fh) return;
    static const u8 st[4] = {0, 4, 2, 1}, sp[4] = {8, 8, 4, 2};
    u32 clear = 1u << min, end = clear + 1, size = min + 1, next = clear + 2, bits = 0, datum = 0, first = 0;
    u32 left = fw * fh, x = 0, y = 0, pass = 0, xmax = fx >= gw ? 0 : fx + fw > gw ? gw - fx : fw;
    int old = -1;
    u16 *row = fy < gh ? sdcv + fy * gw + fx : 0;
    const u32 *lut = sdlut;
    for (u32 k = 0; k < clear; k++) lzsuf[k] = (u8)k;
#define LZPUT(c) do { u32 v_ = lut[c]; if (row && x < xmax && v_ < 0x10000u) row[x] = (u16)v_; left--; \
        if (++x == fw) { x = 0; if (!il) y++; else { y += sp[pass]; while (y >= fh && pass < 3) y = st[++pass]; } \
                         row = fy + y < gh && y < fh ? sdcv + (fy + y) * gw + fx : 0; } } while (0)
    while (left) {
        while (bits < size) { int b = gbyte(); if (b < 0) return; datum |= (u32)b << bits; bits += 8; }
        u32 code = datum & ((1u << size) - 1);
        datum >>= size; bits -= size;
        if (code == clear) { size = min + 1; next = clear + 2; old = -1; continue; }
        if (code == end) return;
        if (old < 0) { if (code >= clear) return; LZPUT(code); old = (int)code; first = code; continue; }
        u32 got = code, n = 0;
        if (code >= next) { lzstk[n++] = (u8)first; code = (u32)old; }    /* the one being made: old + its first */
        while (code >= clear) { if (code >= next || n >= 4096) return; lzstk[n++] = lzsuf[code]; code = lzpre[code]; }
        first = lzsuf[code]; lzstk[n++] = (u8)first;
        if (next < 4096) { lzpre[next] = (u16)old; lzsuf[next] = (u8)first; next++; if (next == 1u << size && size < 12) size++; }
        while (n && left) { u32 c = lzstk[--n]; LZPUT(c); }
        old = (int)got;
    }
#undef LZPUT
}
static u16 q4(const u8 *c) {                       /* an RGB colour (8 bits each) as opaque RGBA4444, rounded */
    return (u16)(((c[0] * 15u + 127) / 255) << 12 | ((c[1] * 15u + 127) / 255) << 8 | ((c[2] * 15u + 127) / 255) << 4 | 15);
}
/* the next frame onto sdcv; 0 when there is none */
int gstep(void) {
    if (gdisp == 2)                               /* the last one's disposal: back to transparent where it was */
        for (u32 y = gdy; y < gdy + gdh && y < gh; y++) for (u32 x = gdx; x < gdx + gdw && x < gw; x++) sdcv[y * gw + x] = 0;
    else if (gdisp == 3) for (u32 k = 0; k < (gw * gh + 1) / 2; k++) sdcvw[k] = sdpvw[k];
    gdisp = 0;
    u32 disp = 0; int trans = -1;
    while (gi < gn) {
        u32 b = gd[gi++];
        if (b == 0x21 && gi < gn) {                   /* an extension: the Graphic Control one counts */
            u32 lab = gd[gi++];
            if (lab == 0xf9 && gi + 4 < gn && gd[gi] >= 4) { disp = gd[gi + 1] >> 2 & 7; trans = gd[gi + 1] & 1 ? gd[gi + 4] : -1; }
            gskip();
            continue;
        }
        if (b != 0x2c || gi + 10 > gn) return 0;     /* 0x3b: the end (or something broken) */
        u32 fx = g16(gi), fy = g16(gi + 2), fw = g16(gi + 4), fh = g16(gi + 6), pf = gd[gi + 8];
        gi += 9;
        u32 pal = gct, n = gctn;
        if (pf & 0x80) { n = 2u << (pf & 7); pal = gi; gi += 3 * n; }
        for (u32 k = 0; k < 256; k++) sdlut[k] = k < n && (int)k != trans && pal + 3 * k + 2 < gn ? q4(gd + pal + 3 * k) : 0x10000u;
        if (gi >= gn) return 0;
        u32 min = gd[gi++];
        gsub = 0; gend = 0;
        if (disp == 3) for (u32 k = 0; k < (gw * gh + 1) / 2; k++) sdpvw[k] = sdcvw[k];
        lzw(min, fx, fy, fw, fh, (pf & 0x40) != 0);
        if (!gend) { gi += gsub; gsub = 0; gskip(); }  /* the rest of its data */
        gdisp = disp; gdx = fx; gdy = fy; gdw = fw; gdh = fh;
        return 1;
    }
    return 0;
}
/* back to before the first frame */
void greset(void) {
    for (u32 k = 0; k < (gw * gh + 1) / 2; k++) sdcvw[k] = 0;
    gi = gfirst; gdisp = 0;                       /* (not sdcuri: the decoder thread calls this too; it's the loop's) */
}
/* sdcv scaled into sdraw */
void grender(void) {
    u16 *o = (u16 *)sdraw;
    for (u32 y = 0; y < OSDH; y++) for (u32 x = 0; x < OSDW; x++)
        o[y * OSDW + x] = sdxm[x] < 0 || sdym[y] < 0 ? 0x000f : sdcv[(u32)sdym[y] * gw + (u32)sdxm[x]];
}
/* the GIF's size, colour table and frames' times (a walk through its blocks); the scaling tables. 1 if usable */
int gscan(void) {
    if (gn < 13 || gd[0] != 'G' || gd[1] != 'I' || gd[2] != 'F') return 0;
    gw = g16(6); gh = g16(8);
    if (!gw || !gh || gw * gh > SDMAXPX || gw > 4096 || gh > 4096) return 0;
    gdirect = gw == OSDW && gh == OSDH;
    u32 f = gd[10]; gi = 13; gct = 0; gctn = 0;
    if (f & 0x80) { gctn = 2u << (f & 7); gct = gi; gi += 3 * gctn; }
    gfirst = gi;
    u32 delay = 100; sdn = 0; sdloop = 0;
    while (gi < gn && sdn < SDMAXFR) {
        u32 b = gd[gi++];
        if (b == 0x21 && gi < gn) {
            u32 lab = gd[gi++];
            if (lab == 0xf9 && gi + 4 < gn && gd[gi] >= 4) { u32 cs = g16(gi + 2); delay = cs <= 1 ? 100 : cs * 10; }
            gskip();
        } else if (b == 0x2c && gi + 10 <= gn) {
            u32 pf = gd[gi + 8];
            gi += 9;
            if (pf & 0x80) gi += 3 * (2u << (pf & 7));
            gi++;                                     /* the LZW code size */
            gskip();
            sdms[sdn++] = delay; sdloop += delay; delay = 100;
        } else break;
    }
    if (!sdn) return 0;
    /* fit: the full width or the full height, centred */
    u32 dw = OSDW, dh = OSDH;
    if (gw * OSDH > gh * OSDW) dh = udiv(gh * OSDW, gw); else dw = udiv(gw * OSDH, gh);
    if (!dw) dw = 1;
    if (!dh) dh = 1;
    u32 x0 = (OSDW - dw) / 2, y0 = (OSDH - dh) / 2;
    for (u32 x = 0; x < OSDW; x++) sdxm[x] = x < x0 || x >= x0 + dw ? -1 : (short)udiv((x - x0) * gw, dw);
    for (u32 y = 0; y < OSDH; y++) sdym[y] = y < y0 || y >= y0 + dh ? -1 : (short)udiv((y - y0) * gh, dh);
    greset();
    return 1;
}
