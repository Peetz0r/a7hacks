package nl.peetz0r.a7hacks;

import java.util.ArrayList;
import java.util.List;

/**
 * A7HACKS.INI with a new [config] section (the settings screen's): the switches, each on or off, and the timezone.
 * Everything else stays as it was, the lenses with their comments too; the old [config] section goes (its comments
 * with it), and the new one takes its place, or goes first if there was none. Pure Java, so it can be tested on a PC.
 */
final class IniFile {
    private IniFile() {}

    /** text: the file as it is (null: there is none); timezone: null or empty for none. */
    static String withConfig(String text, Switches sw, String timezone) {
        List<String> block = new ArrayList<String>();
        block.add("[config]");
        for (int g = 0; g < Switches.NAMES.length; g++) block.add(Switches.NAMES[g] + " = " + (sw.get(g) ? "on" : "off"));
        if (timezone != null && timezone.length() > 0) block.add("timezone = " + timezone);
        block.add("");
        List<String> out = new ArrayList<String>();
        boolean inConfig = false, done = false;
        String[] lines = text == null ? new String[0] : text.split("\r?\n", -1);
        for (String raw : lines) {
            String line = LensProfiles.clean(raw);
            if (line.startsWith("[") && line.endsWith("]")) {
                inConfig = line.substring(1, line.length() - 1).trim().equalsIgnoreCase("config");
                if (inConfig) {
                    if (!done) { out.addAll(block); done = true; }
                    continue;
                }
            }
            if (!inConfig) out.add(raw);
        }
        if (!done) out.addAll(0, block);
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < out.size(); i++) {
            if (i > 0) b.append('\n');
            b.append(out.get(i));
        }
        String r = b.toString();
        return r.endsWith("\n") ? r : r + "\n";
    }
}
