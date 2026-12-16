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
 * helper blends it over Sony's OSD as it was at the switch-off; under both, the live view). Written to /mnt/wv_cache (RAM, see OsdGlyphs; /android/mnt/wv_cache to the
 * helper): "A7SD", then 640 x 480 pixels, 16 bits each, little endian, R G B A from the top nibble down, rows top
 * down. SHUTDOWN.GIF (animated) goes before SHUTDOWN.PNG: "A7SG" and the GIF as it is, decoded by the helper
 * (see gif). Without either the file goes, and the loop has nothing to show.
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
        if (!FILE.exists()) return false;  // nothing mapped (and a picture that couldn't be read doesn't restart it)
        String name = find(sd);
        if (name == null) return true;
        File f = new File(sd, name);
        return !(name + " " + f.length() + " " + f.lastModified()).equals(made);
    }

    /** SHUTDOWN.GIF's name as it is on the card, else SHUTDOWN.PNG's, else null */
    private static String find(File sd) {
        String[] names = sd.list();
        for (String want : new String[] {GIF, NAME})
            if (names != null) for (String n : names) if (n.equalsIgnoreCase(want)) return n;
        return null;
    }

    /** the room FILE may take: at most MAX_BYTES (it is RAM that nothing else can use: /mnt/wv_cache is a tmpfs, and
     *  the camera has no swap; 24 MB of frames left too little for the camera's code and made its UI slow,
     *  2026-12-16), and no more than /mnt/wv_cache has free (counting FILE as gone) less a quarter of it (it is the
     *  WebView scratch of Sony's Wi-Fi apps too, and has the Univers glyphs) */
    private static long budget(long old) {
        android.os.StatFs st = new android.os.StatFs(FILE.getParent());
        long bs = st.getBlockSize(), total = (long) st.getBlockCount() * bs, free = (long) st.getAvailableBlocks() * bs + old;
        return Math.min(MAX_BYTES, free - Math.max(4L << 20, total / 4));
    }

    /** the most FILE may take (a GIF as it is, see gif) */
    static final long MAX_BYTES = 4L << 20;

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

    /** an animation: "A7SG", then SHUTDOWN.GIF as it is: the OSD loop decodes each frame when it is due (as GifDecoder
     *  does; it was checked with that here first). At most MAX_PIXELS (the helper's picture buffers) and MAX_FRAMES. */
    private static String gif(File f, String name, long room) throws IOException {
        if (f.length() + 4 > room) return name + ": too big (" + f.length() / 1024 + " KB; at most " + (room - 4) / 1024 + " KB)";
        byte[] data = readAll(f);
        int[] sz = GifDecoder.size(data);
        if (sz == null || sz[0] <= 0 || sz[1] <= 0) { FILE.delete(); return name + ": not a GIF"; }
        if ((long) sz[0] * sz[1] > MAX_PIXELS || sz[0] > 4096 || sz[1] > 4096)
            return name + ": " + sz[0] + "x" + sz[1] + " is too big (at most " + MAX_PIXELS + " pixels, e.g. 640x480)";
        final int[] total = {0};
        int n;
        try {
            n = GifDecoder.decode(data, new GifDecoder.Sink() {
                public void frame(int i, int[] argb, int w, int h, int delay) { total[0] += delay; }
            });
        } catch (IOException e) {
            return name + ": can't read it (" + e.getMessage() + ")";
        }
        if (n > MAX_FRAMES) return name + ": " + n + " frames, at most " + MAX_FRAMES;
        OutputStream out = open();
        try {
            out.write(new byte[] {'A', '7', 'S', 'G'});
            out.write(data);
        } finally {
            out.close();
        }
        return done(name + ", " + sz[0] + "x" + sz[1] + ", " + n + " frames, " + total[0] / 1000.0 + " s, "
            + data.length / 1024 + " KB");
    }

    static final String GIF = "SHUTDOWN.GIF";
    /** the most frames, the most pixels in a GIF (what the helper has room for: SDMAXFR, SDMAXPX) */
    static final int MAX_FRAMES = 4096, MAX_PIXELS = 640 * 480 * 2;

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
