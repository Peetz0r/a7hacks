package nl.peetz0r.a7hacks;

import android.app.ActionBar;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.DialogInterface;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Matrix;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.BaseAdapter;
import android.widget.CheckBox;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.TextView;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * "Correct lens": the newest photos with the lens in their EXIF, to mark the ones taken with the wrong Manual Focal
 * Length and give them another lens from A7HACKS.INI (LensFix; a RAW and its JPEG together). Nothing is written until
 * a lens is chosen.
 *
 * Keys: wheel 1 (or up and down) moves, the centre button marks a photo or not, wheel 2 marks a row of them: clockwise
 * marks this one and goes to the next, the other way goes back and takes the mark off. C1 (or right) goes to the
 * button that asks for the lens, C1 there presses it. C3 shows the photo full screen (show).
 */
public class LensFixActivity extends Activity {
    private static final int HIGHLIGHT = 0xFF316E85;    // as the settings' drop-down lists: an even colour
    private static final int GREY = 0xFF808080;
    private static final int MOST = 100;                // photos in the list
    private static final String FOLDER = "\\d{3}MSDCF|\\d{8}", PHOTO = "(?i)[A-Z_0-9]{4}\\d{4}\\.(JPG|ARW)";

    /** One photo: its JPEG, its RAW or both */
    private static final class Photo {
        final List<File> files = new ArrayList<File>();
        String name;
        LensFix.Info info;
        Bitmap thumb;
        boolean marked;
    }

    private final List<Photo> photos = new ArrayList<Photo>();   // as shown (UI thread only)
    private final Adapter adapter = new Adapter();
    private ListView list;
    private TextView status;
    private ImageButton fix;
    private boolean writing;
    private volatile int loading;                       // the number of the newest load; an older one stops

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        status = new TextView(this);
        status.setTextSize(15);
        status.setPadding(16, 6, 16, 6);
        Fonts.comic(status, false);
        root.addView(status);
        list = new ListView(this);
        list.setSelector(new ColorDrawable(HIGHLIGHT));
        list.setAdapter(adapter);
        list.setOnItemClickListener(new AdapterView.OnItemClickListener() {
            public void onItemClick(AdapterView<?> l, View v, int at, long id) { mark(at, !photos.get(at).marked); }
        });
        root.addView(list, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        fix = new ImageButton(this);
        fix.setImageResource(android.R.drawable.ic_menu_edit);
        fix.setContentDescription("Choose the lens");
        fix.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { chooseLens(); }
        });
        ActionBar bar = getActionBar();
        bar.setCustomView(fix, new ActionBar.LayoutParams(ActionBar.LayoutParams.WRAP_CONTENT,
            ActionBar.LayoutParams.MATCH_PARENT, Gravity.RIGHT | Gravity.CENTER_VERTICAL));
        bar.setDisplayShowCustomEnabled(true);
        setContentView(root);
        Fonts.title(this, getText(R.string.app_name) + "    " + getTitle());
        load();
        list.requestFocus();
    }

    @Override
    protected void onRestart() {
        super.onRestart();
        if (!writing) load();                           // there may be new photos
    }

    @Override
    protected void onResume() {
        super.onResume();
        Navigation.giveHalfPressToCamera(this);
    }

    @Override
    protected void onDestroy() {
        loading++;                                      // stops the load; writing goes on to its end
        super.onDestroy();
    }

    // ---- the list

    private void load() {
        final int me = ++loading;
        photos.clear();
        adapter.notifyDataSetChanged();
        showStatus("Reading the photos...");
        new Thread() {
            public void run() {
                File sd = Starter.sdRoot();
                final String none = sd == null ? "No SD card" : "No photos";
                if (sd != null) {
                    for (final Photo p : newest(new File(sd, "DCIM"))) {
                        if (loading != me) return;
                        p.info = LensFix.read(p.files.get(0));
                        if (p.info.thumbLength > 0) {
                            BitmapFactory.Options o = new BitmapFactory.Options();
                            o.inPreferredConfig = Bitmap.Config.RGB_565;
                            Bitmap t = BitmapFactory.decodeByteArray(p.info.head, p.info.thumbAt, p.info.thumbLength, o);
                            if (t != null) p.thumb = upright(withoutBars(t), p.info.rotate);
                        }
                        p.info.head = null;             // 64 KB each
                        runOnUiThread(new Runnable() {
                            public void run() {
                                if (loading != me) return;
                                photos.add(p);
                                adapter.notifyDataSetChanged();
                                if (photos.size() == 1) { list.setSelection(0); showStatus(null); }
                            }
                        });
                    }
                }
                runOnUiThread(new Runnable() {
                    public void run() { if (loading == me && photos.isEmpty()) showStatus(none); }
                });
            }
        }.start();
    }

    /** This camera's newest photos, newest first: by folder and file number, not by date (the clock may have changed) */
    private static List<Photo> newest(File dcim) {
        List<Photo> out = new ArrayList<Photo>();
        String[] dirs = dcim.list();
        if (dirs == null) return out;
        Arrays.sort(dirs, Collections.reverseOrder());
        for (String dir : dirs) {
            if (!dir.matches(FOLDER)) continue;
            String[] names = new File(dcim, dir).list();
            if (names == null) continue;
            TreeMap<String, Photo> found = new TreeMap<String, Photo>(Collections.reverseOrder());
            for (String n : names) {
                if (!n.matches(PHOTO)) continue;
                String stem = n.substring(0, 8), key = stem.substring(4) + stem;     // _DSC1234 (Adobe RGB) next to DSC01235
                Photo p = found.get(key);
                if (p == null) { p = new Photo(); p.name = stem; found.put(key, p); }
                File f = new File(new File(dcim, dir), n);
                if (n.toUpperCase(java.util.Locale.US).endsWith(".JPG")) p.files.add(0, f); else p.files.add(f);
            }
            for (Photo p : found.values()) {
                out.add(p);
                if (out.size() >= MOST) return out;
            }
        }
        return out;
    }

    private void mark(int at, boolean on) {
        if (writing || at < 0 || at >= photos.size()) return;
        Photo p = photos.get(at);
        p.marked = on && p.info.refused == null;
        adapter.notifyDataSetChanged();
        showStatus(null);
    }

    private List<Photo> marked() {
        List<Photo> m = new ArrayList<Photo>();
        for (Photo p : photos) if (p.marked) m.add(p);
        return m;
    }

    /** TEXT above the list, or (null) how many photos are marked */
    private void showStatus(String text) {
        int n = marked().size();
        status.setText(text != null ? text : n == 0 ? "Mark the photos with the wrong lens" : count(n) + " marked");
        fix.setEnabled(n > 0 && !writing);
        if (!fix.isEnabled() && fix.hasFocus()) list.requestFocus();
    }

    private static String count(int n) { return n == 1 ? "1 photo" : n + " photos"; }

    private static String lens(int mm, String model) {
        return (mm > 0 ? mm + " mm" : "-- mm") + "   " + (model == null || model.length() == 0 ? LensBlock.NO_NAME : model);
    }

    private final class Adapter extends BaseAdapter {
        public int getCount() { return photos.size(); }
        public Object getItem(int at) { return photos.get(at); }
        public long getItemId(int at) { return at; }

        public View getView(int at, View old, ViewGroup parent) {
            LinearLayout row = (LinearLayout) old;
            if (row == null) {
                row = new LinearLayout(LensFixActivity.this);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(8, 3, 8, 3);
                CheckBox box = new CheckBox(LensFixActivity.this);
                box.setFocusable(false);                // the row has the focus and the click
                box.setClickable(false);
                row.addView(box);
                ImageView thumb = new ImageView(LensFixActivity.this);
                thumb.setScaleType(ImageView.ScaleType.FIT_CENTER);
                row.addView(thumb, new LinearLayout.LayoutParams(96, 64));
                TextView text = new TextView(LensFixActivity.this);
                text.setTextSize(15);
                text.setPadding(16, 0, 0, 0);
                Fonts.comic(text, false);
                row.addView(text);
            }
            Photo p = photos.get(at);
            CheckBox box = (CheckBox) row.getChildAt(0);
            box.setChecked(p.marked);
            box.setEnabled(p.info.refused == null);
            ((ImageView) row.getChildAt(1)).setImageBitmap(p.thumb);
            StringBuilder s = new StringBuilder(p.name);
            for (File f : p.files) s.append(f == p.files.get(0) ? "  " : "+").append(f.getName().substring(9));
            String t = p.info.taken;
            if (t.length() == 19) s.append("   ").append(t.substring(0, 10).replace(':', '-')).append(t.substring(10, 16));
            s.append('\n').append(lens(p.info.mm, p.info.model));
            if (p.info.refused != null) s.append("  (").append(p.info.refused).append(')');
            TextView text = (TextView) row.getChildAt(2);
            text.setText(s);
            text.setTextColor(p.info.refused == null ? 0xFFFFFFFF : GREY);
            return row;
        }
    }

    // ---- full screen

    /** The photo full screen: its thumbnail at once, sharp when the preview is in. MENU goes back to the list, the centre
     *  button marks it and goes back. */
    private void show(final int at) {
        if (at < 0 || at >= photos.size()) return;
        final Photo p = photos.get(at);
        final ImageView v = new ImageView(this);
        v.setBackgroundColor(0xFF000000);
        v.setScaleType(ImageView.ScaleType.FIT_CENTER);
        if (p.thumb != null) v.setImageBitmap(p.thumb);
        final Dialog d = new Dialog(this, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        d.setContentView(v, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        Navigation.keys(this, d, new DialogInterface.OnKeyListener() {
            public boolean onKey(DialogInterface di, int keyCode, KeyEvent e) {
                if (Navigation.isMenu(keyCode) || Navigation.isHalfPress(keyCode, e)) return false;     // Navigation closes it
                boolean centre = keyCode == KeyEvent.KEYCODE_DPAD_CENTER || keyCode == KeyEvent.KEYCODE_ENTER;
                if (centre && e.getAction() == KeyEvent.ACTION_UP) {    // at the release, or the list would get that
                    d.dismiss();
                    mark(at, true);
                }
                return centre || Navigation.wheel(e.getScanCode()) != 0 || e.getScanCode() == Navigation.C1
                    || e.getScanCode() == Navigation.C3;
            }
        });
        d.show();
        new Thread() {
            public void run() {
                byte[] b = LensFix.preview(p.files.get(0), p.info);
                if (b == null) return;
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inSampleSize = 2;                     // 808x540, for the 640x480 screen
                Bitmap small = BitmapFactory.decodeByteArray(b, 0, b.length, o);
                if (small == null) return;
                final Bitmap up = upright(small, p.info.rotate);
                runOnUiThread(new Runnable() {
                    public void run() { if (d.isShowing()) v.setImageBitmap(up); }
                });
            }
        }.start();
    }

    /** A thumbnail is 160x120, with a 3:2 photo between black bars above and below */
    private static Bitmap withoutBars(Bitmap b) {
        int h = b.getWidth() * 2 / 3;
        return b.getHeight() <= h ? b : Bitmap.createBitmap(b, 0, (b.getHeight() - h) / 2, b.getWidth(), h);
    }

    private static Bitmap upright(Bitmap b, int degrees) {
        if (degrees == 0) return b;
        Matrix m = new Matrix();
        m.setRotate(degrees);
        return Bitmap.createBitmap(b, 0, 0, b.getWidth(), b.getHeight(), m, true);
    }

    // ---- the lens

    /** Asks for the lens, the camera's current one first in focus: usually it has been set right by now */
    private void chooseLens() {
        final List<Photo> todo = marked();
        if (todo.isEmpty() || writing) return;
        final int now = new SteadyShot(Starter.SAMPLE_FILE, 5000).read();
        final TreeMap<Integer, LensProfiles.Profile> lenses = new TreeMap<Integer, LensProfiles.Profile>();
        Map<Integer, LensProfiles.Profile> ini = StartService.profiles;
        if (ini != null) lenses.putAll(ini);
        if (now > 0 && !lenses.containsKey(now)) lenses.put(now, null);     // not in A7HACKS.INI: the focal length only
        final List<Integer> mms = new ArrayList<Integer>(lenses.keySet());

        final ListView lv = new ListView(this);
        lv.setSelector(new ColorDrawable(HIGHLIGHT));
        lv.setAdapter(new BaseAdapter() {
            public int getCount() { return mms.size(); }
            public Object getItem(int at) { return mms.get(at); }
            public long getItemId(int at) { return at; }
            public View getView(int at, View old, ViewGroup parent) {
                TextView t = old != null ? (TextView) old : new TextView(LensFixActivity.this);
                LensProfiles.Profile p = lenses.get(mms.get(at));
                t.setTextSize(17);
                t.setPadding(20, 10, 20, 10);
                Fonts.comic(t, false);
                t.setText(lens(mms.get(at), p != null ? p.model : null));
                return t;
            }
        });
        AlertDialog.Builder b = new AlertDialog.Builder(this)
            .setTitle(Fonts.styled(this, "Lens for " + count(todo.size())));
        if (mms.isEmpty()) b.setMessage(Fonts.styled(this, "No lenses in A7HACKS.INI"));
        else b.setView(lv);
        final AlertDialog d = b.create();
        lv.setOnItemClickListener(new AdapterView.OnItemClickListener() {
            public void onItemClick(AdapterView<?> l, View v, int at, long id) {
                d.dismiss();
                write(todo, mms.get(at), lenses.get(mms.get(at)));
            }
        });
        Navigation.keys(this, d, new DialogInterface.OnKeyListener() {
            public boolean onKey(DialogInterface di, int keyCode, KeyEvent e) {
                int w = Navigation.wheel(e.getScanCode());
                if (w == 0) return e.getScanCode() == Navigation.C1;
                if (e.getAction() == KeyEvent.ACTION_DOWN && Math.abs(w) == 1) move(lv, w);
                return true;
            }
        });
        d.show();
        lv.requestFocus();
        lv.setSelection(Math.max(0, mms.indexOf(now)));
    }

    private void write(final List<Photo> todo, final int mm, final LensProfiles.Profile p) {
        writing = true;
        showStatus("Correcting...");
        new Thread() {
            public void run() {
                final StringBuilder errors = new StringBuilder();
                int n = 0, bad = 0;
                for (final Photo x : todo) {
                    final String at = "Correcting " + ++n + "/" + todo.size();
                    runOnUiThread(new Runnable() { public void run() { showStatus(at); } });
                    boolean ok = true;
                    for (File f : x.files) {
                        String e = LensFix.write(f, mm, p, Starter.cardOffset());
                        if (e == null) continue;
                        ok = false;
                        AppLog.add("correct lens: " + f.getName() + ": " + e);
                        if (bad++ < 5) errors.append(f.getName()).append(": ").append(e).append('\n');
                    }
                    final LensFix.Info now = LensFix.read(x.files.get(0));
                    now.head = null;
                    final boolean done = ok;
                    runOnUiThread(new Runnable() {
                        public void run() { x.info = now; if (done) x.marked = false; adapter.notifyDataSetChanged(); }
                    });
                }
                AppLog.add("correct lens: " + count(todo.size()) + ", " + (bad == 0 ? "" : bad + " files failed, ")
                    + LensBlock.describe(mm, p));
                final int failed = bad;
                runOnUiThread(new Runnable() {
                    public void run() {
                        writing = false;
                        showStatus(failed == 0 ? count(todo.size()) + " corrected: " + lens(mm, p != null ? p.model : null) : null);
                        list.requestFocus();
                        if (failed == 0 || isFinishing()) return;
                        AlertDialog d = new AlertDialog.Builder(LensFixActivity.this)
                            .setTitle(Fonts.styled(LensFixActivity.this, failed == 1 ? "1 file not corrected" : failed + " files not corrected"))
                            .setMessage(Fonts.styled(LensFixActivity.this, errors.toString().trim()))
                            .setPositiveButton(android.R.string.ok, null).create();
                        Navigation.keys(LensFixActivity.this, d);
                        d.show();
                    }
                });
            }
        }.start();
    }

    // ---- the keys

    /** the next line (DIR 1) or the one before (-1); stops at the ends */
    private static void move(ListView l, int dir) {
        l.requestFocus();
        l.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, dir > 0 ? KeyEvent.KEYCODE_DPAD_DOWN : KeyEvent.KEYCODE_DPAD_UP));
        l.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP, dir > 0 ? KeyEvent.KEYCODE_DPAD_DOWN : KeyEvent.KEYCODE_DPAD_UP));
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int w = Navigation.wheel(e.getScanCode());
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        if (e.getScanCode() == Navigation.C3) {
            if (down && e.getRepeatCount() == 0) show(list.getSelectedItemPosition());
            return true;
        }
        if (w != 0 || e.getScanCode() == Navigation.C1) {
            if (!down) return true;
            if (w == 0) {
                if (fix.hasFocus()) chooseLens(); else if (fix.isEnabled()) fix.requestFocus();
            } else if (Math.abs(w) == 1) move(list, w);
            else if (w == 2) { mark(list.getSelectedItemPosition(), true); move(list, 1); }
            else if (w == -2) { move(list, -1); mark(list.getSelectedItemPosition(), false); }
            return true;
        }
        if (down && list.hasFocus() && e.getKeyCode() == KeyEvent.KEYCODE_DPAD_RIGHT && fix.isEnabled()) {
            fix.requestFocus();
            return true;
        }
        if (down && fix.hasFocus() && (e.getKeyCode() == KeyEvent.KEYCODE_DPAD_LEFT || e.getKeyCode() == KeyEvent.KEYCODE_DPAD_DOWN)) {
            list.requestFocus();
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
}
