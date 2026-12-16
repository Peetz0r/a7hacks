package nl.peetz0r.a7hacks;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.util.HashMap;
import java.util.Map;
import java.util.TreeMap;

/**
 * Lens profiles, keyed by the SteadyShot focal length in mm. INI-style text file, A7HACKS.INI in the root of the SD card:
 *
 *   # a # starts a comment, on any line (also after a section or a value), so # can't be part of a value
 *   [135]
 *   model = Yashica ML 135mm f/2.8
 *   aperture = 2.8
 *
 * model -> EXIF LensModel (at most 64 bytes), aperture -> MaxApertureValue. Both are optional; the focal length
 * itself always comes from the section name. Other keys are ignored.
 *
 * Options go in a [config] section: the switches, each on or off (accentcolor: off or a hue; peaking: off, a
 * colour or accent; nfc: off or a link; the default: on, but font, accentcolor and nfc off;
 * Switches.java says what each one does):
 *
 *   [config]
 *   font = on           # Comic Relief: the menu font, the icons' and the pictures' lettering
 *   accentcolor = 75    # Sony's orange accent turned 75 degrees, to green (pictures and text)
 *   time24 = on         # the time in 24 hours
 *   manuallens = on     # manual lens: EXIF lens info, ISO AUTO, the focal length for F--, "Manual Focal Length"
 *   displevel = on      # DISP's Level with the histogram
 *   peaking = accent    # focus peaking's "Custom" colour instead of Yellow: the accent colour, or RRGGBB
 *   filesystem = on     # SD card: file names in any case, long names, files' offset from UTC
 *   nfc = https://example.org/   # the NFC tag: this link instead of Sony's Wi-Fi details (airplane mode off)
 *
 * A change takes effect when the card goes back in (or at Restart); the pictures (font, accentcolor) only fully once the
 * camera starts afresh (battery and USB out).
 *
 * and one that isn't on or off:
 *
 *   timezone = Europe/Amsterdam   # IANA time zone name: the camera's Area and summer time are kept as its
 *                                 # rules say (SummerTime.java); off (or none, or a name tzdata doesn't know):
 *                                 # the camera's time zone is left alone
 */
public final class LensProfiles {
    public static final class Profile {
        public int mm;
        public String model;
        public double aperture = 0;
    }

    private LensProfiles() {}

    public static Map<Integer, Profile> parse(String text) {
        Map<Integer, Profile> map = new HashMap<Integer, Profile>();
        Profile cur = null;
        for (String raw : text.split("\\r?\\n")) {
            String line = clean(raw);
            if (line.length() == 0) continue;
            if (line.startsWith("[") && line.endsWith("]")) {
                cur = null;
                try {
                    int mm = Integer.parseInt(line.substring(1, line.length() - 1).trim());
                    if (mm >= 1 && mm <= 9999) { cur = new Profile(); cur.mm = mm; map.put(mm, cur); }
                } catch (NumberFormatException e) { /* ignore this section */ }
                continue;
            }
            int eq = line.indexOf('=');
            if (cur == null || eq < 0) continue;
            String key = line.substring(0, eq).trim().toLowerCase();
            String val = line.substring(eq + 1).trim();
            if (val.length() == 0) continue;
            try {
                if (key.equals("model")) cur.model = val.length() > 120 ? val.substring(0, 120) : val;
                else if (key.equals("aperture")) {
                    double a = Double.parseDouble(val.replace("f/", "").trim());
                    if (a > 0 && a < 1000) cur.aperture = a;
                }
            } catch (NumberFormatException e) { /* ignore this line */ }
        }
        return map;
    }

    /** A line without its comment (from the first #) and the white space around what is left. */
    static String clean(String raw) {
        int hash = raw.indexOf('#');
        return (hash >= 0 ? raw.substring(0, hash) : raw).trim();
    }

    /** The keys of the [config] section (lower case), or an empty map. */
    public static Map<String, String> parseOptions(String text) {
        Map<String, String> map = new HashMap<String, String>();
        boolean in = false;
        for (String raw : text.split("\\r?\\n")) {
            String line = clean(raw);
            if (line.length() == 0) continue;
            if (line.startsWith("[") && line.endsWith("]")) {
                in = line.substring(1, line.length() - 1).trim().equalsIgnoreCase("config");
                continue;
            }
            int eq = line.indexOf('=');
            if (!in || eq < 0) continue;
            String val = line.substring(eq + 1).trim();
            map.put(line.substring(0, eq).trim().toLowerCase(), val);
        }
        return map;
    }

    /** The [config] options from the first of these files that exists; empty if none. */
    public static Map<String, String> loadOptions(File[] files) {
        String text = readFirst(files);
        return text == null ? new HashMap<String, String>() : parseOptions(text);
    }

    private static String readFirst(File[] files) {
        if (files == null) return null;
        for (File f : files) {
            if (f == null || !f.isFile()) continue;
            try {
                BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), "UTF-8"));
                try {
                    StringBuilder sb = new StringBuilder();
                    String l;
                    while ((l = r.readLine()) != null && sb.length() < 100000) sb.append(l).append('\n');
                    return sb.toString();
                } finally {
                    r.close();
                }
            } catch (IOException e) {
                return null;
            }
        }
        return null;
    }

    /** All profiles from the first of these files that exists, sorted by focal length; empty if none. */
    public static TreeMap<Integer, Profile> loadAll(File[] files) {
        TreeMap<Integer, Profile> out = new TreeMap<Integer, Profile>();
        if (files == null) return out;
        for (File f : files) {
            if (f == null || !f.isFile()) continue;
            try {
                BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), "UTF-8"));
                try {
                    StringBuilder sb = new StringBuilder();
                    String l;
                    while ((l = r.readLine()) != null && sb.length() < 100000) sb.append(l).append('\n');
                    out.putAll(parse(sb.toString()));
                } finally {
                    r.close();
                }
            } catch (IOException e) { /* show what we have */ }
            break;
        }
        return out;
    }
}
