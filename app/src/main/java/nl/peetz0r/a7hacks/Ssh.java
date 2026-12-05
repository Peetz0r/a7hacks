package nl.peetz0r.a7hacks;

import java.util.ArrayList;
import java.util.List;

/**
 * The SSH/SFTP service's section of A7HACKS.INI. The service itself (liba7ssh.so --run, native/ssh/a7ssh.c) reads
 * the whole section; the app only needs "enabled" (the settings' checkbox, and whether the root loop runs) and
 * the section as a whole (a changed one: the loop starts anew, with the new keys and options).
 *
 *   [ssh]
 *   enabled = on          # the server, over Wi-Fi, while airplane mode is off
 *   readonly = on         # SFTP only, nothing written (no shell)
 *   key = ssh-ed25519 AAAA... you@pc   # a public key allowed in as root, one line per key
 *   listen = any          # or one address
 *   port = 22
 *   hostname = a7
 *
 * As everywhere in A7HACKS.INI, a # starts a comment. Pure Java, so it can be tested on a PC.
 */
final class Ssh {
    private Ssh() {}

    /** the [ssh] section's lines (comments and blank lines out, trimmed), joined by newlines; "" if there is none,
     *  null for no file */
    static String section(String text) {
        if (text == null) return null;
        StringBuilder b = new StringBuilder();
        boolean in = false;
        for (String raw : text.split("\r?\n")) {
            String line = LensProfiles.clean(raw);
            if (line.length() == 0) continue;
            if (line.startsWith("[") && line.endsWith("]")) {
                in = line.substring(1, line.length() - 1).trim().equalsIgnoreCase("ssh");
                continue;
            }
            if (in) b.append(line).append('\n');
        }
        return b.toString();
    }

    /** enabled = on in this section (section() of A7HACKS.INI) */
    static boolean enabled(String section) {
        if (section == null) return false;
        for (String line : section.split("\n")) {
            int eq = line.indexOf('=');
            if (eq > 0 && line.substring(0, eq).trim().equalsIgnoreCase("enabled")) {
                String v = line.substring(eq + 1).trim().toLowerCase();
                return v.equals("on") || v.equals("yes") || v.equals("true") || v.equals("1");
            }
        }
        return false;
    }

    /** A7HACKS.INI with enabled = on or off in [ssh], the rest as it was (comments too). No [ssh] yet: on adds
     *  one at the end, with readonly on and an example key line to fill in; off leaves the file alone. */
    static String withEnabled(String text, boolean on) {
        String value = on ? "on" : "off";
        String[] lines = text == null ? new String[0] : text.split("\r?\n", -1);
        if (lines.length > 0 && lines[lines.length - 1].length() == 0)
            lines = java.util.Arrays.copyOf(lines, lines.length - 1);
        List<String> out = new ArrayList<String>();
        boolean in = false, done = false;
        int header = -1;
        for (String raw : lines) {
            String line = LensProfiles.clean(raw);
            if (line.startsWith("[") && line.endsWith("]")) {
                if (in && !done) { out.add(header + 1, "enabled = " + value); done = true; }
                in = line.substring(1, line.length() - 1).trim().equalsIgnoreCase("ssh");
                if (in) header = out.size();
                out.add(raw);
                continue;
            }
            int eq = line.indexOf('=');
            if (in && !done && eq > 0 && line.substring(0, eq).trim().equalsIgnoreCase("enabled")) {
                out.add(IniFile.withValue(raw, value));
                done = true;
                continue;
            }
            out.add(raw);
        }
        if (in && !done) { out.add(header + 1, "enabled = " + value); done = true; }
        if (!done && on) {
            if (out.size() > 0 && out.get(out.size() - 1).trim().length() > 0) out.add("");
            out.add("[ssh]");
            out.add("enabled = on                      # SSH/SFTP server over Wi-Fi, while airplane mode is off");
            out.add("readonly = on                     # SFTP only, nothing written (no shell)");
            out.add("#key = ssh-ed25519 AAAA... you@pc # a public key allowed in as root, one line per key");
        }
        StringBuilder b = new StringBuilder();
        for (String l : out) b.append(l).append('\n');
        return b.toString();
    }
}
