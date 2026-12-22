package nl.peetz0r.a7hacks;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.View;

import java.util.HashMap;

/**
 * An 80x25 text screen, as a PC's text mode: each cell a character, a foreground and a background colour, drawn in
 * Fira Mono (its box drawing characters join up when the cells are as high as two widths: 1.2 em, from the font's
 * line height). On the camera's 640x480 a cell is 8 x 19.2 pixels, so the font is drawn 1.2 times as high as it is
 * wide, as VGA's 9x16 cells were on a 4:3 screen. Row 0 is drawn on every frame (it is animated); rows 1 to 24 come
 * from a picture in which only the cells that changed are drawn again (put() then done()), and every cell is a
 * copy of a small picture made once (cell()): the camera draws apps in software, and its drawText is slow. A cell
 * holds a Unicode code point (also past U+FFFF); U+00A0 is an empty cell, as a space.
 */
final class TextScreen extends View {
    static final int W = 80, H = 25;
    // CGA's colours: all of them are exact in the camera's 4-bit OSD plane (multiples of 0x11)
    static final int BLACK = 0xFF000000, BLUE = 0xFF0000AA, RED = 0xFFAA0000, WHITE = 0xFFFFFFFF, YELLOW = 0xFFFFFF55,
        TRACK = 0xFF000055;             // the empty part of a bar

    final int[][] ch = new int[H][W];                   // code points
    final int[][] fg = new int[H][W], bg = new int[H][W];

    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
    private final Paint fill = new Paint();
    private Bitmap body;
    private final HashMap<Long, Bitmap> cells = new HashMap<Long, Bitmap>();     // cell(): the pictures made so far
    private final HashMap<Integer, Integer> colours = new HashMap<Integer, Integer>();
    private final boolean[] dirty = new boolean[H];    // rows 1-24 to draw again into BODY: columns from0 .. to0-1
    private final int[] from0 = new int[H], to0 = new int[H];
    private final int[][] shownCh = new int[H][W], shownFg = new int[H][W], shownBg = new int[H][W];   // as of done()
    private float cw, chh, size, sy, base, lineDx, lineDy;

    TextScreen(Context c, Typeface face) {
        super(c);
        text.setTypeface(face);
        for (int r = 0; r < H; r++) for (int x = 0; x < W; x++) { ch[r][x] = ' '; fg[r][x] = WHITE; bg[r][x] = BLUE; }
        setBackgroundColor(BLUE);
    }

    /** STRING at ROW, COL in these colours, a code point a cell (cut at the right edge) */
    void put(int row, int col, String s, int f, int b) {
        for (int i = 0, x = col; i < s.length() && x < W; i += Character.charCount(s.codePointAt(i)), x++) {
            if (x < 0) continue;
            ch[row][x] = s.codePointAt(i); fg[row][x] = f; bg[row][x] = b;
        }
    }

    /** rows 1-24 changed: those that differ from what BODY shows are drawn anew (a caller may clear the screen and
     *  write it all again: only the result counts) */
    void done() {
        int a = H, z = 0;
        for (int r = 1; r < H; r++) {
            int x0 = W, x1 = -1;
            for (int x = 0; x < W; x++) {
                if (ch[r][x] == shownCh[r][x] && fg[r][x] == shownFg[r][x] && bg[r][x] == shownBg[r][x]) continue;
                shownCh[r][x] = ch[r][x]; shownFg[r][x] = fg[r][x]; shownBg[r][x] = bg[r][x];
                if (x0 == W) x0 = x;
                x1 = x;
            }
            if (x1 < 0) continue;
            x1++;
            if (dirty[r]) { x0 = Math.min(x0, from0[r]); x1 = Math.max(x1, to0[r]); }
            dirty[r] = true; from0[r] = x0; to0[r] = x1;
            a = Math.min(a, r); z = r;
        }
        if (body == null) invalidate();
        else if (a <= z) invalidate(0, (int) (a * chh), getWidth(), (int) Math.ceil((z + 1) * chh));
    }

    /** row 0 changed: only it is drawn again */
    void topChanged() { invalidate(0, 0, getWidth(), (int) Math.ceil(chh)); }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        cw = w / (float) W;
        chh = h / (float) H;
        size = cw / 0.6f;                   // Fira Mono's advance: 600 of 1000 units
        sy = chh / (2 * cw);                // the cell's height in font units is 1.2 em = 2 cell widths
        text.setTextSize(size);
        // the box drawing characters' middle (350 units up) in the middle of the cell
        base = cw + 0.35f * size;
        // their lines on whole pixels: the vertical ones' left edge (260 units), the horizontal ones' top (390 units)
        float x = 0.26f * size, y = (base - 0.39f * size) * sy;
        lineDx = Math.round(x) - x;
        lineDy = (Math.round(y) - y) / sy;
        body = null;
        cells.clear();
    }

    @Override
    protected void onDraw(Canvas c) {
        if (cw <= 0) return;
        if (body == null) {
            body = Bitmap.createBitmap(getWidth(), getHeight(), Bitmap.Config.ARGB_8888);
            body.eraseColor(BLUE);
            for (int r = 1; r < H; r++) { dirty[r] = true; from0[r] = 0; to0[r] = W; }
        }
        Canvas bc = null;
        for (int r = 1; r < H; r++) {
            if (!dirty[r]) continue;
            if (bc == null) bc = new Canvas(body);
            row(bc, r, from0[r], to0[r]);
            dirty[r] = false;
        }
        c.drawBitmap(body, 0, 0, null);
        row(c, 0, 0, W);
    }

    /** row R's cells FROM .. TO-1 */
    private void row(Canvas c, int r, int from, int to) {
        for (int x = from; x < to; x++) {
            float px = x * cw, py = r * chh;
            c.drawBitmap(cell(ch[r][x], fg[r][x], bg[r][x], px, py), (float) Math.floor(px), (float) Math.floor(py), null);
        }
    }

    /** a cell's picture: character K in F on B, for a cell whose corner is at PX, PY (its whole pixels are where the
     *  picture goes; the fractions, in 64ths, are part of the key: a row starts every 19.2 pixels). Made once: drawText
     *  takes the camera about half a millisecond a call (Android 4.1 lays out and shapes every one), a picture is a
     *  copy. The background covers the cell; the pixels outside it are transparent (the neighbours' own). */
    private Bitmap cell(int k, int f, int b, float px, float py) {
        if (k == ' ' || k == 0xA0) { k = ' '; f = 0; }
        int xf = Math.round((px - (float) Math.floor(px)) * 64), yf = Math.round((py - (float) Math.floor(py)) * 64);
        long key = ((((long) k * 65 + yf) * 65 + xf) * 256 + colour(f)) * 256 + colour(b);
        Bitmap bm = cells.get(key);
        if (bm != null) return bm;
        float ox = xf / 64f, oy = yf / 64f;
        bm = Bitmap.createBitmap((int) Math.ceil(ox + cw), (int) Math.ceil(oy + chh), Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bm);
        c.clipRect(ox, oy, ox + cw, oy + chh);
        fill.setColor(b);
        c.drawRect(ox, oy, ox + cw, oy + chh, fill);
        if (k != ' ') {
            c.translate(ox, oy);
            c.scale(1, sy);
            text.setColor(f);
            boolean line = k >= 0x2500 && k <= 0x257F;
            char[] one = Character.toChars(k);
            c.drawText(one, 0, one.length, line ? lineDx : 0, base + (line ? lineDy : 0), text);
        }
        cells.put(key, bm);
        return bm;
    }

    /** a small number for colour C (the cells' key) */
    private int colour(int c) {
        Integer i = colours.get(c);
        if (i == null) { i = colours.size() & 0xff; colours.put(c, i); }
        return i;
    }
}
