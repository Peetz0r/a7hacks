package nl.peetz0r.a7hacks;

import android.app.ActionBar;
import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.drawable.Icon;
import android.os.Bundle;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ViewGroup;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ListPopupWindow;
import android.widget.ListView;
import android.widget.RelativeLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.github.ma1co.openmemories.tweak.Shell;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Random;
import java.util.TreeMap;

/**
 * The settings: A7HACKS.INI's switches as checkboxes and its timezone as two lists (area, then place). Apply writes
 * them into A7HACKS.INI (IniFile: only the values in [config] change, comments and lenses stay) and restarts, as the main
 * screen's Restart does, which reads it again. The file is written by root (the camera's SD card layer, under the
 * name it already has), the only file on the card the app writes.
 */
public class SettingsActivity extends Activity {
    private static final String NONE = "None", OTHER = "Other";
    private static final int HIGHLIGHT = 0xFF316E85;     // the drop-down lists' chosen line (see Picker.open)

    /** the switches that take effect at once, in this order, and their labels */
    private static final int[] NOW = {Switches.TIME24, Switches.LENS, Switches.DISP, Switches.PEAKING, Switches.FS,
        Switches.SUMMER};
    private static final String[] NOW_LABELS = {"24-hour clock", "Vintage lens improvements",
        "Histogram on Level display", "Custom focus peaking color", "Filesystem driver fixes",
        "Automatically set DST"};
    /** the ones that need a cold boot (the pictures can't go back before) */
    private static final int[] COLD = {Switches.FONT, Switches.ACCENT};
    private static final String[] COLD_LABELS = {"Comic font", "Green accent color"};

    private final CheckBox[] boxes = new CheckBox[Switches.NAMES.length];
    private Picker areaList, placeList;
    private final TreeMap<String, List<String>> zones = new TreeMap<String, List<String>>();   // area -> places
    private boolean zonesRead;           // the names are in (before: Apply leaves the timezone as it is)
    /** the zone names, read once per process (or taken from the summer time switch, which reads them anyway) */
    private static volatile TreeMap<String, List<String>> zoneCache;
    private String zone;                 // the timezone as it is now ("Europe/Amsterdam"), or null
    private String text;                 // A7HACKS.INI as it is now (null: there is none)
    private String unreadable;           // its name, when it is there but can't be read
    private ImageButton apply;
    private ImageButton cancel;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Switches sw = load();

        LinearLayout list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(16, 4, 16, 4);
        list.addView(header("Settings"));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        p.setMargins(0, -8, 0, -12);
        for (int i = 0; i < NOW.length; i++) {
            list.addView(box(NOW[i], NOW_LABELS[i], sw), p);
            if (NOW[i] == Switches.SUMMER) list.addView(zoneRow());
        }
        list.addView(header("Disabling these settings requires a cold boot"));
        for (int i = 0; i < COLD.length; i++) list.addView(box(COLD[i], COLD_LABELS[i], sw), p);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(list);

        apply = new ImageButton(this);
        apply.setImageResource(android.R.drawable.ic_menu_save);
        apply.setLayerType(View.LAYER_TYPE_SOFTWARE, null);     // see About's OK: an even focused background
        apply.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { apply(); }
        });

        cancel = new ImageButton(this);
        cancel.setImageResource(android.R.drawable.ic_menu_close_clear_cancel);
        cancel.setLayerType(View.LAYER_TYPE_SOFTWARE, null);     // see About's OK: an even focused background
        cancel.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { finish(); }
        });

        LinearLayout buttons = new LinearLayout(this);
        buttons.setGravity(Gravity.RIGHT);
        buttons.addView(cancel);
        buttons.addView(apply);

        ActionBar ab =  getActionBar();
        ab.setCustomView(buttons, new ActionBar.LayoutParams(ActionBar.LayoutParams.WRAP_CONTENT,
                ActionBar.LayoutParams.MATCH_PARENT, Gravity.RIGHT | Gravity.CENTER_VERTICAL));
        ab.setDisplayShowCustomEnabled(true);

        setContentView(scroll);
        Fonts.title(this, getText(R.string.app_name) + "    " + getTitle());

        showZone(zone);
        if (zoneCache == null && SummerTime.zoneNames != null) zoneCache = byArea(SummerTime.zoneNames);
        if (zoneCache != null) zonesIn(zoneCache);
        else {
            final android.content.Context app = getApplicationContext();
            new Thread() {               // the time zone names (the built-in tzdata, names only): the lists fill in later
                public void run() {
                    final TreeMap<String, List<String>> z = preload(app);
                    runOnUiThread(new Runnable() { public void run() { zonesIn(z); } });
                }
            }.start();
        }
    }

    /** the zone names, read once per process, in the background (only when the summer time switch hasn't read
     *  them: it is off, or still busy) */
    private static synchronized TreeMap<String, List<String>> preload(android.content.Context c) {
        if (zoneCache == null) zoneCache = zoneNames(c);
        return zoneCache;
    }

    /** names by area ("Europe" -> "Amsterdam", ...; ones without an area under Other) */
    private static TreeMap<String, List<String>> byArea(List<String> names) {
        TreeMap<String, List<String>> z = new TreeMap<String, List<String>>();
        for (String n : names) {
            int s = n.indexOf('/');
            String area = s < 0 ? OTHER : n.substring(0, s);
            List<String> ps = z.get(area);
            if (ps == null) { ps = new ArrayList<String>(); z.put(area, ps); }
            ps.add(s < 0 ? n : n.substring(s + 1));
        }
        return z;
    }

    private void zonesIn(TreeMap<String, List<String>> z) {
        for (Map.Entry<String, List<String>> e : z.entrySet()) zones.put(e.getKey(), new ArrayList<String>(e.getValue()));
        zonesRead = true;
        showZone(chosenZone());          // the lists, with what is chosen now
    }

    /** A7HACKS.INI's switches and timezone as they are in the file now (if it can't be read: as last read) */
    private Switches load() {
        File sd = Starter.sdRoot();
        String name = sd != null ? Starter.configName(sd) : null;
        Map<String, String> options = null;
        if (name != null) {
            try {
                text = read(new File(sd, name));
                options = LensProfiles.parseOptions(text);
            } catch (IOException e) {
                unreadable = name;
            }
        }
        if (options != null) {
            zone = options.get("timezone");
            return Switches.from(options, new Switches.Log() { public void log(String line) { } });
        }
        zone = StartService.timezoneWanted;
        Switches s = StartService.switches;
        return s != null ? s : Switches.all();
    }

    private TextView header(String s) {
        TextView t = new TextView(this, null, android.R.attr.listSeparatorTextViewStyle);   // Holo's section header
        t.setText(s);
        t.setAllCaps(false);
        Fonts.comic(t, true);
        return t;
    }

    private CheckBox box(int g, String label, Switches sw) {
        CheckBox c = new CheckBox(this);
        c.setText(label);
        c.setTextSize(15);
        Fonts.comic(c, false);
        c.setChecked(sw.get(g));
        c.setLayerType(View.LAYER_TYPE_SOFTWARE, null);
        boxes[g] = c;
        return c;
    }

    /** "Time zone", the area and the place */
    private View zoneRow() {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 4);
        TextView l = new TextView(this);
        l.setText("Time zone");
        l.setTextSize(15);
        Fonts.comic(l, false);
        row.addView(l);
        areaList = new Picker();
        placeList = new Picker();
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        p.setMargins(12, 0, 0, 0);
        row.addView(areaList.button, p);
        row.addView(placeList.button, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f));
        areaList.changed = new Runnable() {      // another area: its places, the same one if it has it
            public void run() {
                List<String> places = zones.get(areaList.selected());
                if (places == null) places = new ArrayList<String>();
                placeList.set(places, Math.max(places.indexOf(placeList.selected()), 0));
            }
        };
        return row;
    }

    /** the lists, with z chosen (null: None); before the names are read, only z itself */
    private void showZone(String z) {
        String area = NONE, place = null;
        if (z != null && z.length() > 0) {
            int s = z.indexOf('/');
            area = s < 0 ? OTHER : z.substring(0, s);
            place = s < 0 ? z : z.substring(s + 1);
            List<String> ps = zones.get(area);
            if (ps == null) { ps = new ArrayList<String>(); zones.put(area, ps); }
            if (!ps.contains(place)) ps.add(place);      // a name this tzdata doesn't know (yet): kept as it is
        }
        List<String> areas = new ArrayList<String>();
        areas.add(NONE);
        for (String a : zones.keySet()) if (!a.equals(OTHER)) areas.add(a);
        if (zones.containsKey(OTHER)) areas.add(OTHER);
        areaList.set(areas, areas.indexOf(area));
        List<String> places = zones.get(area);
        if (places == null) places = new ArrayList<String>();
        placeList.set(places, place != null ? places.indexOf(place) : -1);
    }

    /** the chosen time zone, or null (None); while the names aren't in yet, the one in the file */
    private String chosenZone() {
        if (!zonesRead) return zone;
        String area = areaList.selected(), place = placeList.selected();
        if (area == null || area.equals(NONE) || place == null) return null;
        return area.equals(OTHER) ? place : area + "/" + place;
    }

    /** MENU or the shutter half-press (the camera reports it as key 0, scan 517): back, as on the main screen */
    private static boolean isBack(int keyCode, KeyEvent event) {
        return keyCode == KeyEvent.KEYCODE_MENU || event.getScanCode() == 517 || keyCode == KeyEvent.KEYCODE_FOCUS;
    }

    /** A list to choose from, looking like a Holo spinner. Not a Spinner: its drop-down list is a window of its own
     *  that no key of ours reaches, so MENU wouldn't close it, and its highlight is drawn unevenly on the camera.
     *  This one opens a drop-down list of our own (ListPopupWindow) which MENU and the half-press close, drawn in
     *  software (see About's OK: an even focused background). */
    private final class Picker {
        final Button button = new Button(SettingsActivity.this, null, android.R.attr.spinnerStyle);
        List<String> items = new ArrayList<String>();
        int sel = -1;
        Runnable changed;

        Picker() {
            Fonts.comic(button, false);
            button.setGravity(Gravity.LEFT | Gravity.CENTER_VERTICAL);
            button.setSingleLine(true);
            button.setFocusable(true);       // the spinner style doesn't say so (a Spinner sets it itself): without
                                             // this the camera's keys go past it
            button.setLayerType(View.LAYER_TYPE_SOFTWARE, null);
            button.setOnClickListener(new View.OnClickListener() {
                public void onClick(View v) { open(); }
            });
        }

        void set(List<String> list, int i) {
            items = list;
            sel = i >= 0 && i < list.size() ? i : list.isEmpty() ? -1 : 0;
            button.setText(sel >= 0 ? list.get(sel) : "");
            button.setEnabled(!list.isEmpty());
        }

        String selected() { return sel >= 0 && sel < items.size() ? items.get(sel) : null; }

        void open() {
            if (items.isEmpty()) return;
            final ListPopupWindow w = new ListPopupWindow(SettingsActivity.this);
            w.setAnchorView(button);
            w.setModal(true);
            w.setAdapter(adapter(items));
            w.setOnItemClickListener(new AdapterView.OnItemClickListener() {
                public void onItemClick(AdapterView<?> parent, View v, int pos, long id) {
                    w.dismiss();
                    if (pos != sel) {
                        set(items, pos);
                        if (changed != null) changed.run();
                    }
                }
            });
            w.show();
            ListView lv = w.getListView();
            lv.setLayerType(View.LAYER_TYPE_SOFTWARE, null);
            // Holo's highlight is a translucent nine-patch that the camera still drew with a darker middle (the panel
            // has 4 bits per colour): a plain one in its colour instead, (49, 110, 133), which the panel shows as the
            // highlight's own (51, 102, 136)
            lv.setSelector(new android.graphics.drawable.ColorDrawable(HIGHLIGHT));
            lv.setOnKeyListener(new View.OnKeyListener() {
                public boolean onKey(View v, int keyCode, KeyEvent event) {
                    if (!isBack(keyCode, event)) return false;
                    if (event.getAction() == KeyEvent.ACTION_UP) w.dismiss();
                    return true;
                }
            });
            if (sel >= 0) w.setSelection(sel);
        }
    }

    /** a list in Comic Relief, like the rest */
    private ArrayAdapter<String> adapter(List<String> items) {
        return new ArrayAdapter<String>(this, android.R.layout.simple_spinner_item, items) {
            @Override
            public View getView(int pos, View v, ViewGroup parent) {
                TextView t = (TextView) super.getView(pos, v, parent);
                Fonts.comic(t, false);
                return t;
            }
        };
    }

    /** the built-in tzdata's zone names by area */
    private static TreeMap<String, List<String>> zoneNames(android.content.Context c) {
        try {
            String builtIn = null;
            for (String n : c.getAssets().list(""))
                if (n.startsWith("tzdata") && (n.endsWith(".tar") || n.endsWith(".tar.gz"))
                        && (builtIn == null || n.compareTo(builtIn) > 0))
                    builtIn = n;
            if (builtIn == null) return new TreeMap<String, List<String>>();
            InputStream in = c.getAssets().open(builtIn);
            try {
                return byArea(TzData.names(in));
            } finally {
                in.close();
            }
        } catch (IOException e) {
            AppLog.add("settings: the time zone names: " + e.getMessage());
            return new TreeMap<String, List<String>>();
        }
    }

    private void apply() {
        final Switches sw = Switches.all();
        for (int g = 0; g < boxes.length; g++) if (boxes[g] != null) sw.set(g, boxes[g].isChecked());
        final String tz = chosenZone();
        apply.setEnabled(false);
        new Thread() {
            public void run() {
                final String error = write(IniFile.withConfig(text, sw, tz), sw.get(Switches.FS));
                if (error == null) {
                    StartService.restart(SettingsActivity.this);
                    runOnUiThread(new Runnable() { public void run() { finish(); } });
                } else runOnUiThread(new Runnable() {
                    public void run() {
                        apply.setEnabled(true);
                        new AlertDialog.Builder(SettingsActivity.this).setTitle("Settings")
                            .setMessage(error).setPositiveButton(android.R.string.ok, null).show();
                    }
                });
            }
        }.start();
    }

    /** The new A7HACKS.INI onto the card, read back to check: under the name it has, or as A7HACKS.INI when there
     *  is none, or when the file system switch goes off and its name isn't in capitals (without that switch the
     *  camera only opens it in capitals). null when done, else what went wrong. */
    private String write(String ini, boolean fs) {
        File sd = Starter.sdRoot();
        if (sd == null) return "No SD card";
        if (unreadable != null)
            return unreadable + " is on the SD card but can't be read now, so it isn't overwritten (file system: "
                + Starter.fsStatus() + ")";
        String name = Starter.configName(sd);
        boolean exists = name != null;
        if (name == null) name = "A7HACKS.INI";
        else if (!name.equals("A7HACKS.INI") && !Starter.caseBlind())
            return name + " can't be written now: the camera only opens A7HACKS.INI in capitals without the file"
                + " system switch. Rename it to A7HACKS.INI on a PC.";
        boolean caps = !fs && !name.equals("A7HACKS.INI");     // to be renamed
        String target = caps ? "A7HACKS.INI" : name;
        try {
            File tmp = new File(getFilesDir(), "ini.new");
            FileOutputStream o = new FileOutputStream(tmp);
            try { o.write(ini.getBytes("UTF-8")); } finally { o.close(); }
            tmp.setReadable(true, false);
            String src = "'/android" + tmp.getAbsolutePath() + "'";
            String dir = "/android" + sd.getCanonicalPath();
            // The new file next to the old one first (the card makes new names capitals), then the old one aside and
            // the new one in its place, and only then the old one gone: never without one of them, never a half
            // written one. Shell.exec only queues the command, so it says when it's done in WRITE_DONE (RAM), with a
            // number of ours and the exit code; until then the temporary file stays (the command still reads it).
            String token = Integer.toString(1 + new Random().nextInt(1000000));
            String cmd = "cd '" + dir + "'&&rm -f A7HACKS.OLD&&cat " + src + ">A7HACKS.NEW"
                + (exists ? "&&mv '" + name + "' A7HACKS.OLD&&mv A7HACKS.NEW '" + target + "'&&rm A7HACKS.OLD"
                          : "&&mv A7HACKS.NEW '" + target + "'")
                + ";echo " + token + " $?>/android/dev/a7hacks.wr";
            if (cmd.length() > Starter.MAX_COMMAND) return "Writing " + name + " failed: the command is too long";
            Shell.exec(cmd);
            String done = null;
            for (int i = 0; i < 300; i++) {     // up to 30 s: the root shell may still be busy with a restart
                done = readDone(token);
                if (done != null) break;
                Thread.sleep(100);
            }
            if (done == null)
                return "Writing " + name + " didn't finish within 30 s (the root shell is busy?). It may still happen:"
                    + " look at the SD card before you try again";
            tmp.delete();
            if (!done.equals("0"))
                return "Writing " + name + " failed (exit code " + done + "). If it's gone from the SD card, the old one"
                    + " is A7HACKS.OLD and the new one A7HACKS.NEW";
            String now = Starter.configName(sd);     // the card may have changed the name's case
            name = now != null ? now : target;
            String back = read(new File(sd, name));
            if (!ini.equals(back)) return "Writing " + name + " went wrong: it reads back differently";
            AppLog.add("settings: written to " + name + (caps ? " (renamed: the camera opens it in capitals only, with the"
                + " file system switch off)" : ""));
            return null;
        } catch (Throwable t) {
            return "Writing " + name + " failed: " + t.getMessage();
        }
    }

    /** /android/dev/a7hacks.wr, written by the root command when it's done: our number and its exit code. The exit
     *  code when the number is ours, else null (not done yet, or an older one's). */
    private static String readDone(String token) {
        try {
            String s = read(WRITE_DONE).trim();
            return s.startsWith(token + " ") ? s.substring(token.length() + 1).trim() : null;
        } catch (IOException e) {
            return null;
        }
    }

    private static final File WRITE_DONE = new File("/dev/a7hacks.wr");     // /android/dev/a7hacks.wr for root

    private static String read(File f) throws IOException {
        InputStream in = new FileInputStream(f);
        try {
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            byte[] b = new byte[4096];
            int n;
            while ((n = in.read(b)) > 0) {
                o.write(b, 0, n);
                if (o.size() > 100000) throw new IOException("too big");
            }
            return o.toString("UTF-8");
        } finally {
            in.close();
        }
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        // MENU or the shutter half-press: back to the main screen, nothing written
        if (isBack(keyCode, event)) {
            finish();
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }
}
