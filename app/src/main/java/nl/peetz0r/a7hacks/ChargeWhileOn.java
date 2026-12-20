package nl.peetz0r.a7hacks;

import java.util.ArrayList;
import java.util.List;

/**
 * Charging while the camera is on: A7HACKS.INI's section of its own.
 *
 *   [charge_while_on]
 *   enabled = on              # off: the camera as Sony made it (USB screens for any cable, no charging while on)
 *   current_charger = 1400    # a charger or power bank (anything without a computer): off, 500, 900 or 1400 (mA)
 *   current_computer = 500    # a computer (USB mode as usual): off, 500, 900 or 1400 (mA)
 *
 * No section, or a key missing: the defaults above. The camera can't tell a charger from a computer port while on
 * (it only knows while off), only whether a computer answers, so these are fixed currents, not what the port
 * offers: 500 is what any computer's port allows, 1400 what Sony's own charging uses with a charger. "off": no
 * charging, but no USB screens either. The helper's loop (liba7hacks.so --charge-loop, native/helper/charge.c) gets
 * them as "charge=CHARGER,COMPUTER" in the switches file (word); the app starts it while enabled is on, and anew
 * when the section changes. Pure Java, so it can be tested on a PC.
 */
final class ChargeWhileOn {
    private ChargeWhileOn() {}

    static final String SECTION = "charge_while_on";
    /** the values the currents take, and what the settings' lists show for them */
    static final String[] CURRENTS = {"off", "500", "900", "1400"};
    static final String[] LABELS = {"Off", "500 mA", "900 mA", "1.4 A"};
    static final String CHARGER_DEFAULT = "1400", COMPUTER_DEFAULT = "500";

    /** the section's lines (comments and blank lines out, trimmed), joined by newlines; "" if there is none, null for
     *  no file */
    static String section(String text) {
        if (text == null) return null;
        StringBuilder b = new StringBuilder();
        boolean in = false;
        for (String raw : text.split("\r?\n")) {
            String line = LensProfiles.clean(raw);
            if (line.length() == 0) continue;
            if (line.startsWith("[") && line.endsWith("]")) {
                in = line.substring(1, line.length() - 1).trim().equalsIgnoreCase(SECTION);
                continue;
            }
            if (in) b.append(line).append('\n');
        }
        return b.toString();
    }

    /** KEY's value in this section, lower case; null when it isn't there */
    private static String value(String section, String key) {
        if (section == null) return null;
        for (String line : section.split("\n")) {
            int eq = line.indexOf('=');
            if (eq > 0 && line.substring(0, eq).trim().equalsIgnoreCase(key)) return line.substring(eq + 1).trim().toLowerCase();
        }
        return null;
    }

    /** enabled, on unless the section says off (no section: on) */
    static boolean enabled(String section) {
        String v = value(section, "enabled");
        return v == null || !(v.equals("off") || v.equals("no") || v.equals("false") || v.equals("0"));
    }

    /** current_charger's or current_computer's value, one of CURRENTS (its default when missing or not one of them) */
    static String current(String section, String key) {
        String v = value(section, key);
        if (v != null && v.endsWith("ma")) v = v.substring(0, v.length() - 2).trim();
        for (String c : CURRENTS) if (c.equals(v)) return c;
        return key.equals("current_computer") ? COMPUTER_DEFAULT : CHARGER_DEFAULT;
    }

    /** a value as a warning for the log, or null when it is fine (missing is fine) */
    static String problem(String section) {
        for (String key : new String[] {"current_charger", "current_computer"}) {
            String v = value(section, key);
            if (v != null && !java.util.Arrays.asList(CURRENTS).contains(v.endsWith("ma") ? v.substring(0, v.length() - 2).trim() : v))
                return "A7HACKS.INI: [" + SECTION + "] " + key + " = " + v + "? (off, 500, 900 or 1400), using " + current(section, key);
        }
        return null;
    }

    /** " charge=CHARGER,COMPUTER" (mA, 0 = off) for the switches file while enabled; "" while off or not read */
    static String word(String section) {
        if (section == null || !enabled(section)) return "";
        return " charge=" + ma(current(section, "current_charger")) + "," + ma(current(section, "current_computer"));
    }

    private static String ma(String v) { return v.equals("off") ? "0" : v; }

    /** A7HACKS.INI with enabled and the two currents set in the section, the rest as it was (comments too); a key that
     *  isn't there yet goes right below the header. No section yet: one at the end, unless everything is as the
     *  defaults (then the file stays as it is). */
    static String with(String text, boolean on, String charger, String computer) {
        String[] keys = {"enabled", "current_charger", "current_computer"}, values = {on ? "on" : "off", charger, computer};
        String[] lines = text == null ? new String[0] : text.split("\r?\n", -1);
        if (lines.length > 0 && lines[lines.length - 1].length() == 0)
            lines = java.util.Arrays.copyOf(lines, lines.length - 1);
        List<String> out = new ArrayList<String>();
        boolean in = false, found = false;
        boolean[] done = new boolean[keys.length];
        int header = -1;
        for (String raw : lines) {
            String line = LensProfiles.clean(raw);
            if (line.startsWith("[") && line.endsWith("]")) {
                if (in) missing(out, header, keys, values, done);
                in = line.substring(1, line.length() - 1).trim().equalsIgnoreCase(SECTION);
                if (in) { header = out.size(); found = true; }
                out.add(raw);
                continue;
            }
            int eq = line.indexOf('=');
            if (in && eq > 0) {
                String k = line.substring(0, eq).trim();
                int i = 0;
                while (i < keys.length && !(keys[i].equalsIgnoreCase(k) && !done[i])) i++;
                if (i < keys.length) { out.add(IniFile.withValue(raw, values[i])); done[i] = true; continue; }
            }
            out.add(raw);
        }
        if (in) missing(out, header, keys, values, done);
        if (!found && (!on || !charger.equals(CHARGER_DEFAULT) || !computer.equals(COMPUTER_DEFAULT))) {
            if (out.size() > 0 && out.get(out.size() - 1).trim().length() > 0) out.add("");
            out.add("[" + SECTION + "]");
            out.add(pad("enabled = " + values[0]) + "# off: USB as Sony made it (no charging while on)");
            out.add(pad("current_charger = " + charger) + "# charger or power bank: off, 500, 900 or 1400 (mA)");
            out.add(pad("current_computer = " + computer) + "# computer (USB mode as usual): off, 500, 900 or 1400");
        }
        StringBuilder b = new StringBuilder();
        for (String l : out) b.append(l).append('\n');
        return b.toString();
    }

    /** the keys not seen in this section, right below its header */
    private static void missing(List<String> out, int header, String[] keys, String[] values, boolean[] done) {
        int at = header + 1;
        for (int i = 0; i < keys.length; i++)
            if (!done[i]) { out.add(at++, keys[i] + " = " + values[i]); done[i] = true; }
    }

    private static String pad(String s) {
        StringBuilder b = new StringBuilder(s);
        do b.append(' '); while (b.length() < 34);
        return b.toString();
    }
}
