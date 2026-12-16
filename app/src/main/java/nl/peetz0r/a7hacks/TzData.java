package nl.peetz0r.a7hacks;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.StringReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.GZIPInputStream;

/**
 * IANA's time zone database (tzdata), read the way zic reads it: the Rule, Zone and Link lines of its source files.
 * Only what is needed to answer one question: how far from UTC is a zone at a given moment (standard time plus
 * summer time). Takes either IANA's own release tarball (tzdataYYYYx.tar.gz, as downloaded, or un-gzipped: the
 * Android build un-gzips a .gz asset, so the APK holds tzdataYYYYx.tar) or one zic input file,
 * such as the tzdata.zi a tz build makes (Linux distributions ship it as /usr/share/zoneinfo/tzdata.zi).
 * Keywords may be shortened as zic allows ("R", "Ja", "lastSu"), which is how tzdata.zi is written.
 * Read lazily: at first only an index (where each Zone and each rule set's lines are, every Link), straight from the
 * bytes; a zone and its rules are parsed the first time they are asked for. Parsing all of it took 11 s on the
 * camera, and its garbage made the app's screens stall (2026-12-16).
 */
final class TzData {
    /** The files of a tzdata tarball that zic reads by default (not backzone, which only changes the past). */
    private static final String[] PARTS = {"africa", "antarctica", "asia", "australasia", "europe", "northamerica",
        "southamerica", "etcetera", "backward"};
    private static final int MAX_FILE = 4 << 20, MAX_TOTAL = 16 << 20;

    private static final String[] MONTHS = {"January", "February", "March", "April", "May", "June", "July",
        "August", "September", "October", "November", "December"};
    private static final String[] DAYS = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
        "Saturday"};

    /** "2026f", or "unknown" for a zic input file that doesn't say. */
    final String version;
    /** the source files' bytes; where a line is: file index << 32 | offset */
    private final List<byte[]> files = new ArrayList<byte[]>();
    private final List<String> fileNames = new ArrayList<String>();
    private final Map<String, Long> zoneAt = new HashMap<String, Long>();
    private final Map<String, List<Long>> rulesAt = new HashMap<String, List<Long>>();
    private final Map<String, String> links = new HashMap<String, String>();
    /** zones and rule sets parsed so far */
    private final Map<String, List<Rule>> rules = new HashMap<String, List<Rule>>();
    private final Map<String, List<Era>> zones = new HashMap<String, List<Era>>();
    /** why the last zone asked for couldn't be read (resolve gave null), or null */
    String error;

    /** One Rule line. ON: kind 0 = day d, 1 = the last weekday w, 2 = the first w on or after d, 3 = the last w on
     *  or before d. AT in seconds, with zic's suffix: 'w' wall clock, 's' standard time, 'u' UTC. */
    private static final class Rule {
        int from, to, month, kind, d, w, at, save;
        char atType;
        String letter;         // LETTER/S ("-": "")
    }

    /** One Zone line or continuation line: standard offset, rules (a name, or a fixed save), until when. */
    private static final class Era {
        int stdoff;
        String format;         // FORMAT: "CE%sT", "GMT/BST", "%z", "EST"
        String rules;          // null: "-" or a fixed amount (save)
        int save;
        boolean hasUntil;
        int uy, um = 1, ukind, ud = 1, uw, uat;
        char uType = 'w';
    }

    private TzData(String version) { this.version = version; }

    /** What a stream holds: 'g' a gzipped tarball, 't' a tarball, 'z' anything else (a zic input file). */
    private static char kind(java.io.BufferedInputStream b) throws IOException {
        byte[] h = new byte[512];
        b.mark(h.length);
        int n = 0, k;
        while (n < h.length && (k = b.read(h, n, h.length - n)) > 0) n += k;
        b.reset();
        if (n >= 2 && (h[0] & 255) == 0x1f && (h[1] & 255) == 0x8b) return 'g';
        if (n == 512 && new String(h, 257, 5, "US-ASCII").equals("ustar")) return 't';
        return 'z';
    }

    /** Reads a tarball (gzipped or not) or a zic input file (text). */
    static TzData read(InputStream in) throws IOException {
        java.io.BufferedInputStream b = new java.io.BufferedInputStream(in);
        char k = kind(b);
        if (k != 'z') return readTarball(k == 'g' ? new GZIPInputStream(b) : b);
        String text = readText(b, MAX_FILE);
        String v = "unknown";
        BufferedReader r = new BufferedReader(new StringReader(text));
        for (int i = 0; i < 5; i++) {
            String l = r.readLine();
            if (l == null) break;
            if (l.startsWith("# version ")) { v = l.substring(10).trim(); break; }
        }
        TzData t = new TzData(v);
        t.index("zic input", text.getBytes("UTF-8"));
        t.check();
        return t;
    }

    /** Only the version: the "version" file of a tarball, or the "# version" line of a zic input file; null if none. */
    static String peekVersion(InputStream in) throws IOException {
        java.io.BufferedInputStream b = new java.io.BufferedInputStream(in);
        char k = kind(b);
        if (k != 'z') {
            Map<String, String> files = untar(k == 'g' ? new GZIPInputStream(b) : b, true);
            String v = files.get("version");
            return v == null ? null : v.trim();
        }
        BufferedReader r = new BufferedReader(new InputStreamReader(b, "UTF-8"));
        for (int i = 0; i < 5; i++) {
            String l = r.readLine();
            if (l == null) break;
            if (l.startsWith("# version ")) return l.substring(10).trim();
        }
        return null;
    }

    /** Only the zone and link names (Zone NAME ..., Link TARGET NAME), sorted, from a tarball or a zic input file:
     *  without the rules, and straight from the bytes (Strings only for the names: the camera's Java stops every
     *  thread, the screen's too, to clear away garbage, and a String per line of tzdata was a lot of it). */
    static List<String> names(InputStream in) throws IOException {
        java.io.BufferedInputStream b = new java.io.BufferedInputStream(in);
        char k = kind(b);
        java.util.Collection<byte[]> files;
        if (k != 'z') files = untarBytes(k == 'g' ? new GZIPInputStream(b) : b, false).values();
        else files = java.util.Collections.singletonList(readText(b, MAX_FILE).getBytes("UTF-8"));
        java.util.TreeSet<String> n = new java.util.TreeSet<String>();
        for (byte[] d : files) {
            for (int i = 0; i < d.length; ) {
                int e = i;                                  // the line i..e
                while (e < d.length && d[e] != '\n') e++;
                int kw = word(d, i, e, "Zone") || word(d, i, e, "Z") ? 1 : word(d, i, e, "Link") || word(d, i, e, "L") ? 2 : 0;
                if (kw > 0) {
                    int p = i, f = 0, s0 = -1, s1 = -1;     // the field wanted: 1 for Zone, 2 for Link
                    while (p < e && f <= kw) {
                        while (p < e && blank(d[p])) p++;
                        if (p >= e || d[p] == '#') break;
                        int q = p;
                        while (q < e && !blank(d[q]) && d[q] != '#') q++;
                        if (f == kw) { s0 = p; s1 = q; }
                        f++;
                        p = q;
                    }
                    if (s0 >= 0) n.add(new String(d, s0, s1 - s0, "ISO-8859-1"));
                }
                i = e + 1;
            }
        }
        return new ArrayList<String>(n);
    }

    private static boolean blank(byte c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f'; }

    /** does line i..e start with keyword w, then a blank? */
    private static boolean word(byte[] d, int i, int e, String w) {
        int n = w.length();
        if (e - i <= n) return false;
        for (int j = 0; j < n; j++) if (d[i + j] != w.charAt(j)) return false;
        return blank(d[i + n]);
    }

    private static TzData readTarball(InputStream in) throws IOException {
        Map<String, byte[]> files = untarBytes(in, false);
        byte[] vb = files.get("version");
        String v = vb == null ? null : new String(vb, "UTF-8").trim();
        if (v == null || v.length() == 0) throw new IOException("no version file: not a tzdata tarball?");
        TzData t = new TzData(v);
        for (String p : PARTS) {
            byte[] d = files.get(p);
            if (d == null) throw new IOException("no " + p + " in the tarball");
            t.index(p, d);
        }
        t.check();
        return t;
    }

    /** The files we want from a tar stream, by name (without directories), as text. versionOnly: stop at "version". */
    private static Map<String, String> untar(InputStream in, boolean versionOnly) throws IOException {
        Map<String, String> out = new HashMap<String, String>();
        for (Map.Entry<String, byte[]> e : untarBytes(in, versionOnly).entrySet())
            out.put(e.getKey(), new String(e.getValue(), "UTF-8"));
        return out;
    }

    /** The same, as bytes. */
    private static Map<String, byte[]> untarBytes(InputStream in, boolean versionOnly) throws IOException {
        Map<String, byte[]> out = new HashMap<String, byte[]>();
        byte[] h = new byte[512];
        long total = 0;
        while (true) {
            if (!readFully(in, h)) break;
            boolean zero = true;
            for (byte x : h) if (x != 0) { zero = false; break; }
            if (zero) break;
            int nl = 0;
            while (nl < 100 && h[nl] != 0) nl++;
            String name = new String(h, 0, nl, "UTF-8");
            long size = 0;
            for (int i = 124; i < 136 && h[i] != 0; i++)
                if (h[i] >= '0' && h[i] <= '7') size = size * 8 + (h[i] - '0');
                else if (h[i] != ' ') throw new IOException("bad tar header");
            char type = (char) h[156];
            if (size < 0 || size > MAX_FILE * 4L) throw new IOException("tar member too big");
            String base = name.substring(name.lastIndexOf('/') + 1);
            boolean want = (type == '0' || type == 0) && size <= MAX_FILE
                && (base.equals("version") || (!versionOnly && isPart(base)));
            long padded = (size + 511) & ~511L;
            if (want) {
                total += size;
                if (total > MAX_TOTAL) throw new IOException("tarball too big");
                byte[] data = new byte[(int) size];
                if (!readFully(in, data)) throw new IOException("tarball cut short");
                out.put(base, data);
                skip(in, padded - size);
                if (versionOnly && base.equals("version")) break;
            } else skip(in, padded);
        }
        return out;
    }

    private static boolean isPart(String n) {
        for (String p : PARTS) if (p.equals(n)) return true;
        return false;
    }

    private static boolean readFully(InputStream in, byte[] b) throws IOException {
        int n = 0;
        while (n < b.length) {
            int k = in.read(b, n, b.length - n);
            if (k < 0) {
                if (n == 0) return false;
                throw new IOException("cut short");
            }
            n += k;
        }
        return true;
    }

    private static void skip(InputStream in, long n) throws IOException {
        byte[] b = new byte[4096];
        while (n > 0) {
            int k = in.read(b, 0, (int) Math.min(b.length, n));
            if (k < 0) throw new IOException("cut short");
            n -= k;
        }
    }

    private static String readText(InputStream in, int max) throws IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] b = new byte[8192];
        int k;
        while ((k = in.read(b)) > 0) {
            o.write(b, 0, k);
            if (o.size() > max) throw new IOException("file too big");
        }
        return o.toString("UTF-8");
    }

    // ---- parsing ----

    /** One file's index: the first field of each line decides (a letter: a keyword, Rule, Zone or Link, shortened
     *  as zic allows; anything else continues a zone, and is read with it). Strings only for names. */
    private void index(String file, byte[] d) throws IOException {
        int fi = files.size();
        files.add(d);
        fileNames.add(file);
        int line = 0;
        for (int i = 0; i < d.length; ) {
            int e = i;
            while (e < d.length && d[e] != '\n') e++;
            line++;
            int p = i;
            while (p < e && blank(d[p])) p++;
            if (p < e && d[p] != '#' && (d[p] >= 'A' && d[p] <= 'Z' || d[p] >= 'a' && d[p] <= 'z')) {
                try {
                    int kw = keyword(d, p, e);
                    String[] f = fields(d, p, e, kw == 2 ? 4 : 2);      /* (only the names become Strings) */
                    long at = (long) fi << 32 | i;
                    if (kw == 0) {
                        if (f[1] == null) throw new IOException("a Rule line has 10 fields");
                        List<Long> l = rulesAt.get(f[1]);
                        if (l == null) rulesAt.put(f[1], l = new ArrayList<Long>());
                        l.add(at);
                    } else if (kw == 1) {
                        if (f[1] == null) throw new IOException("a Zone line has at least 5 fields");
                        if (zoneAt.containsKey(f[1]) || links.containsKey(f[1])) throw new IOException("zone " + f[1] + " twice");
                        zoneAt.put(f[1], at);
                    } else {
                        if (f[2] == null || f[3] != null) throw new IOException("a Link line has 3 fields");
                        if (zoneAt.containsKey(f[2]) || links.containsKey(f[2])) throw new IOException("zone " + f[2] + " twice");
                        links.put(f[2], f[1]);
                    }
                } catch (IOException x) {
                    throw new IOException(file + " line " + line + ": " + x.getMessage());
                }
            }
            i = e + 1;
        }
    }

    /** the keyword line p..e starts with, as zic matches them (any case, shortened: "R", "Zo"): 0 Rule, 1 Zone,
     *  2 Link; straight from the bytes */
    private static int keyword(byte[] d, int p, int e) throws IOException {
        int q = p;
        while (q < e && !blank(d[q]) && d[q] != '#') q++;
        String[] words = {"Rule", "Zone", "Link"};
        for (int k = 0; k < 3; k++) {
            String w = words[k];
            if (q - p > w.length()) continue;
            boolean ok = true;
            for (int i = p; i < q && ok; i++) ok = Character.toLowerCase((char) d[i]) == Character.toLowerCase(w.charAt(i - p));
            if (ok) return k;
        }
        throw new IOException("unknown word " + new String(d, p, q - p, "UTF-8"));
    }

    /** the first N fields of line p..e (up to a '#'), null where there are fewer (the first, the keyword: not made) */
    private static String[] fields(byte[] d, int p, int e, int n) throws IOException {
        String[] f = new String[n];
        for (int k = 0; k < n; k++) {
            while (p < e && blank(d[p])) p++;
            if (p >= e || d[p] == '#') break;
            int q = p;
            while (q < e && !blank(d[q]) && d[q] != '#') q++;
            f[k] = k == 0 ? "" : new String(d, p, q - p, "UTF-8");
            p = q;
        }
        return f;
    }

    /** the line at AT (file << 32 | offset), split into its fields (comment and blanks gone); also its end */
    private String[] line(long at, int[] end) throws IOException {
        byte[] d = files.get((int) (at >>> 32));
        int i = (int) at, e = i;
        while (e < d.length && d[e] != '\n') e++;
        end[0] = e;
        String l = new String(d, i, e - i, "UTF-8");
        int hash = l.indexOf('#');
        if (hash >= 0) l = l.substring(0, hash);
        l = l.trim();
        return l.length() == 0 ? new String[0] : l.split("[ \\t\\r\\f]+");
    }

    private String where(long at) {
        byte[] d = files.get((int) (at >>> 32));
        int n = 1;
        for (int i = 0; i < (int) at; i++) if (d[i] == '\n') n++;
        return fileNames.get((int) (at >>> 32)) + " line " + n;
    }

    /** a zone's lines, parsed (once), with the rule sets they name */
    private List<Era> eras(String zone) throws IOException {
        List<Era> list = zones.get(zone);
        if (list != null) return list;
        Long at0 = zoneAt.get(zone);
        if (at0 == null) throw new IOException("no zone " + zone);
        list = new ArrayList<Era>();
        long at = at0;
        int[] end = new int[1];
        boolean first = true;
        while (true) {
            String[] f;
            try {
                f = line(at, end);
            } catch (RuntimeException x) {
                throw new IOException(where(at) + ": " + x);
            }
            byte[] d = files.get((int) (at >>> 32));
            if (f.length > 0) {
                Era e;
                try {
                    if (first && f.length < 5) throw new IOException("a Zone line has at least 5 fields");
                    e = era(f, first ? 2 : 0);
                } catch (IOException x) {
                    throw new IOException(where(at) + ": " + x.getMessage());
                } catch (RuntimeException x) {
                    throw new IOException(where(at) + ": " + x);
                }
                first = false;
                list.add(e);
                if (!e.hasUntil) break;
            }
            if (end[0] >= d.length) throw new IOException(where(at0) + ": the zone isn't finished");
            at = (at & 0xffffffff00000000L) | (end[0] + 1);
        }
        for (Era e : list) if (e.rules != null) ruleSet(e.rules, zone);
        zones.put(zone, list);
        return list;
    }

    /** a rule set's lines, parsed (once) */
    private List<Rule> ruleSet(String name, String zone) throws IOException {
        List<Rule> list = rules.get(name);
        if (list != null) return list;
        List<Long> ats = rulesAt.get(name);
        if (ats == null) throw new IOException("zone " + zone + ": no rules " + name);
        list = new ArrayList<Rule>();
        int[] end = new int[1];
        for (long at : ats) {
            try {
                String[] f = line(at, end);
                if (f.length != 10) throw new IOException("a Rule line has 10 fields");
                list.add(rule(f));
            } catch (IOException x) {
                throw new IOException(where(at) + ": " + x.getMessage());
            } catch (RuntimeException x) {
                throw new IOException(where(at) + ": " + x);
            }
        }
        rules.put(name, list);
        return list;
    }

    /** Every link leads to a zone (the zones themselves are checked when first asked for: resolve). */
    private void check() throws IOException {
        if (zoneAt.isEmpty()) throw new IOException("no zones");
        for (String n : links.keySet()) if (chain(n) == null) throw new IOException("link " + n + " leads nowhere");
    }

    private static Rule rule(String[] f) throws IOException {
        Rule r = new Rule();
        r.from = year(f[2], Integer.MIN_VALUE + 1);
        int t = f[3].length() > 0 && Character.isLetter(f[3].charAt(0)) ? word(f[3], new String[] {"only", "maximum"}) : -1;
        r.to = t == 0 ? r.from : t == 1 ? Integer.MAX_VALUE : year(f[3], 0);
        if (r.to < r.from) throw new IOException("TO before FROM");
        if (!f[4].equals("-")) throw new IOException("TYPE must be -");
        r.month = word(f[5], MONTHS) + 1;
        int[] on = on(f[6]);
        r.kind = on[0]; r.d = on[1]; r.w = on[2];
        r.atType = suffix(f[7], "wsugz");
        r.at = hms(strip(f[7], "wsugz"));
        if (r.atType == 'g' || r.atType == 'z') r.atType = 'u';
        r.save = hms(strip(f[8], "sd"));
        r.letter = f[9].equals("-") ? "" : f[9];
        return r;
    }

    /** A zone line's fields from STDOFF on (at index i). */
    private static Era era(String[] f, int i) throws IOException {
        if (f.length < i + 3 || f.length > i + 7) throw new IOException("wrong number of fields");
        Era e = new Era();
        e.stdoff = hms(f[i]);
        e.format = f[i + 2];
        String r = f[i + 1];
        if (r.equals("-")) e.rules = null;
        else if (Character.isDigit(r.charAt(0)) || (r.charAt(0) == '-' && r.length() > 1)) e.save = hms(strip(r, "sd"));
        else e.rules = r;
        if (f.length > i + 3) {
            e.hasUntil = true;
            e.uy = year(f[i + 3], 0);
            if (f.length > i + 4) e.um = word(f[i + 4], MONTHS) + 1;
            if (f.length > i + 5) { int[] on = on(f[i + 5]); e.ukind = on[0]; e.ud = on[1]; e.uw = on[2]; }
            if (f.length > i + 6) {
                e.uType = suffix(f[i + 6], "wsugz");
                if (e.uType == 'g' || e.uType == 'z') e.uType = 'u';
                e.uat = hms(strip(f[i + 6], "wsugz"));
            }
        }
        return e;
    }

    /** A year, or "minimum" / "maximum" (shortened as zic allows). */
    private static int year(String s, int min) throws IOException {
        if (Character.isLetter(s.charAt(0))) {
            int w = word(s, new String[] {"minimum", "maximum"});
            return w == 0 ? min : Integer.MAX_VALUE;
        }
        try {
            return Integer.parseInt(s);
        } catch (NumberFormatException e) {
            throw new IOException("bad year " + s);
        }
    }

    /** ON: {kind, day, weekday} */
    private static int[] on(String s) throws IOException {
        if (Character.isDigit(s.charAt(0))) return new int[] {0, num(s), 0};
        if (s.length() > 4 && s.substring(0, 4).equalsIgnoreCase("last")) return new int[] {1, 0, word(s.substring(4), DAYS)};
        int ge = s.indexOf(">="), le = s.indexOf("<=");
        int p = ge >= 0 ? ge : le;
        if (p <= 0) throw new IOException("bad day " + s);
        return new int[] {ge >= 0 ? 2 : 3, num(s.substring(p + 2)), word(s.substring(0, p), DAYS)};
    }

    private static int num(String s) throws IOException {
        try {
            return Integer.parseInt(s);
        } catch (NumberFormatException e) {
            throw new IOException("bad number " + s);
        }
    }

    /** The index of the one word s starts (case aside), as zic matches its keywords. */
    private static int word(String s, String[] words) throws IOException {
        int found = -1;
        for (int i = 0; i < words.length; i++) {
            if (words[i].equalsIgnoreCase(s)) return i;
            if (s.length() <= words[i].length() && words[i].substring(0, s.length()).equalsIgnoreCase(s)) {
                if (found >= 0) throw new IOException("\"" + s + "\" could be either " + words[found] + " or " + words[i]);
                found = i;
            }
        }
        if (found < 0) throw new IOException("unknown word " + s);
        return found;
    }

    private static char suffix(String s, String allowed) {
        char c = Character.toLowerCase(s.charAt(s.length() - 1));
        return allowed.indexOf(c) >= 0 && s.length() > 1 ? c : allowed.charAt(0);
    }

    private static String strip(String s, String allowed) {
        char c = Character.toLowerCase(s.charAt(s.length() - 1));
        return allowed.indexOf(c) >= 0 && s.length() > 1 ? s.substring(0, s.length() - 1) : s;
    }

    /** [-]h[:mm[:ss[.frac]]] in seconds; "-" is 0. */
    private static int hms(String s) throws IOException {
        if (s.equals("-")) return 0;
        boolean neg = s.startsWith("-");
        if (neg) s = s.substring(1);
        String[] p = s.split(":");
        if (p.length > 3 || p[0].length() == 0) throw new IOException("bad time " + s);
        int dot = p[p.length - 1].indexOf('.');
        if (dot >= 0) p[p.length - 1] = p[p.length - 1].substring(0, dot);
        int v = 0;
        for (int i = 0; i < 3; i++) {
            int x = i < p.length ? num(p[i]) : 0;
            if (x < 0 || (i > 0 && x > 59)) throw new IOException("bad time " + s);
            v = v * 60 + x;
        }
        return neg ? -v : v;
    }

    // ---- answering ----

    /** The zone a name (or a link, followed) stands for, matched without regard to case if need be; null if none,
     *  or if that zone or its rules can't be read (error says why). */
    String resolve(String name) {
        String z = chain(name);
        if (z == null) {
            for (String k : zoneAt.keySet()) if (k.equalsIgnoreCase(name)) { z = k; break; }
            if (z == null) for (String k : links.keySet()) if (k.equalsIgnoreCase(name)) { z = chain(k); break; }
        }
        if (z == null) return null;
        try {
            eras(z);
        } catch (IOException e) {
            error = e.getMessage();
            return null;
        }
        return z;
    }

    /** a name followed through links to a zone, exactly as written; null if it leads nowhere */
    private String chain(String name) {
        String n = name;
        for (int i = 0; i < 10 && n != null; i++) {
            if (zoneAt.containsKey(n)) return n;
            n = links.get(n);
        }
        return null;
    }

    /** Every zone and link name. */
    List<String> names() {
        List<String> n = new ArrayList<String>(zoneAt.keySet());
        n.addAll(links.keySet());
        Collections.sort(n);
        return n;
    }

    /** How far the zone is ahead of UTC at t (seconds since 1970, UTC), in seconds: standard time plus summer time. */
    int offset(String zone, long t) {
        String rz = resolve(zone);
        List<Era> eras = rz == null ? null : zones.get(rz);
        if (eras == null) throw new IllegalArgumentException("no zone " + zone + (error != null ? " (" + error + ")" : ""));
        long start = Long.MIN_VALUE;          // when the era began, as written (local), for save()
        for (Era e : eras) {
            if (e.hasUntil && t >= until(e)) {
                start = day(e.uy, e.um, e.ukind, e.ud, e.uw) * 86400L + e.uat;
                continue;
            }
            return e.stdoff + save(e, t, start);
        }
        throw new IllegalStateException("zone " + zone + " ends");    // check() makes sure the last era has no UNTIL
    }

    /**
     * The zone's present rules as a POSIX TZ string, as glibc and musl take it in TZ ("CET-1CEST,M3.5.0,M10.5.0/3"):
     * the last era's standard offset and, when its rules go on for ever in a pair (a summer time and a winter time),
     * both transitions. Of the pair the one with more SAVE is POSIX's summer time (Ireland's tzdata has a negative
     * SAVE in winter instead). Names from the era's FORMAT and the rules' LETTER/S, numeric ("<+0545>") where that
     * gives no name POSIX accepts. What POSIX can't say (a weekday rule that isn't a whole week, "Fri>=23", more
     * rules than a pair, or a pair that only starts after t's year: Cuba, 2026) gives the offset at t without rules:
     * right until the next transition, never a wrong rule. Checked against Python's zoneinfo (glibc reading the
     * string) for every zone of tzdata 2026f, every 6 hours until 2031 (2026-12-13).
     */
    String posix(String zone, long t) {
        String rz = resolve(zone);
        List<Era> eras = rz == null ? null : zones.get(rz);
        if (eras == null) throw new IllegalArgumentException("no zone " + zone + (error != null ? " (" + error + ")" : ""));
        Era e = eras.get(eras.size() - 1);
        int now = offset(zone, t);
        if (e.rules == null) return name(e.format, "", false, e.stdoff + e.save) + posixOff(e.stdoff + e.save);
        List<Rule> on = new ArrayList<Rule>();
        for (Rule r : rules.get(e.rules)) if (r.to == Integer.MAX_VALUE) on.add(r);
        Rule hi = null, lo = null;
        int year = yearOf(t);
        if (on.size() == 2 && on.get(0).save != on.get(1).save && on.get(0).from <= year && on.get(1).from <= year) {
            hi = on.get(0).save > on.get(1).save ? on.get(0) : on.get(1);
            lo = hi == on.get(0) ? on.get(1) : on.get(0);
        }
        String start = hi == null ? null : when(hi, e.stdoff, lo.save);
        String end = hi == null ? null : when(lo, e.stdoff, hi.save);
        if (start == null || end == null) {
            boolean dst = now != e.stdoff;
            String letter = "";
            if (e.rules != null) for (Rule r : rules.get(e.rules)) if (e.stdoff + r.save == now) letter = r.letter;
            return name(e.format, letter, dst, now) + posixOff(now);
        }
        int std = e.stdoff + lo.save, dst = e.stdoff + hi.save;
        return name(e.format, lo.letter, lo.save != 0, std) + posixOff(std)
            + name(e.format, hi.letter, hi.save != 0, dst) + posixOff(dst) + "," + start + "," + end;
    }

    /** a transition as POSIX's ",date/time": the time as the wall clock before it shows (stdoff plus BEFORE, the
     *  summer time in force until then); null if POSIX can't say the date */
    private static String when(Rule r, int stdoff, int before) {
        String date;
        if (r.kind == 0) {                                   // a fixed day: Jn, 1..365, February always 28 days
            if (r.month == 2 && r.d == 29) return null;
            date = "J" + (days(2001, r.month, r.d) - days(2001, 1, 1) + 1);
        } else if (r.kind == 1) date = "M" + r.month + ".5." + r.w;
        else if (r.kind == 2 && (r.d - 1) % 7 == 0 && r.d <= 22) date = "M" + r.month + "." + ((r.d - 1) / 7 + 1) + "." + r.w;
        else return null;
        int at = r.atType == 'w' ? r.at : r.atType == 's' ? r.at + before : r.at + stdoff + before;
        return date + (at == 7200 ? "" : "/" + hm(at));
    }

    /** POSIX's offset: how far UTC is ahead of the zone ("-1" for UTC+1) */
    private static String posixOff(int east) { return hm(-east); }

    private static String hm(int secs) {
        String sign = secs < 0 ? "-" : "";
        int a = Math.abs(secs), h = a / 3600, m = a / 60 % 60, sec = a % 60;
        return sign + h + (m != 0 || sec != 0 ? String.format(java.util.Locale.ROOT, ":%02d", m) : "")
            + (sec != 0 ? String.format(java.util.Locale.ROOT, ":%02d", sec) : "");
    }

    /** the zone's abbreviation from FORMAT: "%s" gets the rule's LETTER/S, "A/B" A (no SAVE) or B, "%z" the offset;
     *  as POSIX wants it: 3+ letters plain, else in angle brackets, numeric when it isn't letters, digits, + and - */
    private static String name(String format, String letter, boolean dst, int east) {
        String n = format;
        int slash = n.indexOf('/');
        if (slash >= 0) n = dst ? n.substring(slash + 1) : n.substring(0, slash);
        n = n.replace("%s", letter);
        String z = (east < 0 ? "-" : "+") + String.format(java.util.Locale.ROOT, "%02d", Math.abs(east) / 3600)
            + (Math.abs(east) / 60 % 60 != 0 ? String.format(java.util.Locale.ROOT, "%02d", Math.abs(east) / 60 % 60) : "");
        n = n.replace("%z", z);
        boolean letters = n.length() >= 3, ok = n.length() >= 3;
        for (int i = 0; i < n.length(); i++) {
            char c = n.charAt(i);
            if (!(c >= 'A' && c <= 'Z' || c >= 'a' && c <= 'z')) letters = false;
            if (!(c >= 'A' && c <= 'Z' || c >= 'a' && c <= 'z' || c >= '0' && c <= '9' || c == '+' || c == '-')) ok = false;
        }
        return letters ? n : "<" + (ok ? n : z) + ">";
    }

    /** When an era ends, in UTC. A wall clock time counts with the summer time of the rule transitions before it,
     *  as zic does: a transition at that very moment (or later) is the next era's business. */
    private long until(Era e) {
        long local = day(e.uy, e.um, e.ukind, e.ud, e.uw) * 86400L + e.uat;
        if (e.uType == 'u') return local;
        long std = local - e.stdoff;
        if (e.uType == 's') return std;
        if (e.rules == null) return std - e.save;
        List<Rule> rs = rules.get(e.rules);
        int save = 0;
        for (long[] x : transitions(rs, e.uy)) {
            Rule r = rs.get((int) x[1]);
            long u = r.atType == 'u' ? x[0] : r.atType == 's' ? x[0] - e.stdoff : x[0] - e.stdoff - save;
            if (u >= std - save) break;
            save = r.save;
        }
        return std - save;
    }

    /** The summer time (seconds) in force under an era's rules at t: that of the latest transition at or before t.
     *  A transition written for the moment the era began (start, local as written), or before, is in force from its
     *  start, as zic has it (America/Indiana/Knox 2006 Apr 2 2:00: EST until then, CDT from then). */
    private int save(Era e, long t, long start) {
        if (e.rules == null) return e.save;
        List<Rule> rs = rules.get(e.rules);
        int save = 0;
        for (long[] x : transitions(rs, yearOf(t) + 1)) {
            Rule r = rs.get((int) x[1]);
            long u = r.atType == 'u' ? x[0] : r.atType == 's' ? x[0] - e.stdoff : x[0] - e.stdoff - save;
            if (u > t && x[0] > start) break;
            save = r.save;
        }
        return save;
    }

    /** A rule set's transitions up to the end of year last (at most 500 years back), in order: {local seconds as
     *  written (in the rule's own kind of time), index of the rule}. */
    private static List<long[]> transitions(List<Rule> rs, int last) {
        int first = Integer.MAX_VALUE;
        for (Rule r : rs) first = Math.min(first, r.from);
        first = Math.max(first, last - 500);
        List<long[]> ts = new ArrayList<long[]>();
        for (int i = 0; i < rs.size(); i++) {
            Rule r = rs.get(i);
            for (int y = Math.max(r.from, first); y <= Math.min(r.to, last); y++)
                ts.add(new long[] {day(y, r.month, r.kind, r.d, r.w) * 86400L + r.at, i});
        }
        Collections.sort(ts, new java.util.Comparator<long[]>() {
            public int compare(long[] a, long[] b) { return a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0; }
        });
        return ts;
    }

    /** Days since 1970-01-01 (proleptic Gregorian), from year, month (1..12) and day (may run past the month). */
    static long days(long y, int m, int d) {
        y -= m <= 2 ? 1 : 0;
        long era = (y >= 0 ? y : y - 399) / 400;
        long yoe = y - era * 400;
        long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + doe - 719468;
    }

    private static int weekday(long days) { return (int) (((days + 4) % 7 + 7) % 7); }     // 0 Sunday

    private static long day(int y, int m, int kind, int d, int w) {
        if (kind == 0) return days(y, m, d);
        if (kind == 1) {
            long l = (m == 12 ? days(y + 1, 1, 1) : days(y, m + 1, 1)) - 1;
            return l - (weekday(l) - w + 7) % 7;
        }
        long x = days(y, m, d);
        return kind == 2 ? x + (w - weekday(x) + 7) % 7 : x - (weekday(x) - w + 7) % 7;
    }

    /** The year t (seconds since 1970, UTC) falls in (the inverse of days(), as in Howard Hinnant's civil_from_days). */
    private static int yearOf(long t) {
        long z = (t >= 0 ? t / 86400 : -((-t + 86399) / 86400)) + 719468;
        long era = (z >= 0 ? z : z - 146096) / 146097;
        long doe = z - era * 146097;
        long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        long mp = (5 * doy + 2) / 153;
        long y = yoe + era * 400 + (mp >= 10 ? 1 : 0);
        return (int) Math.max(Integer.MIN_VALUE / 2, Math.min(Integer.MAX_VALUE / 2, y));
    }

    /** Is a newer than b? "2027a" > "2026z", "2026za" > "2026z". */
    static boolean newer(String a, String b) {
        if (a == null) return false;
        if (b == null) return true;
        int ya = lead(a), yb = lead(b);
        if (ya != yb) return ya > yb;
        String la = a.substring(Math.min(a.length(), 4)), lb = b.substring(Math.min(b.length(), 4));
        if (la.length() != lb.length()) return la.length() > lb.length();
        return la.compareTo(lb) > 0;
    }

    private static int lead(String v) {
        try {
            return Integer.parseInt(v.substring(0, Math.min(v.length(), 4)));
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
