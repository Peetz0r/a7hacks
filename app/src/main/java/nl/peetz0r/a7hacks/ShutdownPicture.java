package nl.peetz0r.a7hacks;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;

/**
 * The shutdown screen's picture (A7HACKS.INI shutdown): SHUTDOWN.PNG in the root of the SD card, made into what the
 * OSD loop (liba7hacks.so --osd-loop) paints into Sony's OSD at a switch-off: 640 x 480 RGBA4444, the OSD's own
 * format. A picture of another size is scaled to fit, centred, black around it; its own transparency stays (the
 * live view shows through there). Written to /mnt/wv_cache (RAM, see OsdGlyphs; /android/mnt/wv_cache to the
 * helper): "A7SD", then 640 x 480 pixels, 16 bits each, little endian, R G B A from the top nibble down, rows top
 * down. SHUTDOWN.GIF (animated) goes before SHUTDOWN.PNG: "A7SA", the frame count and each frame's time, then
 * the frames (see gif). Without either the file goes, and the loop has nothing to show.
 */
final class ShutdownPicture {
    private ShutdownPicture() {}

    static final File FILE = new File("/mnt/wv_cache/a7hacks-shutdown.bin");
    static final String NAME = "SHUTDOWN.PNG";
    static final int W = 640, H = 480;

    /** what the picture was made from last ("name length time"), null: none */
    private static String made;

    /** The card's picture (sd: its root) isn't what FILE was made from: update() would write it anew. The OSD loop
     *  has FILE mapped, so its room only comes back when the loop ends: stop it first. */
    static boolean needed(File sd) {
        String name = find(sd);
        if (name == null) return made != null || FILE.exists();
        File f = new File(sd, name);
        return !(name + " " + f.length() + " " + f.lastModified()).equals(made) || !FILE.exists();
    }

    /** SHUTDOWN.GIF's name as it is on the card, else SHUTDOWN.PNG's, else null */
    private static String find(File sd) {
        String[] names = sd.list();
        for (String want : new String[] {GIF, NAME})
            if (names != null) for (String n : names) if (n.equalsIgnoreCase(want)) return n;
        return null;
    }

    /** the room FILE may take: what /mnt/wv_cache has free (counting FILE as gone), less a quarter of it, at least 4 MB,
     *  kept free (it is the WebView scratch of Sony's Wi-Fi apps too, and has the Univers glyphs) */
    private static long budget(long old) {
        android.os.StatFs st = new android.os.StatFs(FILE.getParent());
        long bs = st.getBlockSize(), total = (long) st.getBlockCount() * bs, free = (long) st.getAvailableBlocks() * bs + old;
        return free - Math.max(4L << 20, total / 4);
    }

    /** The file from the card's SHUTDOWN.GIF, else SHUTDOWN.PNG (sd: the card's root). Returns a line for the log
     *  when something changed ("SHUTDOWN.PNG, 640x480", "no SHUTDOWN.PNG or SHUTDOWN.GIF on the SD card", or what
     *  went wrong), null when it is as it was. changed() then says whether the file itself changed. */
    static String update(File sd) {
        String name = find(sd);
        if (name == null) {
            boolean had = made != null || FILE.exists();
            FILE.delete();
            made = null;
            changed = had;
            return had ? "no " + NAME + " or " + GIF + " on the SD card" : null;
        }
        File f = new File(sd, name);
        String sig = name + " " + f.length() + " " + f.lastModified();
        if (sig.equals(made) && FILE.exists()) { changed = false; return null; }
        changed = true;
        made = sig;
        if (!f.canRead()) {                // tried again at the next look (the file system loop may come in)
            made = null;
            FILE.delete();
            return name + " is on the SD card in another case, which the camera can't open now (file system: "
                + Starter.fsStatus() + "): rename it in capitals on a PC";
        }
        long old = FILE.length();
        FILE.delete();                     // its room back once the OSD loop is gone (needed())
        String r;
        try {
            r = name.equalsIgnoreCase(GIF) ? gif(f, name, budget(old)) : png(f, name, budget(old));
        } catch (IOException e) {
            r = name + ": " + e;
        } catch (RuntimeException e) {
            r = name + ": " + e;
        } catch (OutOfMemoryError e) {
            r = name + ": too big to read";
        }
        File tmp = new File(FILE.getPath() + ".t");
        if (tmp.exists()) {                // not done: nothing half written left (tried again at the next look)
            tmp.delete();
            made = null;
        }
        return r;
    }

    /** one picture: "A7SD", the pixels */
    private static String png(File f, String name, long room) throws IOException {
        if (room < 4 + W * H * 2) return name + ": not enough room in " + FILE.getParent();
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(f.getPath(), o);
        if (o.outWidth <= 0 || o.outHeight <= 0) { FILE.delete(); return name + ": not a picture"; }
        int w = o.outWidth, h = o.outHeight, sample = 1;
        while (w / (sample * 2) >= W && h / (sample * 2) >= H) sample *= 2;     // a big one: decoded smaller
        o = new BitmapFactory.Options();
        o.inSampleSize = sample;
        Bitmap src = BitmapFactory.decodeFile(f.getPath(), o);
        if (src == null) { FILE.delete(); return name + ": can't read it"; }
        Bitmap dst = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(dst);
        c.drawColor(0xff000000);
        float s = Math.min((float) W / src.getWidth(), (float) H / src.getHeight());
        int dw = Math.round(src.getWidth() * s), dh = Math.round(src.getHeight() * s);
        Rect r = new Rect((W - dw) / 2, (H - dh) / 2, (W - dw) / 2 + dw, (H - dh) / 2 + dh);
        Paint p = new Paint(Paint.FILTER_BITMAP_FLAG);
        p.setXfermode(new android.graphics.PorterDuffXfermode(android.graphics.PorterDuff.Mode.SRC));   // its alpha as is
        c.drawBitmap(src, null, r, p);
        src.recycle();
        OutputStream out = open();
        try {
            out.write(new byte[] {'A', '7', 'S', 'D'});
            frame(out, dst, new byte[W * H * 2], new int[W * H]);
        } finally {
            out.close();
        }
        dst.recycle();
        return done(name + ", " + w + "x" + h);
    }

    /** an animation: "A7SA", the number of frames and each one's time (32 bits, little endian, ms), then the frames'
     *  pixels; at most MAX_FRAMES, and only what fits in ROOM bytes: then every k-th frame (the time stays). Android's Movie draws the frames, at the times the GIF's
     *  own frame delays say (GifDelays). */
    private static String gif(File f, String name, long room) throws IOException {
        byte[] data = readAll(f);
        int[] all = gifDelays(data);
        // as many frames as there is room for: every k-th, each taking the time of the ones left out
        int fit = (int) Math.min(MAX_FRAMES, (room - 8) / (W * H * 2 + 4));
        if (fit < 1) return name + ": not enough room in " + FILE.getParent();
        int k = (all.length + fit - 1) / fit;
        int[] delays = new int[(all.length + k - 1) / k];
        for (int i = 0; i < all.length; i++) delays[i / k] += all[i];
        android.graphics.Movie m = android.graphics.Movie.decodeByteArray(data, 0, data.length);
        if (m == null || m.width() <= 0 || m.height() <= 0 || delays.length == 0) { FILE.delete(); return name + ": can't read it"; }
        int n = delays.length;
        Bitmap dst = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(dst);
        float s = Math.min((float) W / m.width(), (float) H / m.height());
        float dx = (W - m.width() * s) / 2, dy = (H - m.height() * s) / 2;
        byte[] buf = new byte[W * H * 2];
        int[] px = new int[W * H];
        OutputStream out = open();
        int t = 0, total = 0;
        try {
            out.write(new byte[] {'A', '7', 'S', 'A'});
            le32(out, n);
            for (int i = 0; i < n; i++) { le32(out, delays[i]); total += delays[i]; }
            for (int i = 0; i < n; i++) {
                c.drawColor(0xff000000, android.graphics.PorterDuff.Mode.SRC);
                m.setTime(t);
                c.save();
                c.translate(dx, dy);
                c.scale(s, s);
                m.draw(c, 0, 0);
                c.restore();
                frame(out, dst, buf, px);
                t += delays[i];               // (frame i*k of the GIF's: the time of the ones before it)
            }
        } finally {
            out.close();
        }
        dst.recycle();
        return done(name + ", " + m.width() + "x" + m.height() + ", " + all.length + " frames, " + total / 1000.0 + " s"
            + (k > 1 ? " (every " + k + (k == 2 ? "nd" : k == 3 ? "rd" : "th") + " frame: room for " + fit + ")" : ""));
    }

    /** the GIF's frame delays in ms, one per image (its Graphic Control Extensions; 0 or 10 ms count as 100, as in
     *  browsers) */
    static int[] gifDelays(byte[] d) {
        java.util.ArrayList<Integer> l = new java.util.ArrayList<Integer>();
        if (d.length < 13 || d[0] != 'G' || d[1] != 'I' || d[2] != 'F') return new int[0];
        int i = 13, delay = 100;
        if ((d[10] & 0x80) != 0) i += 3 << ((d[10] & 7) + 1);
        while (i < d.length) {
            int b = d[i++] & 255;
            if (b == 0x21 && i < d.length) {                  // an extension: a Graphic Control one has the delay
                int label = d[i++] & 255;
                if (label == 0xf9 && i + 4 < d.length && (d[i] & 255) >= 4) {
                    int cs = (d[i + 2] & 255) | (d[i + 3] & 255) << 8;
                    delay = cs <= 1 ? 100 : cs * 10;
                }
                i = skipBlocks(d, i);
            } else if (b == 0x2c) {                           // an image: its descriptor, colour table, data
                if (i + 9 > d.length) break;
                int flags = d[i + 8] & 255;
                i += 9;
                if ((flags & 0x80) != 0) i += 3 << ((flags & 7) + 1);
                i = skipBlocks(d, i + 1);
                l.add(delay);
                delay = 100;
            } else break;                                     // 0x3b: the end (or something broken)
        }
        int[] r = new int[l.size()];
        for (int k = 0; k < r.length; k++) r[k] = l.get(k);
        return r;
    }

    private static int skipBlocks(byte[] d, int i) {
        while (i < d.length) {
            int n = d[i++] & 255;
            if (n == 0) break;
            i += n;
        }
        return i;
    }

    static final String GIF = "SHUTDOWN.GIF";
    /** the most frames kept (600 KB each, in RAM) */
    static final int MAX_FRAMES = 100;

    private static OutputStream open() throws IOException {
        return new java.io.BufferedOutputStream(new FileOutputStream(new File(FILE.getPath() + ".t")), 65536);
    }

    /** the file written (.t) in place; the line for the log, or what went wrong */
    private static String done(String line) {
        File tmp = new File(FILE.getPath() + ".t");
        tmp.setReadable(true, false);
        if (!tmp.renameTo(FILE)) return "shutdown picture: can't rename " + tmp;
        return line;
    }

    /** one 640 x 480 frame in RGBA4444 */
    private static void frame(OutputStream out, Bitmap b, byte[] buf, int[] px) throws IOException {
        b.getPixels(px, 0, W, 0, 0, W, H);
        for (int i = 0; i < px.length; i++) {
            int v = px[i], a = v >>> 24, rr = v >> 16 & 255, g = v >> 8 & 255, bl = v & 255;
            int q = n4(rr) << 12 | n4(g) << 8 | n4(bl) << 4 | n4(a);
            buf[2 * i] = (byte) q;
            buf[2 * i + 1] = (byte) (q >> 8);
        }
        out.write(buf);
    }

    private static void le32(OutputStream o, int v) throws IOException {
        o.write(v & 255); o.write(v >> 8 & 255); o.write(v >> 16 & 255); o.write(v >>> 24);
    }

    private static byte[] readAll(File f) throws IOException {
        java.io.InputStream in = new java.io.FileInputStream(f);
        try {
            java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
            return b.toByteArray();
        } finally { in.close(); }
    }

    private static boolean changed;

    /** whether the last update() changed the picture file (made, replaced or removed it) */
    static boolean changed() { return changed; }

    /** 8 bits to 4, rounded */
    private static int n4(int v) { return (v * 15 + 127) / 255; }
}
