package nl.peetz0r.a7hacks;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * A7HACKS.INI with the settings screen's values in its [config] section: the switches, each on or off (accentcolor:
 * off or its hue; peaking: off or its colour; nfc: off or its link; shutdown: off or its seconds), and the timezone. Only the values change; everything else stays as it was, comments included (a comment after a value
 * keeps its column where it can), and so do the lenses. A key that isn't there yet goes at the end of the [config]
 * section, a section that isn't there yet goes first; no timezone is "timezone = off"; keys that were switches once
 * (Switches.GONE) go. Pure Java, so it can be tested on a PC.
 */
final class IniFile {
    private IniFile() {}

    /** text: the file as it is (null: there is none); timezone: null or empty for off. */
    static String withConfig(String text, Switches sw, String timezone) {
        Map<String, String> values = new HashMap<String, String>();     // key (lower case) -> new value, in order:
        List<String> keys = new ArrayList<String>();
        for (int g = 0; g < Switches.NAMES.length; g++) {
            keys.add(Switches.NAMES[g]);
            values.put(Switches.NAMES[g].toLowerCase(), g == Switches.ACCENT ? sw.accentValue()
                : g == Switches.PEAKING ? sw.peakValue() : g == Switches.NFC ? sw.nfcValue()
                : g == Switches.SHUTDOWN ? sw.shutdownValue() : sw.get(g) ? "on" : "off");
        }
        keys.add("timezone");
        values.put("timezone", timezone != null && timezone.length() > 0 ? timezone : "off");

        String[] lines = text == null ? new String[0] : text.split("\r?\n", -1);
        if (lines.length > 0 && lines[lines.length - 1].length() == 0)      // the last line's newline
            lines = java.util.Arrays.copyOf(lines, lines.length - 1);
        List<String> out = new ArrayList<String>();
        Set<String> seen = new HashSet<String>();
        boolean inConfig = false, hadConfig = false;
        int end = -1;                    // where the first [config] section's content ends in out (missing keys go there)
        for (String raw : lines) {
            String line = LensProfiles.clean(raw);
            if (line.startsWith("[") && line.endsWith("]")) {
                if (inConfig && end < 0) end = lastContent(out);
                inConfig = line.substring(1, line.length() - 1).trim().equalsIgnoreCase("config");
                hadConfig |= inConfig;
                out.add(raw);
                continue;
            }
            int eq = line.indexOf('=');
            if (inConfig && eq >= 0) {
                String key = line.substring(0, eq).trim().toLowerCase();
                if (java.util.Arrays.asList(Switches.GONE).contains(key)) continue;    // not a switch any more
                if (values.containsKey(key)) {
                    out.add(withValue(raw, values.get(key)));
                    seen.add(key);
                    continue;
                }
            }
            out.add(raw);
        }
        if (inConfig && end < 0) end = lastContent(out);

        List<String> missing = new ArrayList<String>();
        for (String k : keys)
            if (values.containsKey(k.toLowerCase()) && !seen.contains(k.toLowerCase()))
                missing.add(k + " = " + values.get(k.toLowerCase()));
        if (!hadConfig) {
            List<String> block = new ArrayList<String>();
            block.add("[config]");
            block.addAll(missing);
            block.add("");
            out.addAll(0, block);
        } else out.addAll(end, missing);

        StringBuilder b = new StringBuilder();
        for (String l : out) b.append(l).append('\n');
        return b.toString();
    }

    /** after the last line in out that isn't empty (so new keys go before the blank lines that end a section) */
    private static int lastContent(List<String> out) {
        int i = out.size();
        while (i > 0 && out.get(i - 1).trim().length() == 0) i--;
        return i;
    }

    /** "key = old    # comment" with the new value; the comment stays in its column if there is room (else one space
     *  after the value) */
    static String withValue(String raw, String value) {
        int eq = raw.indexOf('=');
        int hash = raw.indexOf('#', eq);
        String head = raw.substring(0, eq + 1) + " " + value;
        if (hash < 0) return head;
        StringBuilder b = new StringBuilder(head);
        do b.append(' '); while (b.length() < hash);
        return b.append(raw.substring(hash)).toString();
    }
}
