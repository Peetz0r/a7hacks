package nl.peetz0r.a7hacks;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.SystemClock;
import android.view.KeyEvent;
import android.view.Window;
import android.view.WindowManager;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * The hardware monitor: temperatures, battery, CPU, memory and a few more, as an old BIOS setup screen (blue, box
 * drawing characters, a scrolling blue-to-black gradient on the top line). The helper does the readings and the rows
 * (native/helper/monitor.c, --hw-loop, a root loop while this screen is open: Starter.startHwLoop); this screen lays
 * them out as the terminal version does (liba7hwmonitor.so, a7hwmonitor in an SSH session), plus a highlighted row whose
 * help text shows at the right. Nothing can be changed. Wheel 1 (or up and down) moves the highlight, MENU goes back.
 */
public class HwMonitor extends Activity {
    private static final int VISIBLE = 20;              // rows 2 to 21
    private static final int EVHALF = 40;               // the EV bar: cells each side of the middle (3 EV), as monitor.c
    private static final File EV = new File(Starter.HW_STATUS.getPath() + ".ev");
    // the second year is the build's (BuildConfig.BUILT, "yyyy-MM-dd HH:mm:ss" UTC); the project started in 2026
    private static final String TITLE = "α7 hacks - Hardware monitor utility - Copyright © 2026-"
        + (BuildConfig.BUILT.matches("\\d{4}-.*") ? BuildConfig.BUILT.substring(0, 4) : "2026") + " Peetz0r";
    private static final String FOOTER = "MENU: back    WHEEL1: scroll";
    private static final String[] SHADES = {" ", "░", "▒", "▓", "█"};
    private static final long FRAME = 100;              // ms per step of the gradient
    private static final long EVPOLL = 50;              // ms between looks at the EV bar's file (monitor.c's hwloop: as often)
    private static final long STALE = 3000;             // ms: the loop's file older than this: start it again

    private TextScreen screen;
    private final Handler handler = new Handler();
    private boolean resumed;
    private List<String[]> rows = new ArrayList<String[]>();   // {label, value, help}; null: a gap
    private int sel = -1, top, ev;
    private long lastRead, lastStart;
    private Starter.Tool tool;

    private final Runnable animate = new Runnable() {
        public void run() {
            if (!resumed) return;
            topRow(SystemClock.uptimeMillis() / FRAME);
            screen.topChanged();
            handler.postDelayed(this, FRAME);
        }
    };
    private boolean drawPending;
    private final Runnable redraw = new Runnable() {
        public void run() { drawPending = false; draw(); }
    };
    /** draw() after the events already waiting: a quick turn of the wheel gives many steps, one draw() for them all
     *  (one each took longer than the steps came, and they piled up for seconds) */
    private void drawSoon() {
        if (!drawPending) { drawPending = true; handler.post(redraw); }
    }

    private final Runnable dial = new Runnable() {      // the EV bar: the loop's file every EVPOLL ms (a small read)
        public void run() {
            if (!resumed) return;
            int e = readEv();
            if (e != ev) { ev = e; evRow(); screen.done(); }
            handler.postDelayed(this, EVPOLL);
        }
    };
    private final Runnable refresh = new Runnable() {
        public void run() {
            if (!resumed) return;
            load();
            handler.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().setFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN, WindowManager.LayoutParams.FLAG_FULLSCREEN);
        screen = new TextScreen(this, Fonts.mono(this));
        setContentView(screen);
        tool = new Starter.Tool(this);
        draw();
    }

    @Override
    protected void onResume() {
        super.onResume();
        Navigation.giveHalfPressToCamera(this);
        resumed = true;
        loop(true);
        refresh.run();
        animate.run();
        dial.run();
    }

    @Override
    protected void onPause() {
        resumed = false;
        handler.removeCallbacks(refresh);
        handler.removeCallbacks(animate);
        handler.removeCallbacks(dial);
        loop(false);
        super.onPause();
    }

    /** the helper's loop started (unless it runs) or stopped, off the UI thread (the root exec call can block) */
    private void loop(final boolean on) {
        lastStart = SystemClock.elapsedRealtime();
        final String path = tool.path();
        new Thread() {
            public void run() {
                try {
                    if (on) Starter.startHwLoop(path);
                    else Starter.stopHwLoop();
                } catch (Exception e) {
                    AppLog.add("Hardware monitor: " + e.getMessage());
                }
            }
        }.start();
    }

    /** the loop's rows, when its file is new; started again when it has gone quiet (it ends after 10 minutes) */
    private void load() {
        File f = Starter.HW_STATUS;
        long m = f.lastModified();
        long now = System.currentTimeMillis();
        if ((m == 0 || now - m > STALE) && SystemClock.elapsedRealtime() - lastStart > STALE) loop(true);
        if (m == 0 || m == lastRead) return;
        lastRead = m;
        String t = read(f);
        if (t == null) return;
        List<String[]> r = new ArrayList<String[]>();
        for (String line : t.split("\n", -1)) {
            if (line.length() == 0) { r.add(null); continue; }
            String[] p = line.split("\t", -1);
            if (p.length == 3) { p[2] = p[2].replace("\\n", "\n"); r.add(p); }   // (the loop writes a newline as \n)
        }
        while (!r.isEmpty() && r.get(r.size() - 1) == null) r.remove(r.size() - 1);
        rows = r;
        if (sel < 0 || sel >= rows.size() || rows.get(sel) == null) sel = next(-1, 1);
        draw();
    }

    private static String read(File f) {
        try {
            FileInputStream in = new FileInputStream(f);
            try {
                byte[] b = new byte[16384];
                int n = 0, k;
                while (n < b.length && (k = in.read(b, n, b.length - n)) > 0) n += k;
                return new String(b, 0, n, "UTF-8");
            } finally {
                in.close();
            }
        } catch (IOException e) {
            return null;
        }
    }

    /** the EV dial's bar from the loop's EV file (monitor.c's evbar: eighths of a cell from the middle), 0 without it */
    private static int readEv() {
        String t = read(EV);
        if (t == null) return 0;
        try {
            return Math.max(-8 * EVHALF, Math.min(8 * EVHALF, Integer.parseInt(t.trim())));
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    /** the bottom line: the EV dial's bar from the middle, yellow; all blue at 0.0 EV. Left of the middle a partial cell
     *  is a left block in blue on yellow (there are no right-aligned eighth blocks). As monitor.c's evrow. */
    private void evRow() {
        final int B = TextScreen.BLUE, Y = TextScreen.YELLOW, row = TextScreen.H - 1;
        screen.put(row, 0, rep(" ", TextScreen.W), TextScreen.WHITE, B);
        int m = Math.abs(ev), full = m / 8, part = m % 8;
        for (int i = 0; i < full && i < EVHALF; i++) screen.put(row, ev < 0 ? EVHALF - 1 - i : EVHALF + i, "\u2588", Y, B);
        if (part != 0 && full < EVHALF) {
            int c = ev < 0 ? EVHALF - 1 - full : EVHALF + full;
            String k = new String(Character.toChars(0x2590 - (ev < 0 ? 8 - part : part)));   // U+258F 1/8 .. U+2589 7/8
            if (ev < 0) screen.put(row, c, k, B, Y);
            else screen.put(row, c, k, Y, B);
        }
    }

    /** the next row with an item from FROM in direction DIR, or FROM if there is none */
    private int next(int from, int dir) {
        for (int i = from + dir; i >= 0 && i < rows.size(); i += dir) if (rows.get(i) != null) return i;
        return from;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int w = Navigation.wheel(e.getScanCode());
        int k = e.getKeyCode();
        int dir = Math.abs(w) == 1 ? w : k == KeyEvent.KEYCODE_DPAD_DOWN ? 1 : k == KeyEvent.KEYCODE_DPAD_UP ? -1 : 0;
        if (w != 0 || dir != 0) {               // clockwise is down, as in the settings
            if (dir != 0 && e.getAction() == KeyEvent.ACTION_DOWN) {
                sel = next(sel, dir);
                drawSoon();
            }
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        return Navigation.onKeyDown(this, keyCode, event, new Runnable() {
            public void run() { finish(); }
        }) || super.onKeyDown(keyCode, event);
    }

    /** the gradient's level (0 black .. 15 blue) at column COL, at animation step PHASE: as monitor.c's glevel */
    private static int level(int col, long phase) {
        int w = TextScreen.W, d = (int) ((col + phase) % w), l = d < w / 2 ? d : w - d;
        return (l * 15 + w / 4) / (w / 2);
    }

    /** the top line: full blocks in 16 blues, 0x00 to 0xff in steps of 0x11 (every blue the camera's 4-bit OSD plane
     *  has), the title in white on them */
    private void topRow(long phase) {
        int t0 = (TextScreen.W - TITLE.length()) / 2;
        for (int c = 0; c < TextScreen.W; c++) {
            int blue = 0xFF000000 | level(c, phase) * 0x11;
            if (c >= t0 && c < t0 + TITLE.length())
                screen.put(0, c, TITLE.substring(c - t0, c - t0 + 1), TextScreen.WHITE, blue);
            else screen.put(0, c, "\u2588", blue, blue);
        }
    }

    private static String rep(String s, int n) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < n; i++) b.append(s);
        return b.toString();
    }

    /** rows 1-24: the frame, the rows (the selected one on red), the help panel, the footer, the EV bar; as monitor.c's
     *  frame and evrow */
    private void draw() {
        final int Wh = TextScreen.WHITE, B = TextScreen.BLUE;
        for (int r = 1; r < TextScreen.H - 1; r++) screen.put(r, 0, rep(" ", TextScreen.W), Wh, B);
        screen.put(1, 0, "╔" + rep("═", 52) + "╤" + rep("═", 25) + "╗", Wh, B);
        for (int r = 2; r <= 21; r++) { screen.put(r, 0, "║", Wh, B); screen.put(r, 53, "│", Wh, B); screen.put(r, 79, "║", Wh, B); }
        screen.put(5, 53, "├" + rep("─", 25) + "╢", Wh, B);
        screen.put(22, 0, "╚" + rep("═", 52) + "╧" + rep("═", 25) + "╝", Wh, B);
        screen.put(3, 54 + (25 - 9) / 2, "Help Item", Wh, B);
        screen.put(23, (TextScreen.W - FOOTER.length()) / 2, FOOTER, Wh, B);
        evRow();

        if (sel >= 0) {                         // the selected row in view
            if (sel < top) top = sel;
            if (sel >= top + VISIBLE) top = sel - VISIBLE + 1;
        }
        top = Math.max(0, Math.min(top, Math.max(0, rows.size() - VISIBLE)));
        for (int i = 0; i < VISIBLE && top + i < rows.size(); i++) {
            String[] row = rows.get(top + i);
            if (row == null) continue;
            int bgc = top + i == sel ? TextScreen.RED : B;
            screen.put(2 + i, 2, rep(" ", 48), Wh, bgc);
            screen.put(2 + i, 3, row[0], Wh, bgc);
            // the value's right edge at column 48, never closer than 2 to the label (as monitor.c's vcol); in yellow,
            // a bar's cells (the eighth blocks, U+00A0 for its empty ones) on the track colour, or on the selected
            // row's red
            int vc = Math.max(49 - cps(row[1]), 3 + cps(row[0]) + 2);
            screen.put(2 + i, vc, row[1], TextScreen.YELLOW, bgc);
            for (int c = vc; c < TextScreen.W && top + i != sel; c++) {
                int k = screen.ch[2 + i][c];
                if ((k >= 0x2588 && k <= 0x258F) || k == 0xA0) screen.bg[2 + i][c] = TextScreen.TRACK;
            }
        }
        if (top > 0) screen.put(2, 50, "▲", Wh, B);                           // beside the first and last row shown
        if (top + VISIBLE < rows.size()) screen.put(1 + VISIBLE, 50, "▼", Wh, B);

        String help = sel >= 0 && sel < rows.size() && rows.get(sel) != null ? rows.get(sel)[2]
            : rows.isEmpty() ? "Starting the readings..." : "";
        List<String> lines = wrap(help, 21);
        for (int i = 0; i < lines.size() && 7 + i <= 21; i++) screen.put(7 + i, 56, lines.get(i), Wh, B);
        screen.done();
    }

    /** how many cells S takes: one a code point */
    private static int cps(String s) { return s.codePointCount(0, s.length()); }

    /** TEXT in lines of at most WIDTH, at the spaces; a newline starts a new line (two: an empty one between), a word
     *  longer than a line is broken with a hyphen (as monitor.c's frame does) */
    static List<String> wrap(String text, int width) {
        List<String> out = new ArrayList<String>();
        for (String para : text.split("\n", -1)) {
            List<String> lines = wrapLine(para, width);
            if (lines.isEmpty()) out.add("");
            out.addAll(lines);
        }
        while (!out.isEmpty() && out.get(out.size() - 1).length() == 0) out.remove(out.size() - 1);
        return out;
    }

    private static List<String> wrapLine(String text, int width) {
        List<String> out = new ArrayList<String>();
        StringBuilder line = new StringBuilder();
        for (String w : text.split(" +")) {
            if (w.length() == 0) continue;
            if (line.length() > 0 && line.length() + 1 + w.length() > width) { out.add(line.toString()); line.setLength(0); }
            else if (line.length() > 0) line.append(' ');
            while (w.length() > width - line.length()) {
                int k = width - line.length() - 1;
                line.append(w, 0, k).append('-');
                out.add(line.toString());
                line.setLength(0);
                w = w.substring(k);
            }
            line.append(w);
        }
        if (line.length() > 0) out.add(line.toString());
        return out;
    }
}
