package nl.peetz0r.a7hacks;

import java.util.Map;

/**
 * The switches in A7HACKS.INI's [config]: which groups of changes are wanted, each on or off. The default is on,
 * but for font and accentcolor: the biggest changes, and only for looks (DEFAULT_OFF).
 *
 *   font        the UI font, the icons' lettering, the lettering in the pictures: Comic Relief
 *   accentcolor Sony's orange accent in another hue, pictures and text colours: off, or the hue in degrees
 *               (-999 .. 999 around the colour wheel, a whole turn being the same; 0 is off too; see AccentHue)
 *   time24      the time in 24 hours, with the date as set
 *   manuallens  manual lens: the lens info in the EXIF, ISO AUTO's focal length, the focal length where live
 *               view says F--, the menu label "Manual Focal Length"
 *   displevel   DISP's Level shows the histogram too
 *   peaking     focus peaking: the colour "Custom" instead of Yellow
 *   filesystem  SD card: file names in any case, the files' offset from UTC
 *
 * (The camera's time zone, its Area and summer time, is set by "timezone" alone: an IANA name, or off; see
 * SummerTime.)
 *
 * The helper gets them as the names of the ones on, in /android/dev/a7hacks.on, accentcolor with its hue
 * ("accentcolor=75"; see "the switches" in native/a7hacks.c). Pure Java, so it can be tested on a PC.
 */
final class Switches {
    static final String[] NAMES = {"font", "accentcolor", "time24", "manuallens", "displevel", "peaking", "filesystem"};
    static final int FONT = 0, ACCENT = 1, TIME24 = 2, LENS = 3, DISP = 4, PEAKING = 5, FS = 6;
    /** keys that were switches once: A7HACKS.INI may still have them; Apply takes them out (IniFile) */
    static final String[] GONE = {"summertime"};
    /** what the font loop looks after */
    static final int[] FONT_LOOP = {FONT, ACCENT, TIME24, LENS, DISP, PEAKING};
    /** what the label loop looks after */
    static final int[] LABEL_LOOP = {LENS, PEAKING};

    /** the switches that are off unless A7HACKS.INI says on (also the helper's default: SW_DEFAULT) */
    static final int[] DEFAULT_OFF = {FONT, ACCENT};

    private final boolean[] on = new boolean[NAMES.length];
    /** accentcolor's hue (AccentHue.DEFAULT, the slider's start, unless A7HACKS.INI has one) */
    private int hue = AccentHue.DEFAULT;

    /** Each switch as its default (no A7HACKS.INI, or none of them in it): on, but those in DEFAULT_OFF. */
    static Switches defaults() {
        Switches s = new Switches();
        for (int g = 0; g < s.on.length; g++) s.on[g] = true;
        for (int g : DEFAULT_OFF) s.on[g] = false;
        return s;
    }

    /** From the [config] options: each on, off or missing (its default); anything else is logged and counts as
     *  missing. */
    static Switches from(Map<String, String> options, Log log) {
        Switches s = defaults();
        for (int g = 0; g < NAMES.length; g++) {
            String v = options.get(NAMES[g]);
            if (v == null) continue;
            if (v.equals("on") && g != ACCENT) s.on[g] = true;
            else if (v.equals("off")) s.on[g] = false;
            else if (g == ACCENT && AccentHue.parse(v) != null) {
                int h = AccentHue.parse(v);
                s.on[g] = h != 0;
                if (h != 0) s.hue = h;
            } else log.log("A7HACKS.INI: " + NAMES[g] + " = " + v + "? (" + (g == ACCENT ? "off or a hue, -999 .. 999" : "on or off")
                + "), using " + (s.on[g] ? "on" : "off"));
        }
        return s;
    }

    interface Log { void log(String line); }

    boolean get(int g) { return on[g]; }

    void set(int g, boolean v) { on[g] = v; }

    /** accentcolor's hue (-179 .. 180, never 0) */
    int hue() { return hue; }

    void setHue(int h) { h = AccentHue.norm(h); if (h != 0) hue = h; }

    /** accentcolor's value in A7HACKS.INI: off, or the hue */
    String accentValue() { return on[ACCENT] ? String.valueOf(hue) : "off"; }

    /** any of these on? */
    boolean any(int[] gs) {
        for (int g : gs) if (on[g]) return true;
        return false;
    }

    /** these the same in o (null: not the same)? */
    boolean same(Switches o, int[] gs) {
        if (o == null) return false;
        for (int g : gs) if (on[g] != o.on[g] || (g == ACCENT && on[g] && hue != o.hue)) return false;
        return true;
    }

    /** the helper's file: the names of the ones on */
    String words() {
        StringBuilder b = new StringBuilder();
        for (int g = 0; g < NAMES.length; g++)
            if (on[g]) b.append(b.length() > 0 ? " " : "").append(NAMES[g]).append(g == ACCENT ? "=" + hue : "");
        return b.toString();
    }

    /** "accent, time24" (the ones off), or "" */
    String offList() {
        StringBuilder b = new StringBuilder();
        for (int g = 0; g < NAMES.length; g++)
            if (!on[g]) b.append(b.length() > 0 ? ", " : "").append(NAMES[g]);
        return b.toString();
    }
}
