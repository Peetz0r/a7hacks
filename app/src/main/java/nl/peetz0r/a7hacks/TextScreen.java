package nl.peetz0r.a7hacks;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.View;

/**
 * An 80x25 text screen, as a PC's text mode: each cell a character, a foreground and a background colour, drawn in
 * Fira Mono (its box drawing characters join up when the cells are as high as two widths: 1.2 em, from the font's
 * line height). On the camera's 640x480 a cell is 8 x 19.2 pixels, so the font is drawn 1.2 times as high as it is
 * wide, as VGA's 9x16 cells were on a 4:3 screen. Row 0 is drawn on every frame (it is animated); rows 1 to 24 come
 * from a picture made again only when they change (set() then done()). A cell holds a Unicode code point (also past
 * U+FFFF); U+00A0 is an empty cell, as a space.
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
    private boolean bodyDirty = true;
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
        if (row > 0) bodyDirty = true;
    }

    /** rows 1-24 changed: drawn anew */
    void done() { bodyDirty = true; invalidate(); }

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
        bodyDirty = true;
    }

    @Override
    protected void onDraw(Canvas c) {
        if (cw <= 0) return;
        if (bodyDirty || body == null) {
            if (body == null) body = Bitmap.createBitmap(getWidth(), getHeight(), Bitmap.Config.ARGB_8888);
            Canvas bc = new Canvas(body);
            bc.drawColor(BLUE);
            for (int r = 1; r < H; r++) row(bc, r);
            bodyDirty = false;
        }
        c.drawBitmap(body, 0, 0, null);
        row(c, 0);
    }

    private void row(Canvas c, int r) {
        float y = r * chh;
        c.save();
        c.clipRect(0, y, getWidth(), y + chh);
        for (int x = 0; x < W; ) {          // backgrounds, a run of one colour at a time
            int b = bg[r][x], e = x + 1;
            while (e < W && bg[r][e] == b) e++;
            fill.setColor(b);
            c.drawRect(x * cw, y, e * cw, y + chh, fill);
            x = e;
        }
        c.translate(0, y);
        c.scale(1, sy);
        for (int x = 0; x < W; x++) {
            int k = ch[r][x];
            if (k == ' ' || k == 0xA0) continue;
            text.setColor(fg[r][x]);
            boolean line = k >= 0x2500 && k <= 0x257F;
            char[] one = Character.toChars(k);
            c.drawText(one, 0, one.length, x * cw + (line ? lineDx : 0), base + (line ? lineDy : 0), text);
        }
        c.restore();
    }
}
