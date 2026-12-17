package nl.peetz0r.a7hacks;

import java.util.ArrayList;
import java.util.List;

/**
 * The SSH/SFTP service's section of A7HACKS.INI. The service itself (liba7ssh.so --run, native/ssh/a7ssh/, the INI in settings.c) reads
 * the whole section; the app only needs "enabled" (the settings' checkbox, and whether the root loop runs) and
 * the section as a whole (a changed one: the loop starts anew, with the new keys and options); the settings
 * screen also shows and sets sftp and shell.
 *
 *   [ssh]
 *   enabled = on          # the server, over Wi-Fi, while airplane mode is off
 *   sftp = ro             # off, ro (nothing written) or rw
 *   shell = off           # a root shell: off, ro (the card and the flash read-only for it) or rw
 *   key = ssh-ed25519 AAAA... you@pc   # a public key allowed in as root, one line per key
 *   listen = any          # or one address
 *   port = 22
 *   ntp = pool.ntp.org    # the time server the camera's clock is set from, once per connection; off: none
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

    /** the values sftp and shell take: off, ro (read only), rw */
    static final String[] MODES = {"off", "ro", "rw"};
    static final String SFTP_DEFAULT = "ro", SHELL_DEFAULT = "off";

    /** KEY's value in this section (section() of A7HACKS.INI), lower case; null when it isn't there */
    private static String value(String section, String key) {
        if (section == null) return null;
        for (String line : section.split("\n")) {
            int eq = line.indexOf('=');
            if (eq > 0 && line.substring(0, eq).trim().equalsIgnoreCase(key)) return line.substring(eq + 1).trim().toLowerCase();
        }
        return null;
    }

    /** enabled = on in this section (section() of A7HACKS.INI) */
    static boolean enabled(String section) {
        String v = value(section, "enabled");
        return v != null && (v.equals("on") || v.equals("yes") || v.equals("true") || v.equals("1"));
    }

    /** sftp's or shell's mode in this section, one of MODES (the default when it isn't there or not one of them, as
     *  liba7ssh reads it) */
    static String mode(String section, String key) {
        String v = value(section, key);
        for (String m : MODES) if (m.equals(v)) return m;
        return key.equals("shell") ? SHELL_DEFAULT : SFTP_DEFAULT;
    }

    /** A7HACKS.INI with enabled, sftp and shell set in [ssh], the rest as it was (comments too); a key that isn't there
     *  yet goes right below [ssh]. No [ssh] yet: one at the end, with an example key line to fill in, unless the
     *  service stays off with the default modes (then the file stays as it is). */
    static String with(String text, boolean on, String sftp, String shell) {
        String[] keys = {"enabled", "sftp", "shell"}, values = {on ? "on" : "off", sftp, shell};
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
                in = line.substring(1, line.length() - 1).trim().equalsIgnoreCase("ssh");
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
        if (!found && (on || !sftp.equals(SFTP_DEFAULT) || !shell.equals(SHELL_DEFAULT))) {
            if (out.size() > 0 && out.get(out.size() - 1).trim().length() > 0) out.add("");
            out.add("[ssh]");
            out.add(pad("enabled = " + values[0]) + "# SSH/SFTP server over Wi-Fi, while airplane mode is off");
            out.add(pad("sftp = " + sftp) + "# off, ro (nothing written) or rw");
            out.add(pad("shell = " + shell) + "# root shell: off, ro (card and flash read-only) or rw");
            out.add("#key = ssh-ed25519 AAAA... you@pc # a public key allowed in as root, one line per key");
        }
        StringBuilder b = new StringBuilder();
        for (String l : out) b.append(l).append('\n');
        return b.toString();
    }

    /** the keys not seen in this [ssh] section, right below its header */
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
