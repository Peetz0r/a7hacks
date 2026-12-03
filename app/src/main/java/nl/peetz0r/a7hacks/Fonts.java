package nl.peetz0r.a7hacks;

import android.app.Activity;
import android.content.Context;
import android.content.res.Resources;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.text.SpannableString;
import android.text.Spanned;
import android.text.TextPaint;
import android.text.style.MetricAffectingSpan;
import android.view.View;
import android.widget.TextView;

/** The app's own fonts (in assets/fonts, both under the SIL Open Font License): Comic Relief for everything,
 *  Fira Mono for the log. Loaded once; if a font can't be loaded the system font is used instead, and so it is
 *  with the font switch off (A7HACKS.INI font = off, see on()). The log keeps Fira Mono either way. */
final class Fonts {
    private static Typeface comic, comicBold, mono;
    private static boolean loaded;

    // Sony stretches its font to 0.7x by default. It looks bad, but they do have a point.
    // Setting it t 1.0x is too wide. So we compromise and set it to 0.85x.
    private static final float STRETCH_FACTOR = 0.85f;

    private Fonts() {}

    private static synchronized void load(Context c) {
        if (loaded) return;
        loaded = true;
        comic = asset(c, "fonts/ComicRelief-Regular.ttf");
        comicBold = asset(c, "fonts/ComicRelief-Bold.ttf");
        mono = asset(c, "fonts/FiraMono-Regular.ttf");
    }

    /** The font switch: as A7HACKS.INI says once it's read, until then as it said last time (the app's settings
     *  keep it: the app starts before the SD card is read, after a reboot too). Never read yet: its default, off. */
    static boolean on(Context c) {
        Switches s = StartService.switches;
        if (s == null) {
            if (known == null) known = prefs(c).getBoolean(KEY, false);
            return known;
        }
        boolean v = s.get(Switches.FONT);
        if (known == null || known != v) {
            known = v;
            prefs(c).edit().putBoolean(KEY, v).commit();
        }
        return v;
    }
    private static Boolean known;                       // the switch as last seen (null: not looked yet)
    private static final String KEY = "font";

    @SuppressWarnings("deprecation")
    private static android.content.SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("a7hacks", Context.MODE_PRIVATE | Context.MODE_MULTI_PROCESS);
    }

    private static Typeface asset(Context c, String path) {
        try { return Typeface.createFromAsset(c.getAssets(), path); }
        catch (RuntimeException e) { return null; }
    }

    /** Comic Relief (bold), or null for the system font (the switch off, or it can't be loaded) */
    static Typeface comic(Context c) { if (!on(c)) return null; load(c); return comic; }
    static Typeface comicBold(Context c) { if (!on(c)) return null; load(c); return comicBold != null ? comicBold : comic; }
    static Typeface mono(Context c) { load(c); return mono != null ? mono : Typeface.MONOSPACE; }

    /** Comic on a text view (bold: the bold face); with the system font, as Android draws it (not narrowed) */
    static void comic(TextView t, boolean bold) {
        Typeface f = bold ? comicBold(t.getContext()) : comic(t.getContext());
        if (f != null) {
            t.setTypeface(f);
            t.setTextScaleX(STRETCH_FACTOR);
        } else if (bold) t.setTypeface(null, Typeface.BOLD);
    }

    /** text in Comic as styled text, for views we can't set a typeface on (titles) */
    static CharSequence styled(Context c, CharSequence text) {
        Typeface f = comic(c);
        if (f == null) return text;
        SpannableString s = new SpannableString(text);
        s.setSpan(new FaceSpan(f), 0, s.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return s;
    }

    /** The activity's title in Comic: as styled text (the action bar keeps it), and on the title view itself
     *  where there is one (the older title bar) */
    static void title(Activity a, CharSequence text) {
        Typeface f = comic(a);
        if (f == null) { a.setTitle(text); return; }
        a.setTitle(styled(a, text));
        int[] ids = { android.R.id.title, Resources.getSystem().getIdentifier("action_bar_title", "id", "android") };
        for (int id : ids) {
            if (id == 0) continue;
            View v = a.getWindow().getDecorView().findViewById(id);
            if (v instanceof TextView) {
                ((TextView) v).setTypeface(f);
                ((TextView) v).setTextScaleX(STRETCH_FACTOR);
            }
        }
    }

    /** a span that sets the typeface (android.text.style.TypefaceSpan only takes a family name) */
    private static final class FaceSpan extends MetricAffectingSpan {
        private final Typeface face;
        FaceSpan(Typeface face) { this.face = face; }
        private void apply(Paint p) {
            Typeface old = p.getTypeface();
            int style = old != null ? old.getStyle() & ~face.getStyle() : 0;
            p.setTypeface(face);
            p.setTextScaleX(STRETCH_FACTOR);
            if ((style & Typeface.BOLD) != 0) p.setFakeBoldText(true);
        }
        @Override public void updateDrawState(TextPaint p) { apply(p); }
        @Override public void updateMeasureState(TextPaint p) { apply(p); }
    }
}
