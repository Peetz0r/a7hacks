package nl.peetz0r.a7hacks;

import android.content.Context;
import android.os.SystemClock;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.lang.reflect.Field;

/**
 * The camera's time zone: its Area Setting (an offset from UTC; the menu shows the one city it has for it) and its
 * summer time switch (Date/Time Setup, "Daylight Savings"), which its owner has to flip twice a year: the camera
 * knows no rules. With "timezone = Europe/Amsterdam" (any IANA name) in A7HACKS.INI [config], this looks once a
 * minute whether both are as the time zone's rules say, and sets them when they aren't: so twice a year (and
 * after a trip, when the timezone changed), and otherwise never. It does that through Sony's own library (TimeUtil, the one
 * Sony's apps use), which sets the camera's time zone the way its menu does; that is a camera setting, so it
 * stays after a restart like any other.
 *
 * The rules come from IANA's tzdata: the release this app was built with (assets/tzdataYYYYx.tar.gz, IANA's
 * tarball as is; the APK holds it un-gzipped), or a newer one from the root of the SD card: IANA's tarball renamed
 * to an 8.3 name starting with TZ (TZDATA.TGZ, TZ2027A.GZ, or un-gzipped TZDATA.TAR), or a zic input file such as
 * tzdata.zi (TZDATA.ZI); in any case once the file system loop's patch is in (Starter.caseBlind), else in capitals
 * only. The newest one wins, the built-in one on a tie. The card is looked at again
 * with every check: when its TZ files have changed (another card, a new file), the tzdata is read again.
 *
 * The Area is the zone's lower offset of now and half a year on (so Ireland, whose tzdata counts winter as the
 * negative saving, comes out as Area 0 with summer time in summer), the switch the rest. The Area can be any
 * offset from -12:00 to +14:00, also one the camera's menu has no city for (Nepal's +5:45; tested 2026-12-04:
 * clock, EXIF and file times right, a cold boot keeps it; that menu then shows its first city, Midway Island, and
 * would set -11:00 if confirmed there). Summer time that isn't one hour (Lord Howe's half hour) the camera's
 * switch can't show: said so, and the camera left alone.
 */
final class SummerTime {
    /** For the info dialog: the tzdata in use, "2026f (built in)" or "2027a (TZDATA.TGZ)"; "not used" without a
     *  timezone in A7HACKS.INI; null until it is read. */
    static volatile String inUse;
    /** every zone and link name of the tzdata read (for the settings' time zone lists, which then needn't read it) */
    static volatile java.util.List<String> zoneNames;

    private final Context ctx;
    private String zone;                 // from A7HACKS.INI; null: leave the camera alone
    private TzData tz;
    private String source;               // "built in", "TZDATA.TGZ on the SD card"
    private boolean stopped;
    private String logged;               // the last state logged, so each is logged once
    private String cardSeen;             // the card's tzdata files (names, sizes, times) when the tzdata was read
    private Integer staleOffset;         // after a switch: the clock's old offset, until the helper reports anew
    private long switchedAt;
    private int mismatches;              // ticks in a row on which Sony's numbers and the clock's offset disagreed

    SummerTime(Context ctx) { this.ctx = ctx; }

    /** the offsets (minutes) that have a city in the camera's Area menu (viewUnified6.so's area table; any other
     *  works too, the menu shows Midway Island for it) */
    static final int[] AREAS = {-660, -600, -540, -480, -420, -360, -300, -240, -210, -180, -120, -60, 0, 60, 120,
        180, 210, 240, 270, 300, 330, 360, 390, 420, 480, 540, 570, 600, 660, 720};

    static boolean isArea(int minutes) {
        for (int a : AREAS) if (a == minutes) return true;
        return false;
    }

    /** From A7HACKS.INI (again after a restart): the zone's name, or null. The tzdata already read stays (it holds
     *  every zone; parsing it again takes ~6 s): readTzdata reads it again only when the card's TZ files changed. */
    synchronized void configure(String name) {
        zone = name == null || name.length() == 0 ? null : name;
        if (zone == null) {              // not needed any more: its memory back
            tz = null;
            source = null;
            posixTz(null);
        }
        stopped = false;
        logged = null;
        staleOffset = null;
        mismatches = 0;
        inUse = zone == null ? "not used" : tz != null ? inUse : null;
        if (tz != null) AppLog.add("summer time: tzdata " + inUse + " (read before)");
        if (zone == null) AppLog.add("time zone: left alone (timezone off, or none, in A7HACKS.INI)");
    }

    /**
     * Reads the tzdata if it hasn't been yet, or again when the card's TZ files have changed (another card, a new
     * file); without a card it keeps what it has. Right at the start, when a card goes in, and with every tick.
     */
    synchronized void card() {
        if (zone != null && !stopped) readTzdata();
    }

    private boolean readTzdata() {
        String card = cardFiles();
        if (tz != null && card != null && !card.equals(cardSeen)) {
            tz = null;
            logged = null;                   // say again which tzdata it is
        }
        if (tz != null) return true;
        if (!load()) {
            stopped = true;
            inUse = "none";
            return false;
        }
        AppLog.add("summer time: tzdata " + inUse + " (read in " + secs(readMs) + ", parsed in " + secs(parseMs) + ")");
        return true;
    }

    /** The zone as a POSIX TZ string ("CET-1CEST,M3.5.0,M10.5.0/3") for the SSH loop, which gives it to each new
     *  session as TZ (liba7ssh.so, native/ssh/a7ssh/session.c): the shell's date, ls and touch -d then go by the camera's
     *  time zone, not UTC. In RAM, written anew only when it changes (the rule-less ones, TzData.posix, change at
     *  their transitions); null: none (no timezone in A7HACKS.INI), the file goes. */
    static final java.io.File TZ_FILE = new java.io.File("/mnt/wv_cache/a7hacks-tz");     // /android/mnt/... for root
    private static String tzWritten;
    private static void posixTz(String s) {
        if (s == null ? tzWritten == null && !TZ_FILE.exists() : s.equals(tzWritten)) return;
        tzWritten = s;
        if (s == null) {
            TZ_FILE.delete();
            return;
        }
        java.io.File tmp = new java.io.File(TZ_FILE.getPath() + ".t");
        try {
            java.io.FileOutputStream f = new java.io.FileOutputStream(tmp);
            try {
                f.write((s + "\n").getBytes("US-ASCII"));
            } finally {
                f.close();
            }
            tmp.setReadable(true, false);
            if (!tmp.renameTo(TZ_FILE)) throw new java.io.IOException("can't rename " + tmp);
            AppLog.add("time zone: TZ for SSH sessions " + s);
        } catch (java.io.IOException e) {
            tzWritten = null;
            AppLog.add("time zone: can't write " + TZ_FILE + " (" + e + ")");
        }
    }

    /**
     * Once a minute, while the clock is known: offset is the camera's own time zone plus summer time (minutes, as
     * the helper's --set-clock reports it, which may be up to a minute old). Returns true when the caller should
     * have the clock read again and call again soon: after a switch, or when the offset looks stale.
     */
    synchronized boolean tick(int offset) {
        if (zone == null || stopped) return false;
        if (staleOffset != null) {
            if (offset == staleOffset && System.currentTimeMillis() - switchedAt < 300000) return false;
            staleOffset = null;
        }
        if (!readTzdata()) return false;
        String z = tz.resolve(zone);
        if (z == null) {
            AppLog.add(tz.error != null ? "summer time: time zone \"" + zone + "\" in tzdata " + tz.version
                + " can't be read: " + tz.error : "summer time: there is no time zone \"" + zone + "\" in tzdata "
                + tz.version + " (a name like Europe/Amsterdam)");
            posixTz(null);
            stopped = true;
            return false;
        }
        try {
            posixTz(tz.posix(z, System.currentTimeMillis() / 1000));
        } catch (RuntimeException e) {
            AppLog.add("time zone: no TZ string for SSH sessions (" + e + ")");
        }
        int[] cam;
        try {
            cam = Sony.get();
        } catch (Throwable t) {
            AppLog.add("summer time: can't read the camera's time zone (" + t + ")");
            stopped = true;
            return false;
        }
        // the camera's two numbers must be the kind its menu sets, and add up to what its clock driver says; when
        // they don't, the clock's offset may just be older than a change in the menu: have it read again, and only
        // give up if they still disagree
        if ((cam[1] != 0 && cam[1] != 60) || cam[0] < -12 * 60 || cam[0] > 14 * 60) {
            AppLog.add("summer time: the camera's time zone reads " + cam[0] + " + " + cam[1] + " minutes: not touching it");
            stopped = true;
            return false;
        }
        if (cam[0] + cam[1] != offset) {
            if (++mismatches < 3) return true;
            AppLog.add("summer time: the camera's time zone reads " + cam[0] + " + " + cam[1] + " minutes, its clock "
                + offset + ": not touching it");
            stopped = true;
            return false;
        }
        mismatches = 0;
        long t = System.currentTimeMillis() / 1000;
        int now = tz.offset(z, t) / 60;
        int area = Math.min(now, tz.offset(z, t + 182L * 86400) / 60);       // the zone's lower offset: the Area
        int want = now - area;                                              // the rest: summer time
        String name = zone.equals(z) ? zone : zone + " (" + z + ")";
        if (area == cam[0] && want == cam[1]) {
            once("ok " + now, "time zone: " + name + " is " + utc(now) + " now (tzdata " + tz.version + ", " + source
                + "), and so is the camera: Area " + utc(area) + ", summer time " + (want == 0 ? "off" : "on"));
            return false;
        }
        if (area < -12 * 60 || area > 14 * 60 || (want != 0 && want != 60)) {
            once("cant " + now + " " + area, "time zone: " + name + " is " + utc(now) + " now (Area " + utc(area)
                + ", summer time " + want + " minutes), which the camera can't show: left as it is (Area "
                + utc(cam[0]) + ", summer time " + (cam[1] == 0 ? "off" : "on") + ")");
            return false;
        }
        String what = "Area " + utc(area) + ", summer time " + (want == 0 ? "off" : "on");
        int r;
        int[] after;
        try {
            r = Sony.set(area, want);
            after = Sony.get();
            // Sony's own numbers can lag the change by a moment (seen with +5:45): look again, up to 2 s
            for (int i = 0; i < 20 && r == 0 && (after[0] != area || after[1] != want); i++) {
                SystemClock.sleep(100);
                after = Sony.get();
            }
        } catch (Throwable e) {
            AppLog.add("time zone: setting " + what + " failed (" + e + ")");
            stopped = true;
            return false;
        }
        if (r != 0 || after[0] != area || after[1] != want) {
            AppLog.add("time zone: setting " + what + " didn't take (answer " + r + ", now " + after[0] + " + "
                + after[1] + " minutes); leaving it");
            stopped = true;
            return false;
        }
        AppLog.add("time zone set: " + what + " (was Area " + utc(cam[0]) + ", summer time " + (cam[1] == 0 ? "off" : "on")
            + "): " + name + " is " + utc(now) + " now (tzdata " + tz.version + ", " + source + ")"
            + (isArea(area) ? "" : "; the camera's Area menu has no city for it and shows Midway Island: don't confirm"
                + " it there (that would set -11:00)"));
        logged = "ok " + now;
        staleOffset = offset;
        switchedAt = System.currentTimeMillis();
        return true;
    }

    private void once(String key, String line) {
        if (key.equals(logged)) return;
        logged = key;
        AppLog.add(line);
    }

    static String utc(int minutes) {
        int a = Math.abs(minutes);
        return "UTC" + (minutes < 0 ? "-" : "+") + a / 60 + ":" + (a % 60 < 10 ? "0" : "") + a % 60;
    }

    // ---- the tzdata: built in, or newer from the SD card ----

    private long readMs, parseMs;        // how long the last tzdata took: its bytes, and parsing them

    /** TzData.read, timed: the bytes first (from the APK or the card), then the parsing, for the log. */
    private TzData timedRead(InputStream in) throws IOException {
        long t0 = SystemClock.elapsedRealtime();
        ByteArrayOutputStream b = new ByteArrayOutputStream(1 << 20);
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
        long t1 = SystemClock.elapsedRealtime();
        TzData d = TzData.read(new ByteArrayInputStream(b.toByteArray()));
        readMs = t1 - t0;
        parseMs = SystemClock.elapsedRealtime() - t1;
        return d;
    }

    private static String secs(long ms) { return ms / 1000 + "." + ms % 1000 / 100 + " s"; }

    private boolean load() {
        String builtIn = null;
        try {
            for (String n : ctx.getAssets().list(""))
                if (n.startsWith("tzdata") && (n.endsWith(".tar") || n.endsWith(".tar.gz"))      // the build un-gzips it
                        && (builtIn == null || n.compareTo(builtIn) > 0))
                    builtIn = n;
        } catch (IOException e) { /* none */ }
        File best = null;
        String bestV = null;
        if (builtIn != null) {
            try {
                bestV = peek(ctx.getAssets().open(builtIn));
            } catch (IOException e) {
                AppLog.add("summer time: the built-in tzdata can't be read (" + e.getMessage() + ")");
            }
        }
        File sd = Starter.sdRoot();
        String[] names = sd == null ? null : sd.list();
        cardSeen = cardFiles(sd, names);
        if (names != null) {
            for (String n : names) {
                String u = n.toUpperCase();
                if (!isTzName(u)) continue;
                if (!n.equals(u) && !Starter.caseBlind()) {   // without the file system loop's patch: capitals only
                    AppLog.add("summer time: " + n + " is on the SD card in another case, which the camera can't open"
                        + " now (file system: " + Starter.fsStatus() + "): rename it to " + u + " on a PC");
                    continue;
                }
                File f = new File(sd, n);
                String v;
                try {
                    v = peek(new FileInputStream(f));
                } catch (IOException e) {
                    AppLog.add("summer time: " + n + " on the SD card can't be read (" + e.getMessage() + ")");
                    continue;
                }
                if (v == null) {
                    AppLog.add("summer time: " + n + " on the SD card doesn't say which tzdata it is: skipped");
                    continue;
                }
                if (TzData.newer(v, bestV)) { best = f; bestV = v; }
            }
        }
        if (best != null) {
            try {
                InputStream in = new FileInputStream(best);
                try {
                    tz = timedRead(in);
                } finally {
                    in.close();
                }
                source = best.getName() + " on the SD card";
                inUse = tz.version + " (" + best.getName() + ")";
                zoneNames = tz.names();
                return true;
            } catch (IOException e) {
                AppLog.add("summer time: " + best.getName() + " on the SD card: " + e.getMessage()
                    + (builtIn != null ? "; using the built-in tzdata" : ""));
            }
        }
        if (builtIn == null) {
            AppLog.add("summer time: no tzdata");
            return false;
        }
        try {
            InputStream in = ctx.getAssets().open(builtIn);
            try {
                tz = timedRead(in);
            } finally {
                in.close();
            }
            source = "built in";
            inUse = tz.version + " (built in)";
            zoneNames = tz.names();
            return true;
        } catch (IOException e) {
            AppLog.add("summer time: the built-in tzdata: " + e.getMessage());
            return false;
        }
    }

    /** The card's tzdata files as "NAME size time;..." (any case, so a rename shows too); null without a card. */
    private static String cardFiles() {
        File sd = Starter.sdRoot();
        return sd == null ? null : cardFiles(sd, sd.list());
    }

    private static String cardFiles(File sd, String[] names) {
        if (sd == null || names == null) return null;
        java.util.Arrays.sort(names);
        StringBuilder b = new StringBuilder();
        boolean lower = false;
        for (String n : names)
            if (isTzName(n.toUpperCase())) {
                File f = new File(sd, n);
                b.append(n).append(' ').append(f.length()).append(' ').append(f.lastModified()).append(';');
                lower |= !n.equals(n.toUpperCase());
            }
        if (lower) b.append(Starter.caseBlind() ? "any case" : "capitals only");    // whether those count (see load)
        return b.toString();
    }

    private static boolean isTzName(String u) {
        return u.startsWith("TZ") && (u.endsWith(".TGZ") || u.endsWith(".GZ") || u.endsWith(".TAR") || u.endsWith(".ZI"));
    }

    private static String peek(InputStream in) throws IOException {
        try {
            return TzData.peekVersion(in);
        } finally {
            in.close();
        }
    }

    // ---- Sony's TimeUtil (com.sony.scalar.sysutil.TimeUtil, in the firmware; reached by reflection) ----

    private static final class Sony {
        /** {gmtDiff, summerTimeDiff}: the area's offset and the summer time, in minutes. */
        static int[] get() throws Exception {
            Class<?> c = Class.forName("com.sony.scalar.sysutil.TimeUtil");
            Object z = c.getMethod("getCurrentTimeZone").invoke(null);
            if (z == null) throw new IOException("no answer");
            return new int[] {field(z, "gmtDiff").getInt(z), field(z, "summerTimeDiff").getInt(z)};
        }

        /** Sets the time zone only (no calendar: the clock keeps its UTC); 0 is OK. */
        static int set(int gmtDiff, int summerTimeDiff) throws Exception {
            Class<?> c = Class.forName("com.sony.scalar.sysutil.TimeUtil");
            Class<?> cal = Class.forName("com.sony.scalar.sysutil.PlainCalendar");
            Class<?> pz = Class.forName("com.sony.scalar.sysutil.PlainTimeZone");
            Object z = pz.newInstance();
            field(z, "gmtDiff").setInt(z, gmtDiff);
            field(z, "summerTimeDiff").setInt(z, summerTimeDiff);
            Object r = c.getMethod("setCurrentTime", cal, pz).invoke(c.newInstance(), null, z);
            return ((Integer) r).intValue();
        }

        private static Field field(Object o, String name) throws NoSuchFieldException {
            return o.getClass().getField(name);
        }
    }
}
