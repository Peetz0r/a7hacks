package nl.peetz0r.a7hacks;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;

/**
 * The glyphs of our own on-screen text (the OSD loop's clock, liba7hacks.so --osd-loop) in the camera's own font,
 * for when A7HACKS.INI's font is off: Sony's text is in Univers then, and ours should be too. Univers is Sony's,
 * so it can't ship with the app (the Comic Relief glyphs do, in the helper: native/helper/toastfont.h); this renders
 * them on the camera from Android's copy (/system/fonts/UniversOTS-SJ.ttf, the same Univers as the camera UI's)
 * with Android's own text rendering, into a file in RAM that the helper reads: /mnt/wv_cache (a tmpfs anyone may
 * write, for Android's DRM cache; /android/mnt/wv_cache to the helper). Nothing goes to flash.
 *
 * The file: "A7GL", then per size (two: the LCD's and menus', the EVF's): the widest digit's advance, the digits'
 * top and bottom relative to the baseline (signed), the number of glyphs (16 bits, little endian); per glyph its
 * code point (16 bits), advance, left and top relative to the baseline (signed), width, height, then width x
 * height bytes of coverage, 0..15, rows top down. The sizes: digits as high as the Comic Relief ones (18 and 15
 * px), printable ASCII.
 */
final class OsdGlyphs {
    private OsdGlyphs() {}

    static final File FILE = new File("/mnt/wv_cache/a7hacks-univers.bin");
    static final String FONT = "/system/fonts/UniversOTS-SJ.ttf";
    /** the digits' height in pixels: the LCD's and menus' clock, the EVF's */
    static final int[] DIGIT_HEIGHT = {18, 15};

    /** Renders and writes the file (anew each time: cheap); null when done, else what went wrong. */
    static String write() {
        try {
            if (!new File(FONT).exists()) return "no " + FONT;
            Typeface tf = Typeface.createFromFile(FONT);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            out.write(new byte[] {'A', '7', 'G', 'L'});
            for (int h : DIGIT_HEIGHT) size(out, tf, h);
            File tmp = new File(FILE.getPath() + ".t");
            FileOutputStream f = new FileOutputStream(tmp);
            try {
                f.write(out.toByteArray());
            } finally {
                f.close();
            }
            tmp.setReadable(true, false);
            if (!tmp.renameTo(FILE)) return "can't rename " + tmp;
            return null;
        } catch (IOException e) {
            return e.toString();
        } catch (RuntimeException e) {
            return e.toString();
        }
    }

    /** one size, its digits DIGIT pixels high */
    private static void size(ByteArrayOutputStream out, Typeface tf, int digit) {
        Paint p = new Paint();
        p.setAntiAlias(true);
        p.setTypeface(tf);
        p.setColor(0xffffffff);
        Rect r = new Rect();
        float size = digit * 1.4f;
        for (int i = 0; i < 4; i++) {                  // the size whose digits are DIGIT high
            p.setTextSize(size);
            p.getTextBounds("0123456789", 0, 10, r);
            if (r.height() > 0) size = size * digit / r.height();
        }
        p.setTextSize(size);
        ByteArrayOutputStream glyphs = new ByteArrayOutputStream();
        int count = 0, digAdv = 0, digTop = 127, digBottom = -128;
        for (int cp = 32; cp < 127; cp++) {
            String ch = String.valueOf((char) cp);
            int adv = Math.round(p.measureText(ch));
            p.getTextBounds(ch, 0, 1, r);
            int w = r.isEmpty() ? 0 : r.width() + 2, h = r.isEmpty() ? 0 : r.height() + 2;   // a pixel to spare each side
            int x = r.left - 1, y = r.top - 1;
            byte[] cov = new byte[w * h];
            if (w > 0) {
                Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                new Canvas(b).drawText(ch, -x, -y, p);
                int[] px = new int[w * h];
                b.getPixels(px, 0, w, 0, 0, w, h);
                b.recycle();
                for (int i = 0; i < px.length; i++) cov[i] = (byte) (((px[i] >>> 24) * 15 + 127) / 255);
            }
            if (cp >= '0' && cp <= '9') {
                digAdv = Math.max(digAdv, adv);
                digTop = Math.min(digTop, r.top);
                digBottom = Math.max(digBottom, r.bottom);
            }
            le16(glyphs, cp);
            glyphs.write(Math.min(adv, 255));
            glyphs.write(x);
            glyphs.write(y);
            glyphs.write(w);
            glyphs.write(h);
            glyphs.write(cov, 0, cov.length);
            count++;
        }
        out.write(digAdv);
        out.write(digTop);
        out.write(digBottom);
        le16(out, count);
        byte[] g = glyphs.toByteArray();
        out.write(g, 0, g.length);
    }

    private static void le16(ByteArrayOutputStream o, int v) {
        o.write(v & 255);
        o.write(v >> 8 & 255);
    }
}
