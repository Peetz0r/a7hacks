package nl.peetz0r.a7hacks;

import android.os.SystemClock;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Calendar;
import java.util.GregorianCalendar;
import java.util.TimeZone;

/**
 * The camera's clock from a time server. The SSH loop (liba7ssh.so, native/ssh/a7ssh/ntp.c, "--ntp") asks one once per
 * Wi-Fi connection (A7HACKS.INI [ssh] ntp, default pool.ntp.org) with BusyBox's ntpd, and measures how far the
 * camera's clock is off (to some ms); it answers in /dev/a7hacks.nt:
 *   "ntp step +SECONDS SERVER MONO" (0.1 s or more) | "ntp same +SECONDS SERVER MONO" | "ntp error WHAT"
 * (SECONDS: what the camera's clock must move; MONO: CLOCK_MONOTONIC in ms when measured, which is
 * SystemClock.uptimeMillis). Every answer after a correction also gives the clock's drift since (drift), logged.
 * Only Sony's own library can set
 * the camera's clock (it lives in its udate driver, not in Linux's clock): TimeUtil.setCurrentTime with a calendar
 * (UTC, whole seconds) and no time zone, which leaves the zone and summer time as they are. The error is a
 * property of the camera's clock, so it still holds a while later (also after a suspend): the clock is set to its
 * own time plus the error, at the moment that is a whole second. For that its second is first watched tick over
 * (to a few ms), then the call waits for the right moment. Afterwards the tick is watched once more, to log how
 * close it came.
 */
final class NetTime {
    private NetTime() {}

    static final java.io.File STATUS = new java.io.File("/dev/a7hacks.nt");

    /** an answer older than this (ms; an app restart finds an old one) is not acted on */
    static final long FRESH = 120000;

    /** the seconds the camera's clock must move (positive: it is behind) from a "ntp step" or "ntp same" answer that
     *  is fresh, else null */
    static Double offset(String answer) {
        if (answer == null || !(answer.startsWith("ntp step ") || answer.startsWith("ntp same "))) return null;
        String[] w = answer.split(" ");
        if (w.length < 5) return null;
        try {
            double s = Double.parseDouble(w[2].startsWith("+") ? w[2].substring(1) : w[2]);
            long age = SystemClock.uptimeMillis() - Long.parseLong(w[4]);
            return age >= 0 && age < FRESH && Math.abs(s) < 100L * 365 * 86400 ? Double.valueOf(s) : null;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    /** the last correction: Linux's clock then (ms; it follows the camera's, which runs on through a suspend, as
     *  uptime doesn't), 0 for none yet. Memory only: an app restart starts afresh. */
    private static long setAt;

    /** the drift since the last correction, from a fresh answer's OFFSET (seconds the clock must move), for the
     *  log ("the camera's clock gained 0.31 s in 9 h 12 min since it was set: +0.8 s/day"); null without one */
    static String drift(double offset) {
        if (setAt == 0) return null;
        long ms = System.currentTimeMillis() - setAt;
        if (ms < 60000) return null;
        double perDay = -offset / (ms / 86400000.0);
        long min = ms / 60000;
        String span = (min >= 1440 ? min / 1440 + " d " : "") + (min >= 60 ? min / 60 % 24 + " h " : "") + min % 60 + " min";
        return String.format(java.util.Locale.ROOT, "the camera's clock %s %.2f s in %s since it was set: %+.2f s/day (%+.1f ppm)",
            offset > 0 ? "lost" : "gained", Math.abs(offset), span, perDay, perDay / 0.0864);
    }

    /** Moves the camera's clock by STEP seconds; what happened, for the log. */
    static String apply(double step) throws Exception {
        Class<?> tu = Class.forName("com.sony.scalar.sysutil.TimeUtil");
        Class<?> pc = Class.forName("com.sony.scalar.sysutil.PlainCalendar");
        Class<?> pz = Class.forName("com.sony.scalar.sysutil.PlainTimeZone");
        Method get = tu.getMethod("getCurrentCalendar"), set = tu.getMethod("setCurrentTime", pc, pz);
        long tick = tick(get);
        long sec = utc(get.invoke(null));        // the camera's second that began at tick (uptime ms)
        double truth = sec + step;                // the real time then
        long target = (long) Math.floor(truth) + 1;
        long at = tick + Math.round((target - truth) * 1000);
        long wait;
        while ((wait = at - SystemClock.uptimeMillis()) > 0) Thread.sleep(Math.min(wait, 20));
        Object cal = pc.newInstance();
        Calendar c = new GregorianCalendar(TimeZone.getTimeZone("UTC"));
        c.setTimeInMillis(target * 1000);
        field(cal, "year").setInt(cal, c.get(Calendar.YEAR));
        field(cal, "month").setInt(cal, c.get(Calendar.MONTH) + 1);
        field(cal, "day").setInt(cal, c.get(Calendar.DAY_OF_MONTH));
        field(cal, "hour").setInt(cal, c.get(Calendar.HOUR_OF_DAY));
        field(cal, "minute").setInt(cal, c.get(Calendar.MINUTE));
        field(cal, "second").setInt(cal, c.get(Calendar.SECOND));
        long t0 = SystemClock.uptimeMillis();
        Object r = set.invoke(tu.newInstance(), cal, null);
        long took = SystemClock.uptimeMillis() - t0;
        if (!(r instanceof Integer) || ((Integer) r).intValue() != 0)
            return "the camera's clock couldn't be set (TimeUtil answered " + r + ")";
        setAt = target * 1000;
        // how close: the real time at the next tick against the camera's second
        long tick2 = tick(get);
        double real = truth + (tick2 - tick) / 1000.0;
        long now = utc(get.invoke(null));
        return String.format(java.util.Locale.ROOT, "the camera's clock was %.1f s %s; set (now within %d ms, the call took %d ms)",
            Math.abs(step), step > 0 ? "behind" : "ahead", Math.round(Math.abs(now - real) * 1000), took);
    }

    /** waits for the camera's second to tick over (at most 1.5 s); uptime ms at the tick, to ~5 ms */
    private static long tick(Method get) throws Exception {
        long first = utc(get.invoke(null)), end = SystemClock.uptimeMillis() + 1500;
        while (SystemClock.uptimeMillis() < end) {
            Thread.sleep(5);
            if (utc(get.invoke(null)) != first) return SystemClock.uptimeMillis();
        }
        throw new Exception("the camera's clock stands still");
    }

    /** a PlainCalendar (UTC, month 1..12) as seconds since 1970 */
    private static long utc(Object cal) throws Exception {
        if (cal == null) throw new Exception("no answer from TimeUtil");
        Calendar c = new GregorianCalendar(TimeZone.getTimeZone("UTC"));
        c.clear();
        c.set(field(cal, "year").getInt(cal), field(cal, "month").getInt(cal) - 1, field(cal, "day").getInt(cal),
            field(cal, "hour").getInt(cal), field(cal, "minute").getInt(cal), field(cal, "second").getInt(cal));
        return c.getTimeInMillis() / 1000;
    }

    private static Field field(Object o, String name) throws NoSuchFieldException {
        return o.getClass().getField(name);
    }
}
