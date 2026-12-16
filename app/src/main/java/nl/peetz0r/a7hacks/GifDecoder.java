package nl.peetz0r.a7hacks;

import java.io.ByteArrayOutputStream;
import java.io.IOException;

/**
 * A GIF's frames, as whole pictures (ARGB, the GIF's own size), for the shutdown screen (ShutdownPicture). Our own
 * because Android's Movie on the camera can't read every GIF (one from gif.ski: "can't read it", 2026-12-16). Handles
 * the global and local colour tables, transparency, interlacing and the frame disposal methods (none/keep, back to
 * transparent, back to the previous picture); frame delays as gifDelays: 0 or 10 ms count as 100 (as in browsers).
 * Pure Java, so it can be tested on a PC.
 */
final class GifDecoder {
    private GifDecoder() {}

    interface Sink {
        /** frame INDEX: the whole picture (W x H, ARGB, rows top down; don't keep it), shown for DELAY ms */
        void frame(int index, int[] argb, int w, int h, int delay) throws IOException;
    }

    /** the picture's size, {width, height}, or null if D isn't a GIF */
    static int[] size(byte[] d) {
        if (d.length < 13 || d[0] != 'G' || d[1] != 'I' || d[2] != 'F') return null;
        return new int[] {u16(d, 6), u16(d, 8)};
    }

    /** every frame of D to SINK, in order; how many. IOException: not a GIF, or broken before the first frame */
    static int decode(byte[] d, Sink sink) throws IOException {
        int[] sz = size(d);
        if (sz == null || sz[0] <= 0 || sz[1] <= 0) throw new IOException("not a GIF");
        int sw = sz[0], sh = sz[1], flags = d[10] & 255, i = 13;
        int[] gct = null;
        if ((flags & 0x80) != 0) { int n = 2 << (flags & 7); gct = palette(d, i, n); i += 3 * n; }
        int[] canvas = new int[sw * sh], prev = null;
        int delay = 100, disposal = 0, trans = -1, index = 0;
        while (i < d.length) {
            int b = d[i++] & 255;
            if (b == 0x21 && i < d.length) {                       // an extension: the Graphic Control one counts
                int label = d[i++] & 255;
                if (label == 0xf9 && i + 4 < d.length && (d[i] & 255) >= 4) {
                    int pk = d[i + 1] & 255, cs = u16(d, i + 2);
                    disposal = pk >> 2 & 7;
                    delay = cs <= 1 ? 100 : cs * 10;
                    trans = (pk & 1) != 0 ? d[i + 4] & 255 : -1;
                }
                i = skipBlocks(d, i);
            } else if (b == 0x2c) {                                // an image
                if (i + 10 > d.length) break;
                int fx = u16(d, i), fy = u16(d, i + 2), fw = u16(d, i + 4), fh = u16(d, i + 6), pf = d[i + 8] & 255;
                i += 9;
                int[] pal = gct;
                if ((pf & 0x80) != 0) { int n = 2 << (pf & 7); pal = palette(d, i, n); i += 3 * n; }
                if (i >= d.length) break;
                int min = d[i++] & 255;
                ByteArrayOutputStream data = new ByteArrayOutputStream();
                while (i < d.length) {
                    int n = d[i++] & 255;
                    if (n == 0) break;
                    data.write(d, i, Math.min(n, d.length - i));
                    i += n;
                }
                if (disposal == 3) prev = canvas.clone();
                byte[] px = lzw(data.toByteArray(), min, fw * fh);
                int[] rows = rowOrder(fh, (pf & 0x40) != 0);
                for (int r = 0; r < fh; r++) {
                    int y = fy + rows[r];
                    if (y < 0 || y >= sh) continue;
                    for (int x = 0; x < fw; x++) {
                        int cx = fx + x, c = px[r * fw + x] & 255;
                        if (cx < 0 || cx >= sw || c == trans || pal == null || c >= pal.length) continue;
                        canvas[y * sw + cx] = pal[c];
                    }
                }
                sink.frame(index++, canvas, sw, sh, delay);
                if (disposal == 2) {                               // back to transparent, where this frame was
                    for (int y = Math.max(fy, 0); y < Math.min(fy + fh, sh); y++)
                        for (int x = Math.max(fx, 0); x < Math.min(fx + fw, sw); x++) canvas[y * sw + x] = 0;
                } else if (disposal == 3 && prev != null) System.arraycopy(prev, 0, canvas, 0, canvas.length);
                delay = 100; disposal = 0; trans = -1;
            } else break;                                          // 0x3b: the end (or something broken)
        }
        if (index == 0) throw new IOException("no frames");
        return index;
    }

    /** row r of the image data is picture row rows[r]: in order, or interlaced (every 8th from 0, every 8th from 4,
     *  every 4th from 2, every 2nd from 1) */
    private static int[] rowOrder(int h, boolean interlaced) {
        int[] r = new int[h];
        if (!interlaced) { for (int k = 0; k < h; k++) r[k] = k; return r; }
        int k = 0;
        int[][] passes = {{0, 8}, {4, 8}, {2, 4}, {1, 2}};
        for (int[] p : passes) for (int y = p[0]; y < h; y += p[1]) r[k++] = y;
        return r;
    }

    /** N colours (r, g, b) at I as opaque ARGB */
    private static int[] palette(byte[] d, int i, int n) {
        int[] p = new int[n];
        for (int k = 0; k < n && i + 3 * k + 2 < d.length; k++)
            p[k] = 0xff000000 | (d[i + 3 * k] & 255) << 16 | (d[i + 3 * k + 1] & 255) << 8 | (d[i + 3 * k + 2] & 255);
        return p;
    }

    /** GIF's LZW: the image's NPIX colour indices (what's missing at the end stays 0) */
    static byte[] lzw(byte[] in, int min, int npix) {
        byte[] out = new byte[npix];
        if (min < 1 || min > 11) return out;
        int clear = 1 << min, end = clear + 1, size = min + 1, next = clear + 2;
        short[] prefix = new short[4096];
        byte[] suffix = new byte[4096], stack = new byte[4097];
        for (int k = 0; k < clear; k++) suffix[k] = (byte) k;
        int op = 0, pos = 0, bits = 0, datum = 0, old = -1, first = 0;
        while (op < npix) {
            while (bits < size) {
                if (pos >= in.length) return out;
                datum |= (in[pos++] & 255) << bits;
                bits += 8;
            }
            int code = datum & ((1 << size) - 1);
            datum >>>= size;
            bits -= size;
            if (code == clear) { size = min + 1; next = clear + 2; old = -1; continue; }
            if (code == end) break;
            if (old == -1) {
                if (code >= clear) return out;                     // broken: nothing to go on from
                out[op++] = suffix[code];
                old = first = code;
                continue;
            }
            int got = code, sp = 0;
            if (code >= next) { stack[sp++] = (byte) first; code = old; }   // the one being made: old + its first
            while (code >= clear) {
                if (code >= next || sp >= 4096) return out;        // broken
                stack[sp++] = suffix[code];
                code = prefix[code];
            }
            first = suffix[code] & 255;
            stack[sp++] = (byte) first;
            if (next < 4096) {
                prefix[next] = (short) old;
                suffix[next] = (byte) first;
                next++;
                if (next == 1 << size && size < 12) size++;
            }
            while (sp > 0 && op < npix) out[op++] = stack[--sp];
            old = got;
        }
        return out;
    }

    private static int skipBlocks(byte[] d, int i) {
        while (i < d.length) {
            int n = d[i++] & 255;
            if (n == 0) break;
            i += n;
        }
        return i;
    }

    private static int u16(byte[] d, int i) { return (d[i] & 255) | (d[i + 1] & 255) << 8; }
}
