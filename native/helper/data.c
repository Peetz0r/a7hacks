/* data.c: the data file, liba7data.so: the arrays of picpatch.h and fontpatch.h (our pixels, the fonts' new bytes,
 * and the tables to find them by: about 4.4 MB), which both binaries (this one and liba7research.so) would otherwise
 * carry each. Built from native/data/ (see data.ld there) and installed next to us: the app's library folder (the
 * tests' fake camera: /test). Its parts are mapped read only at fixed addresses (PICDATA, FONTDATA), so the
 * headers' arrays are constant addresses, which the tables in font.c and pics.c take as they are. Like our own
 * code, nothing of it is read until it is used: its pages come from flash as they are needed.
 * Each part's first 16 bytes are its ID (a hash of the rest), used only if both are the ones our headers have (the
 * same gen.py run). Without them (no file, another build's, or the addresses taken) havedata stays 0: the modes
 * that need the data (the UI patcher and --font-restore; the research modes for the fonts and pictures) end with
 * "error data file" before they look at any of it. */
#include "a7hacks.h"
#include "picpatch.h"
#include "fontpatch.h"

int havedata;
static u32 seglo[4], seghi[4];       /* what we mapped */
static int nseg;
static int mapped(u32 a, u32 n) { for (int i = 0; i < nseg; i++) if (a >= seglo[i] && a + n <= seghi[i]) return 1; return 0; }

/* maps liba7data.so's parts (its PT_LOAD program headers) where they belong: 1 = the data is there (havedata) */
int dataopen(void) {
    char p[160];
    long n = sc(SYS_READLINK, (long)"/proc/self/exe", (long)p, sizeof p - 16, 0, 0);
    if (n <= 0 || n >= (long)sizeof p - 16) return 0;
    while (n > 0 && p[n - 1] != '/') n--;
    for (const char *s = "liba7data.so"; *s; ) p[n++] = *s++;
    p[n] = 0;
    int f = sc(SYS_OPEN, (long)p, 0, 0, 0, 0);
    if (f < 0) return 0;
    static u8 h[52 + 8 * 32];            /* the ELF header and up to 8 program headers after it */
    int r = sc(SYS_READ, f, (long)h, sizeof h, 0, 0), ok = 0;
    u32 phoff = rd32(h + 28), phn = h[44] | h[45] << 8;
    if (r >= 52 && same(h, "\177ELF\1\1", 6) && (h[42] | h[43] << 8) == 32 && phn <= 8 && phoff + phn * 32 <= (u32)r) {
        ok = 1;
        for (u32 i = 0; i < phn && ok; i++) {
            const u8 *ph = h + phoff + 32 * i;
            if (rd32(ph) != 1) continue;     /* PT_LOAD */
            u32 off = rd32(ph + 4), va = rd32(ph + 8), fsz = rd32(ph + 16), msz = rd32(ph + 20);
            u32 at = va & ~0xfffu, len = msz + (va & 0xfff);
            if (nseg == 4 || (off & 0xfff) != (va & 0xfff) || fsz != msz) { ok = 0; break; }
            /* at that address or not at all (no MAP_FIXED: whatever is there already stays) */
            long a = sc6(SYS_MMAP2, (long)at, (long)len, 1 /* PROT_READ */, 2 /* MAP_PRIVATE */, f, (long)(off >> 12));
            if ((u32)a != at) {
                if ((u32)a < 0xfffff001u) sc(SYS_MUNMAP, a, (long)len, 0, 0, 0);
                ok = 0; break;
            }
            seglo[nseg] = at; seghi[nseg] = at + len; nseg++;
        }
    }
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    ok = ok && mapped(PICDATA, 16) && mapped(FONTDATA, 16) &&
         same((const void *)PICDATA, PICDATA_ID, 16) && same((const void *)FONTDATA, FONTDATA_ID, 16);
    if (!ok) { for (int i = 0; i < nseg; i++) sc(SYS_MUNMAP, (long)seglo[i], (long)(seghi[i] - seglo[i]), 0, 0, 0); nseg = 0; }
    return havedata = ok;
}
