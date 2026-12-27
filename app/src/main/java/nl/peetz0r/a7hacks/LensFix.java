package nl.peetz0r.a7hacks;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Corrects the lens in a photo that was taken with the wrong Manual Focal Length: FocalLength, FocalLengthIn35mmFilm,
 * MaxApertureValue and LensModel, the same ones the camera writes from LensBlock, in its JPEG and ARW files. In place:
 * the file keeps its size and everything else stays where it is.
 *
 * The camera gives the lens name exactly the room it needs, so a longer one doesn't fit. Its EXIF does have 64 bytes
 * of UserComment, always zero: a longer name goes into those (after the comment's first 8 bytes, the character code,
 * which stay as an empty comment), and LensModel points there from then on.
 *
 * Only files as this camera makes them, with a manual lens (FNumber 0): anything that looks different (an electronic
 * lens, another camera, a file changed by a PC) is left alone. Pure Java, so it can be tested on a PC.
 */
public final class LensFix {
    /** The start of the file, with all of the EXIF and the thumbnail in it (they end around 50000 bytes) */
    static final int HEAD = 65536;
    private static final int COMMENT = 64, CODE = 8;
    /** The longest lens name that always fits, in bytes, without its terminating zero */
    public static final int MAX_NAME = COMMENT - CODE - 1;

    private static final int ORIENTATION = 0x0112, EXIF = 0x8769, THUMB = 0x0201, THUMB_LEN = 0x0202, MAKE = 0x010f, MODEL = 0x0110,
        FNUMBER = 0x829d, TAKEN = 0x9003, MAX_APERTURE = 0x9205, FOCAL = 0x920a, USER_COMMENT = 0x9286, FOCAL35 = 0xa405,
        LENS_MODEL = 0xa434;
    private static final int ASCII = 2, SHORT = 3, LONG = 4, RATIONAL = 5, UNDEFINED = 7;

    /** What a photo says now. */
    public static final class Info {
        /** Why it can't be corrected, or null if it can */
        public String refused;
        public int mm;
        public String model = "";
        /** "2026:12:26 07:04:18", or "" */
        public String taken = "";
        byte[] head;
        int thumbAt, thumbLength;
        /** The 1616x1080 picture in the file (0: not found), and how to turn it upright (degrees, clockwise) */
        long previewAt;
        int previewLength, rotate;

        // the tags' places in the file: of a value, or (E) of a directory entry
        private int base, focal, focal35, aperture, modelE, commentE, comment, room;
    }

    private LensFix() {}

    /** Reads a photo; an unreadable or strange one has refused set. */
    public static Info read(File f) {
        Info i = new Info();
        try {
            RandomAccessFile r = new RandomAccessFile(f, "r");
            try { i.head = head(r); } finally { r.close(); }
            parse(i);
        } catch (IOException e) {
            i.refused = "can't be read: " + e.getMessage();
        } catch (IndexOutOfBoundsException e) {
            i.refused = "unknown EXIF layout";
        }
        return i;
    }

    /**
     * Writes this focal length and lens (p may be null: only the focal length is known) into the photo. Returns null
     * when it's in and reads back right, else what went wrong. The file's time becomes the time the photo was taken, not
     * the one it had: a PC may have written that in UTC, which the camera's card layer takes for local time, an hour or
     * two early. CARDOFFSET: what that layer takes the card's times for, in minutes east of UTC (Starter.cardOffset).
     */
    public static String write(File f, int mm, LensProfiles.Profile p, int cardOffset) {
        if (mm < 1 || mm > 9999) return "not a focal length: " + mm;
        long time = f.lastModified();
        try {
            RandomAccessFile r = new RandomAccessFile(f, "rw");
            try {
                Info i = new Info();
                i.head = head(r);           // as it is now, not as it was when the list was made
                byte[] want = i.head.clone();
                List<int[]> parts;
                try {
                    parse(i);
                    if (i.refused != null) return i.refused;
                    parts = change(i, want, mm, p);
                } catch (IndexOutOfBoundsException e) {
                    return "unknown EXIF layout";
                }
                long length = r.length(), taken = time(i.taken, cardOffset);
                if (taken > 0) time = taken;
                for (int[] w : parts) {     // {place, length}, in this order: every state in between is a valid file
                    if (Arrays.equals(Arrays.copyOfRange(want, w[0], w[0] + w[1]), Arrays.copyOfRange(i.head, w[0], w[0] + w[1])))
                        continue;
                    r.seek(w[0]);
                    r.write(want, w[0], w[1]);
                }
                r.getFD().sync();
                if (r.length() != length || !Arrays.equals(want, head(r))) return "reads back differently";
            } finally {
                r.close();
            }
        } catch (IOException e) {
            return "can't be written: " + e.getMessage();
        }
        if (time > 0) f.setLastModified(time);              // (if the card layer lets us)
        return null;
    }

    /** An EXIF time as Java's milliseconds, or 0 */
    static long time(String exif, int offset) {
        java.text.SimpleDateFormat f = new java.text.SimpleDateFormat("yyyy:MM:dd HH:mm:ss", java.util.Locale.US);
        f.setTimeZone(java.util.TimeZone.getTimeZone("UTC"));
        f.setLenient(false);
        try { return f.parse(exif).getTime() - offset * 60000L; } catch (java.text.ParseException e) { return 0; }
    }

    /** Makes the change in b (a copy of the head) and returns what to write of it, in order. */
    private static List<int[]> change(Info i, byte[] b, int mm, LensProfiles.Profile p) {
        List<int[]> parts = new ArrayList<int[]>();
        byte[] name = LensBlock.clip(p != null && p.model != null ? p.model : LensBlock.NO_NAME, MAX_NAME);
        int at = i.base + (int) get(b, i.modelE + 8, 4);
        if (name.length + 1 > i.room) {
            at = i.comment + CODE;
            put(b, i.commentE + 4, CODE, 4);                // the comment gives up its room first
            parts.add(new int[] {i.commentE + 4, 4});
            i.room = COMMENT - CODE;
        }
        // the name, and zeros over the rest of the old one
        Arrays.fill(b, at, at + i.room, (byte) 0);
        System.arraycopy(name, 0, b, at, name.length);
        parts.add(new int[] {at, i.room});
        put(b, i.modelE + 4, Math.max(5, name.length + 1), 4);     // (4 bytes or less would have to be in the entry itself)
        put(b, i.modelE + 8, at - i.base, 4);
        parts.add(new int[] {i.modelE + 4, 8});

        put(b, i.focal, mm * 10L, 4);                       // as LensBlock has the camera write them
        put(b, i.focal + 4, 10, 4);
        parts.add(new int[] {i.focal, 8});
        put(b, i.focal35, in35mm(i.mm, (int) get(b, i.focal35, 2), mm), 2);
        parts.add(new int[] {i.focal35, 2});
        String[] apex = (p != null && p.aperture > 0 ? LensBlock.apex(p.aperture) : "0 1").split(" ");
        put(b, i.aperture, Long.parseLong(apex[0]), 4);
        put(b, i.aperture + 4, Long.parseLong(apex[1]), 4);
        parts.add(new int[] {i.aperture, 8});
        return parts;
    }

    /** The new FocalLengthIn35mmFilm: enlarged as much as the old one was (1.5x with the camera's APS-C setting on) */
    static int in35mm(int oldMm, int old35, int mm) {
        if (oldMm <= 0 || old35 <= 0 || old35 == oldMm) return mm;
        double crop = Math.abs(old35 - 1.5 * oldMm) <= 1 ? 1.5 : (double) old35 / oldMm;
        return (int) Math.min(65535, Math.round(mm * crop));
    }

    private static byte[] head(RandomAccessFile r) throws IOException {
        byte[] b = new byte[(int) Math.min(HEAD, r.length())];
        r.seek(0);
        r.readFully(b);
        return b;
    }

    /** Fills in the rest of i from its head. */
    private static void parse(Info i) {
        byte[] b = i.head;
        if (b.length > 12 && get(b, 0, 4) == 0xe1ffd8ffL && b[6] == 'E' && b[7] == 'x' && b[8] == 'i' && b[9] == 'f')
            i.base = 12;                                    // a JPEG with its EXIF first, as cameras write it
        if (b.length < i.base + 8 || get(b, i.base, 4) != 0x002a4949) { i.refused = "not a photo of this camera"; return; }
        int ifd0 = i.base + (int) get(b, i.base + 4, 4);
        int e = entry(b, ifd0, MAKE, ASCII), m = entry(b, ifd0, MODEL, ASCII);
        if (e < 0 || m < 0 || !text(b, i.base, e).equals("SONY") || !text(b, i.base, m).equals("ILCE-7M2")) {
            i.refused = "not a photo of this camera";
            return;
        }
        int ifd1 = (int) get(b, ifd0 + 2 + 12 * (int) get(b, ifd0, 2), 4);
        if (ifd1 != 0) {
            int t = entry(b, i.base + ifd1, THUMB, LONG), n = entry(b, i.base + ifd1, THUMB_LEN, LONG);
            if (t >= 0 && n >= 0) {
                long from = i.base + get(b, t + 8, 4), len = get(b, n + 8, 4);
                if (from + len <= b.length) { i.thumbAt = (int) from; i.thumbLength = (int) len; }
            }
        }

        int o = entry(b, ifd0, ORIENTATION, SHORT);
        int turned = o < 0 ? 1 : (int) get(b, o + 8, 2);
        i.rotate = turned == 6 ? 90 : turned == 3 ? 180 : turned == 8 ? 270 : 0;
        if (i.base == 0) {                                  // an ARW: in the first directory, as a thumbnail is
            int t = entry(b, ifd0, THUMB, LONG), n = entry(b, ifd0, THUMB_LEN, LONG);
            if (t >= 0 && n >= 0) { i.previewAt = get(b, t + 8, 4); i.previewLength = (int) get(b, n + 8, 4); }
        } else mpf(i);

        int x = entry(b, ifd0, EXIF, LONG);
        if (x < 0) { i.refused = "no EXIF"; return; }
        int exif = i.base + (int) get(b, x + 8, 4);
        int taken = entry(b, exif, TAKEN, ASCII), focal = entry(b, exif, FOCAL, RATIONAL),
            focal35 = entry(b, exif, FOCAL35, SHORT), aperture = entry(b, exif, MAX_APERTURE, RATIONAL),
            fNumber = entry(b, exif, FNUMBER, RATIONAL);
        i.modelE = entry(b, exif, LENS_MODEL, ASCII);
        i.commentE = entry(b, exif, USER_COMMENT, UNDEFINED);
        if (taken >= 0) i.taken = text(b, i.base, taken);
        if (i.modelE >= 0) i.model = text(b, i.base, i.modelE);
        if (focal >= 0) {
            i.focal = i.base + (int) get(b, focal + 8, 4);
            long den = get(b, i.focal + 4, 4);
            i.mm = den == 0 ? 0 : (int) ((get(b, i.focal, 4) + den / 2) / den);
        }
        if (focal < 0 || focal35 < 0 || aperture < 0 || fNumber < 0 || i.modelE < 0 || i.commentE < 0) {
            i.refused = "unknown EXIF layout";
            return;
        }
        if (get(b, i.base + (int) get(b, fNumber + 8, 4), 4) != 0) { i.refused = "electronic lens"; return; }
        i.focal35 = focal35 + 8;
        i.aperture = i.base + (int) get(b, aperture + 8, 4);
        i.comment = i.base + (int) get(b, i.commentE + 8, 4);

        // the room for a name: its own, or the comment's once it's there
        int count = (int) get(b, i.modelE + 4, 4), at = i.base + (int) get(b, i.modelE + 8, 4);
        long comment = get(b, i.commentE + 4, 4);
        boolean moved = comment == CODE && at == i.comment + CODE;
        // (a comment of only its code with the name not in it: a write that was cut short, which can be done again)
        if (count <= 4 || !(comment == COMMENT || comment == CODE) || next(b, i.base, exif, i.comment) < i.comment + COMMENT) {
            i.refused = "unknown EXIF layout";
            return;
        }
        i.room = moved ? COMMENT - CODE : count;
        for (int k = 0; k < comment; k++)
            if (b[i.comment + k] != 0) { i.refused = "has a comment in its EXIF"; return; }
        if (i.focal + 8 > b.length || i.aperture + 8 > b.length || at + i.room > b.length) i.refused = "unknown EXIF layout";
    }

    /** A JPEG's preview: the second picture in its MPF segment (APP2, CIPA DC-007), behind the photo itself */
    private static void mpf(Info i) {
        byte[] b = i.head;
        for (int at = 2; at + 12 < b.length && (b[at] & 0xff) == 0xff && (b[at + 1] & 0xff) != 0xda; ) {
            int m = b[at + 1] & 0xff, t = at + 8;           // t: where its offsets count from
            if (m == 0xe2 && b[at + 4] == 'M' && b[at + 5] == 'P' && b[at + 6] == 'F' && get(b, t, 4) == 0x002a4949) {
                int e = entry(b, t + (int) get(b, t + 4, 4), 0xb002, UNDEFINED);
                if (e < 0 || get(b, e + 4, 4) < 32) return;
                int second = t + (int) get(b, e + 8, 4) + 16;
                i.previewLength = (int) get(b, second + 4, 4);
                i.previewAt = t + get(b, second + 8, 4);
                return;
            }
            at += 2 + ((b[at + 2] & 0xff) << 8 | b[at + 3] & 0xff);
        }
    }

    /** The preview, a JPEG, or null */
    static byte[] preview(File f, Info i) {
        if (i.previewAt <= 0 || i.previewLength <= 4 || i.previewLength > 4000000) return null;
        try {
            RandomAccessFile r = new RandomAccessFile(f, "r");
            try {
                if (i.previewAt + i.previewLength > r.length()) return null;
                byte[] p = new byte[i.previewLength];
                r.seek(i.previewAt);
                r.readFully(p);
                return get(p, 0, 2) == 0xd8ff ? p : null;
            } finally {
                r.close();
            }
        } catch (IOException e) {
            return null;
        }
    }

    /** where the first value after place AT starts, of the EXIF directory's (not the lens name moved into the comment) */
    private static int next(byte[] b, int base, int dir, int at) {
        int n = (int) get(b, dir, 2), first = Integer.MAX_VALUE;
        for (int k = 0; k < n; k++) {
            int e = dir + 2 + 12 * k, type = (int) get(b, e + 2, 2);
            int size = type == SHORT ? 2 : type == LONG || type == 9 ? 4 : type == RATIONAL || type == 10 ? 8 : 1;
            if (get(b, e + 4, 4) * size <= 4) continue;
            int v = base + (int) get(b, e + 8, 4);
            if (v > at && !(v == at + CODE && get(b, e, 2) == LENS_MODEL)) first = Math.min(first, v);
        }
        return first;
    }

    /** the entry of TAG in the directory at DIR, or -1 if there is none of this type (numbers: exactly one value) */
    private static int entry(byte[] b, int dir, int tag, int type) {
        int n = (int) get(b, dir, 2);
        for (int k = 0; k < n; k++) {
            int e = dir + 2 + 12 * k;
            if (get(b, e, 2) != tag) continue;
            boolean one = type == ASCII || type == UNDEFINED || get(b, e + 4, 4) == 1;
            return get(b, e + 2, 2) == type && one ? e : -1;
        }
        return -1;
    }

    private static String text(byte[] b, int base, int e) {
        int n = (int) get(b, e + 4, 4), at = n <= 4 ? e + 8 : base + (int) get(b, e + 8, 4), end = at;
        while (end < at + n && b[end] != 0) end++;
        try { return new String(b, at, end - at, "UTF-8"); } catch (java.io.UnsupportedEncodingException x) { return ""; }
    }

    private static long get(byte[] b, int at, int bytes) {
        long v = 0;
        for (int k = bytes - 1; k >= 0; k--) v = v << 8 | b[at + k] & 0xff;
        return v;
    }

    private static void put(byte[] b, int at, long v, int bytes) {
        for (int k = 0; k < bytes; k++) b[at + k] = (byte) (v >> 8 * k);
    }
}
