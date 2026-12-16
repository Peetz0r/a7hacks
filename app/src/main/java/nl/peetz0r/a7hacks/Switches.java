package nl.peetz0r.a7hacks;

import java.util.Map;

/**
 * The switches in A7HACKS.INI's [config]: which groups of changes are wanted, each on or off. The default is on,
 * but for font and accentcolor (the biggest changes, and only for looks), nfc (it needs a link) and osd (it draws
 * on Sony's screen) (DEFAULT_OFF).
 *
 *   font        the UI font, the icons' lettering, the lettering in the pictures: Comic Relief
 *   accentcolor Sony's orange accent in another hue, pictures and text colours: off, or the hue in degrees
 *               (-999 .. 999 around the colour wheel, a whole turn being the same; 0 is off too; see AccentHue)
 *   time24      the time in 24 hours, with the date as set
 *   manuallens  manual lens: the lens info in the EXIF, ISO AUTO's focal length, the focal length where live
 *               view says F--, the menu label "Manual Focal Length"
 *   displevel   DISP's Level shows the histogram too
 *   peaking     focus peaking: the colour "Custom" instead of Yellow: off, the colour as RRGGBB (hex, as
 *               the settings' picker shows it; FFFF00 is Sony's Yellow itself), or accent (the default): the
 *               accent colour (accentcolor's hue; Sony's orange while accentcolor is off)
 *   filesystem  SD card: file names in any case, long file names, the files' offset from UTC
 *   nfc         the NFC tag: off, or a link (https://example.org/, tel:..., mailto:..., at most 250 characters,
 *               no spaces) that phones open, instead of the Wi-Fi details for Sony's PlayMemories app (NFC only
 *               works while airplane mode is off)
 *   osd         On Screen Display enhancements: things of our own drawn on Sony's screen (the OSD loop, liba7hacks.so
 *               --osd-loop): a clock (HH:MM:SS) under the battery icon (LCD), right of it (EVF), bottom left in menus
 *   shutdown    a picture of the owner's at a switch-off: SHUTDOWN.GIF or SHUTDOWN.PNG from the SD card
 *               (ShutdownPicture), on the screen for that many seconds (0.5 .. 60, to the millisecond, e.g. 2.75;
 *               the default 3; the settings' slider 0.5 .. 10 in quarters) before the camera goes off (the OSD loop
 *               holds Sony's switch-off meanwhile), or off; without a picture nothing happens
 *
 * (The camera's time zone, its Area and summer time, is set by "timezone" alone: an IANA name, or off; see
 * SummerTime.)
 *
 * The helper gets them as the names of the ones on, in /android/dev/a7hacks.on, accentcolor with its hue
 * ("accentcolor=75"; see "the switches" in native/a7hacks.c), nfc with its link ("nfc=https://example.org/"), shutdown
 * with its seconds ("shutdown=2.5"); peaking's colour goes in a file of its own
 * (PeakingColor), which the settings' picker also changes as it moves. Pure Java, so it can be tested on a PC.
 */
final class Switches {
    static final String[] NAMES = {"font", "accentcolor", "time24", "manuallens", "displevel", "peaking", "filesystem", "nfc", "osd", "shutdown"};
    static final int FONT = 0, ACCENT = 1, TIME24 = 2, LENS = 3, DISP = 4, PEAKING = 5, FS = 6, NFC = 7, OSD = 8, SHUTDOWN = 9;
    /** keys that were switches once: A7HACKS.INI may still have them; Apply takes them out (IniFile) */
    static final String[] GONE = {"summertime"};
    /** what the font loop looks after */
    static final int[] FONT_LOOP = {FONT, ACCENT, TIME24, LENS, DISP, PEAKING, NFC};
    /** what the label loop looks after */
    static final int[] LABEL_LOOP = {LENS, PEAKING};
    /** what the OSD loop looks at (it runs while osd or shutdown is on; its text is in Comic Relief or Univers, as
     *  font says): a change starts it anew */
    static final int[] OSD_LOOP = {OSD, FONT, SHUTDOWN};

    /** the switches that are off unless A7HACKS.INI says on (also the helper's default: SW_DEFAULT) */
    static final int[] DEFAULT_OFF = {FONT, ACCENT, NFC, OSD};

    private final boolean[] on = new boolean[NAMES.length];
    /** accentcolor's hue (AccentHue.DEFAULT, the slider's start, unless A7HACKS.INI has one) */
    private int hue = AccentHue.DEFAULT;
    /** Sony's Yellow in RGB (Y 210, Cb 16, Cr 146): what peaking off shows, and the picker's start until a colour is
     *  chosen */
    static final int PEAK_DEFAULT = 0xFFFF00;
    /** peaking's own colour, RGB */
    private int peak = PEAK_DEFAULT;
    /** peaking takes the accent colour instead (peaking = accent; the default) */
    private boolean peakAccent = true;
    /** the NFC tag's link ("" until A7HACKS.INI or the settings give one; nfc can only be on with one) */
    private String nfcUrl = "";
    /** the longest link the helper can put on the tag (one NDEF record of at most 255 bytes) */
    static final int NFC_MAX = 250;
    /** shutdown's time in ms: the default, the least, the most */
    static final int SHUTDOWN_DEFAULT = 3000, SHUTDOWN_MIN = 500, SHUTDOWN_MAX = 60000;
    /** how long the shutdown picture stays, ms (SHUTDOWN_DEFAULT unless A7HACKS.INI has a number) */
    private int shutdownMs = SHUTDOWN_DEFAULT;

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
            Integer ms = g == SHUTDOWN ? parseSecs(v) : null;
            if (v.equals("on") && g != ACCENT && g != PEAKING && g != NFC) s.on[g] = true;
            else if (ms != null) {
                s.on[g] = true;
                s.shutdownMs = ms;
            }
            else if (v.equals("off")) s.on[g] = false;
            else if (g == ACCENT && AccentHue.parse(v) != null) {
                int h = AccentHue.parse(v);
                s.on[g] = h != 0;
                if (h != 0) s.hue = h;
            } else if (g == PEAKING && parseColour(v) != null) {
                s.on[g] = true;
                s.peak = parseColour(v);
                s.peakAccent = false;
            } else if (g == PEAKING && v.trim().equalsIgnoreCase("accent")) {
                s.on[g] = true;
                s.peakAccent = true;
            } else if (g == NFC && validUrl(v)) {
                s.on[g] = true;
                s.nfcUrl = v.trim();
            } else log.log("A7HACKS.INI: " + NAMES[g] + " = " + v + "? (" + (g == ACCENT ? "off or a hue, -999 .. 999"
                : g == PEAKING ? "off, a colour (RRGGBB) or accent"
                : g == NFC ? "off or a link, at most " + NFC_MAX + " characters, no spaces"
                : g == SHUTDOWN ? "off or seconds, 0.5 .. " + SHUTDOWN_MAX / 1000 : "on or off")
                + "), using " + (s.on[g] ? "on" : "off"));
        }
        return s;
    }

    interface Log { void log(String line); }

    /** A7HACKS.INI's colour (RRGGBB, six hex digits, either case) as RGB, or null */
    static Integer parseColour(String v) {
        v = v.trim();
        return v.matches("[0-9A-Fa-f]{6}") ? Integer.valueOf(Integer.parseInt(v, 16)) : null;
    }

    /** shutdown's seconds ("3", "2.75": at most 3 decimals) as ms (SHUTDOWN_MIN .. SHUTDOWN_MAX), or null */
    static Integer parseSecs(String v) {
        v = v.trim();
        if (!v.matches("[0-9]{1,2}(\\.[0-9]{1,3})?")) return null;
        int dot = v.indexOf('.');
        String frac = dot < 0 ? "" : v.substring(dot + 1);
        int n = Integer.parseInt(dot < 0 ? v : v.substring(0, dot)) * 1000 + (frac.length() == 0 ? 0
            : Integer.parseInt((frac + "00").substring(0, 3)));
        return n >= SHUTDOWN_MIN && n <= SHUTDOWN_MAX ? Integer.valueOf(n) : null;
    }

    /** ms as A7HACKS.INI's seconds: "3", "2.5", "2.75" */
    static String secs(int ms) {
        String f = String.format(java.util.Locale.US, "%d.%03d", ms / 1000, ms % 1000);
        return f.replaceAll("\\.?0+$", "");
    }

    /** a link the NFC tag can hold: a scheme ("https:", "tel:", ...), printable ASCII without spaces, at most
     *  NFC_MAX characters (the helper's nfcbuild takes the same) */
    static boolean validUrl(String v) {
        v = v.trim();
        return v.length() <= NFC_MAX && v.matches("[A-Za-z][A-Za-z0-9+.-]*:[\\x21-\\x7E]+");
    }

    boolean get(int g) { return on[g]; }

    void set(int g, boolean v) { on[g] = v; }

    /** accentcolor's hue (-179 .. 180, never 0) */
    int hue() { return hue; }

    void setHue(int h) { h = AccentHue.norm(h); if (h != 0) hue = h; }

    /** accentcolor's value in A7HACKS.INI: off, or the hue */
    String accentValue() { return on[ACCENT] ? String.valueOf(hue) : "off"; }

    /** peaking's own colour (RGB, even while it is off or takes the accent's: the picker's start) */
    int peak() { return peak; }

    void setPeak(int rgb) { peak = rgb & 0xFFFFFF; }

    boolean peakAccent() { return peakAccent; }

    /** the NFC tag's link ("" if there is none, even while nfc is off: the settings' text field's start) */
    String nfcUrl() { return nfcUrl; }

    void setNfcUrl(String u) { nfcUrl = u.trim(); }

    /** nfc's value in A7HACKS.INI: off, or the link */
    String nfcValue() { return on[NFC] ? nfcUrl : "off"; }

    void setPeakAccent(boolean v) { peakAccent = v; }

    /** how long the shutdown picture stays, in ms (even while shutdown is off: the settings' slider's start) */
    int shutdownMs() { return shutdownMs; }

    void setShutdownMs(int n) { if (n >= SHUTDOWN_MIN && n <= SHUTDOWN_MAX) shutdownMs = n; }

    /** shutdown's value in A7HACKS.INI: off, or the seconds */
    String shutdownValue() { return on[SHUTDOWN] ? secs(shutdownMs) : "off"; }

    /** the accent colour (RGB) for a hue: Sony's orange turned (0: Sony's orange itself) */
    static int accentRgb(boolean accentOn, int hue) { return AccentHue.colours(accentOn ? hue : 0)[0]; }

    /** the colour peaking's Custom gets (RGB): its own, or the accent colour */
    int peakColour() { return peakAccent ? accentRgb(on[ACCENT], hue) : peak; }

    /** peaking's value in A7HACKS.INI: off, the colour, or accent */
    String peakValue() {
        return !on[PEAKING] ? "off" : peakAccent ? "accent" : String.format(java.util.Locale.US, "%06X", peak);
    }

    /** any of these on? */
    boolean any(int[] gs) {
        for (int g : gs) if (on[g]) return true;
        return false;
    }

    /** these the same in o (null: not the same)? */
    boolean same(Switches o, int[] gs) {
        if (o == null) return false;
        for (int g : gs)
            if (on[g] != o.on[g] || (g == ACCENT && on[g] && hue != o.hue) || (g == NFC && on[g] && !nfcUrl.equals(o.nfcUrl))
                || (g == SHUTDOWN && on[g] && shutdownMs != o.shutdownMs))
                return false;
        return true;
    }

    /** the helper's file: the names of the ones on */
    String words() {
        StringBuilder b = new StringBuilder();
        for (int g = 0; g < NAMES.length; g++)
            if (on[g]) b.append(b.length() > 0 ? " " : "").append(NAMES[g])
                .append(g == ACCENT ? "=" + hue : g == NFC ? "=" + nfcUrl : g == SHUTDOWN ? "=" + secs(shutdownMs) : "");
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
