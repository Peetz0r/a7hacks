package nl.peetz0r.a7hacks;

/**
 * The accent colour's hue: how far Sony's orange accent is turned around the colour wheel, in degrees (-180 .. 180
 * in the settings; A7HACKS.INI takes any whole number -999 .. 999, a whole turn being the same; 0 is Sony's own
 * colours, which A7HACKS.INI says as accentcolor = off). The helper makes the camera's colours from
 * it (native/helper/picbuild.c: only the warm colours, red through orange to amber, are turned, so greys, blues and
 * shading stay). Two kinds of picture follow rules of their own, the same here as there:
 *
 *   the warnings (the empty battery, ERROR, ...)  the accent for a hue of -60 .. 0 (around Sony's orange and red),
 *                                                else pulled 30 degrees towards red
 *   the level's marks (tilted)                  Sony's own orange for a hue of +45 .. +120 (around green, which is
 *                                                Sony's "level"), else the accent
 *
 * Here only for showing the colours in the settings: the same integer arithmetic as the helper, on Sony's orange.
 * Pure Java, so it can be tested on a PC.
 */
final class AccentHue {
    private AccentHue() {}

    /** the settings' slider before a hue was chosen: green */
    static final int DEFAULT = 75;
    /** Sony's orange accent (color_cmn.uxc's), RGB */
    static final int SONY_ORANGE = 0xDD6800;

    static final int WARM_LO = 340, WARM_HI = 70, WARNING_HUE = -30, WARN_ACC_LO = -60, WARN_ACC_HI = 0,
        LEVEL_HUE = 0, LEVEL_OWN_LO = 45, LEVEL_OWN_HI = 120;

    /** a hue as -179 .. 180 */
    static int norm(int h) {
        h %= 360;
        if (h < 0) h += 360;
        return h > 180 ? h - 360 : h;
    }

    /** A7HACKS.INI's value as a hue (-179 .. 180; 0: off): a whole number -999 .. 999 (any whole turn being the
     *  same), or null */
    static Integer parse(String v) {
        try {
            int h = Integer.parseInt(v.trim().startsWith("+") ? v.trim().substring(1) : v.trim());
            return h >= -999 && h <= 999 ? Integer.valueOf(norm(h)) : null;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    /** an RGB colour with its hue changed if it is warm: kind 1 turned deg degrees, kind 2 pulled deg (negative)
     *  towards red but not past it. The helper's hturn (native/helper/picbuild.c), integers only. */
    static int turn(int rgb, int kind, int deg) {
        int r = rgb >> 16 & 255, g = rgb >> 8 & 255, b = rgb & 255;
        int mx = Math.max(r, Math.max(g, b)), mn = Math.min(r, Math.min(g, b)), d = mx - mn;
        if (d == 0 || kind == 0) return rgb;
        int h;
        if (mx == r) { h = g - b; if (h < 0) h += 6 * d; }
        else if (mx == g) h = 2 * d + b - r;
        else h = 4 * d + r - g;
        h *= 60;
        if (!(h >= WARM_LO * d || h < WARM_HI * d)) return rgb;
        if (kind == 1) { h += deg * d; while (h < 0) h += 360 * d; while (h >= 360 * d) h -= 360 * d; }
        else if (h < WARM_LO * d) { h += deg * d; if (h < 0) h = 0; }
        int sec = 0;
        while (h >= 60 * d) { h -= 60 * d; sec++; }
        int x = (h + 30) / 60;
        int v = mx, p = mn, q = mx - x, t = mn + x;
        int[] c;
        switch (sec) {
            case 0: c = new int[] {v, t, p}; break;
            case 1: c = new int[] {q, v, p}; break;
            case 2: c = new int[] {p, v, t}; break;
            case 3: c = new int[] {p, q, v}; break;
            case 4: c = new int[] {t, p, v}; break;
            default: c = new int[] {v, p, q}; break;
        }
        return c[0] << 16 | c[1] << 8 | c[2];
    }

    /** Sony's orange as the accent, a warning and the level show it for this hue: RGB, {accent, warning, level} */
    static int[] colours(int hue) {
        hue = norm(hue);
        int acc = turn(SONY_ORANGE, hue != 0 ? 1 : 0, hue);
        int warn = hue == 0 ? SONY_ORANGE : hue >= WARN_ACC_LO && hue <= WARN_ACC_HI ? acc : turn(SONY_ORANGE, 2, WARNING_HUE);
        int level = hue >= LEVEL_OWN_LO && hue <= LEVEL_OWN_HI ? turn(SONY_ORANGE, LEVEL_HUE != 0 ? 1 : 0, LEVEL_HUE) : acc;
        return new int[] {acc, warn, level};
    }
}
