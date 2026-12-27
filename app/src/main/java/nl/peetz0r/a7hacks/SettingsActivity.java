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
import android.widget.EditText;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ListPopupWindow;
import android.widget.ListView;
import android.widget.RelativeLayout;
import android.widget.ImageView;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import com.github.ma1co.openmemories.tweak.NativeException;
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
 * The settings: A7HACKS.INI's switches as checkboxes (the accent colour with its hue on a slider below it, focus
 * peaking with its colour picker, whose own Apply writes its colour at once: savePeak) and its
 * timezone as two lists (area, then place). Apply writes
 * them into A7HACKS.INI (IniFile: only the values in [config] change, comments and lenses stay) and restarts the loops
 * (StartService.restart), which reads it again. The file is written by root (the camera's SD card layer, under the
 * name it already has); besides it the app only writes to photos, their lens (LensFixActivity).
 */
public class SettingsActivity extends Activity {
    private static final String OTHER = "Other";
    private static final int HIGHLIGHT = 0xFF316E85;     // the drop-down lists' chosen line (see Picker.open)

    /** the switches that take effect at once, in this order, and their labels */
    private static final int[] NOW = {Switches.TIME24, Switches.LENS, Switches.DISP, Switches.OSD, Switches.SHUTDOWN,
        Switches.FS, Switches.NFC};
    private static final String[] NOW_LABELS = {"24-hour clock", "Vintage lens improvements",
        "Histogram on Level display", "On Screen Display enhancements", "Shutdown screen (SHUTDOWN.GIF or .PNG)",
        "Filesystem driver fixes", "Custom NFC tag, http(s):// or tel: or mailto:"};
    /** the shutdown screen's slider: 0.5 .. 10 s in quarters (A7HACKS.INI may say more, up to 60 s) */
    private static final int SHUTDOWN_STEP = 250, SHUTDOWN_SLIDER_MAX = 10000;
    /** the looks: the font, focus peaking's colour with its picker below it, and the accent colour with its hue
     *  below it (next to each other: peaking can take the accent colour) */
    private static final int[] LOOKS = {Switches.FONT, Switches.PEAKING, Switches.ACCENT};
    private static final String[] LOOKS_LABELS = {"Comic font", "Custom focus peaking color", "Accent color"};

    private final CheckBox[] boxes = new CheckBox[Switches.NAMES.length];
    private Picker areaList, placeList;
    private CheckBox tzBox;              // "Automatic timezone handling": off is timezone = off
    private CheckBox sshBox;             // "SSH/SFTP server": [ssh] enabled (Ssh)
    private Picker shellList, sftpList;  // below it: [ssh] shell and sftp, Ssh.MODES as MODE_LABELS say
    private static final String[] MODE_LABELS = {"Disabled", "Read-Only", "Read/Write"};
    private CheckBox chargeBox;          // "Charge while on": [charge_while_on] enabled (ChargeWhileOn)
    private Picker chargerList, computerList;   // below it: its currents, ChargeWhileOn.CURRENTS as its LABELS say
    private SeekBar hueBar;              // the accent colour's hue, -180 .. 180 (progress + HUE_MIN), while it is on
    private static final int HUE_MIN = -180;
    private int peak;                    // focus peaking's own colour (RGB): A7HACKS.INI's, or the picker's since
    private int hueAtStart;              // accentcolor's hue as read (until the slider is there)
    private boolean accentAtStart;       // accentcolor as read (until its checkbox is there)
    private Button peakButton;           // the picker
    private CheckBox peakAccent;         // "Use accent color": peaking = accent
    private EditText nfcText;            // the NFC tag's link, below its checkbox
    private SeekBar shutdownBar;         // the shutdown screen's time, below its checkbox (progress = quarters past 0.5 s)
    private int shutdownMs;              // A7HACKS.INI's, until the slider moves (it may be past the slider's end)
    private ImageView peakSquare;        // the colour peaking gets, at the end of its line
    private boolean applied;             // Apply wrote A7HACKS.INI (the service hands its colour to the helper)
    private final TreeMap<String, List<String>> zones = new TreeMap<String, List<String>>();   // area -> places
    private boolean zonesRead;           // the names are in (before: Apply leaves the timezone as it is)
    /** the zone names, read once per process (or taken from the summer time switch, which reads them anyway) */
    private static volatile TreeMap<String, List<String>> zoneCache;
    private String zone;                 // the timezone as it is now ("Europe/Amsterdam"), or null
    private String text;                 // A7HACKS.INI as it is now (null: there is none)
    private String unreadable;           // its name, when it is there but can't be read
    private ImageButton apply;
    private LinearLayout content;        // the page (the settings), for focus to wrap to its last one
    private ImageButton cancel;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Switches sw = load();
        peak = sw.peakColour();          // the picker starts at what is shown (the accent colour's, if that)
        hueAtStart = sw.hue();
        accentAtStart = sw.get(Switches.ACCENT);

        LinearLayout list = new LinearLayout(this);
        content = list;
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(16, 4, 16, 4);
        list.addView(header("Settings"));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        p.setMargins(0, -8, 0, -12);
        for (int i = 0; i < NOW.length; i++) {
            list.addView(box(NOW[i], NOW_LABELS[i], sw), p);
            if (NOW[i] == Switches.NFC) list.addView(nfcRow(sw));
            if (NOW[i] == Switches.SHUTDOWN) list.addView(shutdownRow(sw));
        }
        list.addView(zoneRow(p));
        for (int i = 0; i < LOOKS.length; i++) {
            list.addView(box(LOOKS[i], LOOKS_LABELS[i], sw), p);
            if (LOOKS[i] == Switches.PEAKING) list.addView(peakingRow(sw));
        }
        list.addView(hueRow(sw));
        list.addView(header("Network"));
        sshBox = new CheckBox(this);
        sshBox.setText("SSH/SFTP server");
        sshBox.setTextSize(15);
        Fonts.comic(sshBox, false);
        String sshSec = text != null ? Ssh.section(text) : StartService.sshSection;
        sshBox.setChecked(Ssh.enabled(sshSec));
        list.addView(sshBox, p);
        list.addView(sshRow(sshSec));
        list.addView(header("Power"));
        chargeBox = new CheckBox(this);
        chargeBox.setText("Charge while on");
        chargeBox.setTextSize(15);
        Fonts.comic(chargeBox, false);
        String chargeSec = text != null ? ChargeWhileOn.section(text) : StartService.chargeSection;
        chargeBox.setChecked(ChargeWhileOn.enabled(chargeSec));
        list.addView(chargeBox, p);
        list.addView(chargeRow(chargeSec));
        ScrollView scroll = new ScrollView(this);
        scroll.addView(list);

        apply = new ImageButton(this);
        apply.setImageResource(android.R.drawable.ic_menu_save);
        apply.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { apply(); }
        });

        cancel = new ImageButton(this);
        cancel.setImageResource(android.R.drawable.ic_menu_close_clear_cancel);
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
        showZone(listZone());            // the lists, with what is chosen now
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
            if (zone != null && zone.equalsIgnoreCase("off")) zone = null;      // shown as Off
            return Switches.from(options, new Switches.Log() { public void log(String line) { } });
        }
        zone = StartService.timezoneWanted;
        Switches s = StartService.switches;
        return s != null ? s : Switches.defaults();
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
        boxes[g] = c;
        return c;
    }

    /** below "Custom focus peaking color": a button that opens the picker, "Use accent color" (then the accent
     *  colour as the slider below says, and no picker), and at the end of the line a square in the colour peaking
     *  gets, like the accent colour's; only while the checkbox is on. The picker's Apply writes its colour into
     *  A7HACKS.INI and onto the camera at once (savePeak); until then the camera keeps the one it has. */
    private View peakingRow(Switches sw) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 8);
        peakButton = new Button(this);
        peakButton.setText("Color picker");
        peakButton.setTextSize(15);
        Fonts.comic(peakButton, false);
        peakButton.setPadding(24, peakButton.getPaddingTop(), 24, peakButton.getPaddingBottom());
        peakButton.setLayerType(View.LAYER_TYPE_SOFTWARE, null);     // see About's OK: an even focused background
        peakButton.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                PeakingColor.pick(SettingsActivity.this, peak, new PeakingColor.Done() {
                    public void done(int rgb) {
                        peak = rgb & 0xFFFFFF;
                        showPeak();
                        savePeak(peak);
                    }
                });
            }
        });
        peakAccent = new CheckBox(this);
        peakAccent.setText("Use accent color");
        peakAccent.setTextSize(15);
        Fonts.comic(peakAccent, false);
        peakAccent.setChecked(sw.peakAccent());
        peakAccent.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton c, boolean on) { showPeak(); }
        });
        boxes[Switches.PEAKING].setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton c, boolean on) { showPeak(); }
        });
        peakSquare = new ImageView(this);
        peakSquare.setPadding(12, 0, 0, 0);
        row.addView(peakButton);
        LinearLayout.LayoutParams ap = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        ap.leftMargin = 16;
        row.addView(peakAccent, ap);
        row.addView(peakSquare);
        showPeak();
        return row;
    }

    /** The picker's Apply: its colour into A7HACKS.INI at once ("peaking = RRGGBB"), the rest of the file as it is
     *  (the page's other changes wait for the page's own Apply). Peaking off in the file: the loops start anew, as at
     *  Apply, so they take it (its label, its colour); on: the helper has the colour already (the picker wrote it). */
    private void savePeak(final int rgb) {
        final String before = text;
        new Thread() {
            public void run() {
                Map<String, String> options = before != null ? LensProfiles.parseOptions(before) : null;
                Switches file = options != null
                    ? Switches.from(options, new Switches.Log() { public void log(String line) { } }) : Switches.defaults();
                String tz = options != null ? options.get("timezone") : null;
                boolean wasOn = file.get(Switches.PEAKING);
                file.set(Switches.PEAKING, true);
                file.setPeak(rgb);
                file.setPeakAccent(false);
                final String ini = IniFile.withConfig(before, file, tz == null || tz.equalsIgnoreCase("off") ? null : tz);
                final String error = write(ini, file.get(Switches.FS));
                if (error == null) {
                    Switches s = StartService.switches;
                    if (s != null) { s.setPeak(rgb); s.setPeakAccent(false); }
                    if (!wasOn) StartService.restart(SettingsActivity.this);      // (which gives the helper the colour)
                    else try {
                        PeakingColor.write(Integer.valueOf(rgb));                  // for the helper: now on the camera
                    } catch (NativeException e) {
                        AppLog.add("focus peaking: could not set the custom colour: " + e.getMessage());
                    }
                }
                runOnUiThread(new Runnable() {
                    public void run() {
                        if (error == null) { text = ini; return; }
                        AlertDialog d = new AlertDialog.Builder(SettingsActivity.this).setTitle("Custom focus peaking color")
                            .setMessage(error).setPositiveButton(android.R.string.ok, null).create();
                        Navigation.keys(SettingsActivity.this, d);
                        d.show();
                    }
                });
            }
        }.start();
    }

    /** peaking's line as its checkboxes say: the picker only for its own colour, the square in the colour it gets
     *  (Sony's Yellow while off; the accent colour follows the accent's checkbox and slider) */
    private void showPeak() {
        if (peakSquare == null) return;
        boolean on = boxes[Switches.PEAKING].isChecked(), acc = peakAccent.isChecked();
        boolean accentOn = boxes[Switches.ACCENT] != null ? boxes[Switches.ACCENT].isChecked() : accentAtStart;
        int hue = hueBar != null ? hueBar.getProgress() + HUE_MIN : hueAtStart;
        int rgb = !on ? Switches.PEAK_DEFAULT : acc ? Switches.accentRgb(accentOn, hue) : peak;
        peakButton.setEnabled(on && !acc);
        peakAccent.setEnabled(on);
        peakSquare.setImageDrawable(PeakingColor.symbol(this, rgb | 0xFF000000, 48, 48));
    }

    /** below "SSH/SFTP server": "Shell:" and "SFTP:", each Disabled, Read-Only or Read/Write; only while the
     *  checkbox is on */
    private View sshRow(String section) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 8);
        shellList = new Picker();
        sftpList = new Picker();
        shellList.owner = sftpList.owner = sshBox;
        List<String> labels = java.util.Arrays.asList(MODE_LABELS);
        List<String> modes = java.util.Arrays.asList(Ssh.MODES);
        shellList.set(labels, modes.indexOf(Ssh.mode(section, "shell")));
        sftpList.set(labels, modes.indexOf(Ssh.mode(section, "sftp")));
        sshBox.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton c, boolean on) {
                shellList.button.setEnabled(on);
                sftpList.button.setEnabled(on);
            }
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        lp.setMargins(8, 0, 0, 0);
        row.addView(label("Shell:"));
        row.addView(shellList.button, lp);
        TextView sftp = label("SFTP:");
        sftp.setPadding(16, 0, 0, 0);
        row.addView(sftp);
        row.addView(sftpList.button, lp);
        return row;
    }

    /** below "Charge while on": the current from a charger or power bank, and from a computer, each Off, 500 mA,
     *  900 mA or 1.4 A; only while the checkbox is on */
    private View chargeRow(String section) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 8);
        chargerList = new Picker();
        computerList = new Picker();
        chargerList.owner = computerList.owner = chargeBox;
        List<String> labels = java.util.Arrays.asList(ChargeWhileOn.LABELS);
        List<String> values = java.util.Arrays.asList(ChargeWhileOn.CURRENTS);
        chargerList.set(labels, values.indexOf(ChargeWhileOn.current(section, "current_charger")));
        computerList.set(labels, values.indexOf(ChargeWhileOn.current(section, "current_computer")));
        chargeBox.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton c, boolean on) {
                chargerList.button.setEnabled(on);
                computerList.button.setEnabled(on);
            }
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        lp.setMargins(8, 0, 0, 0);
        row.addView(label("Charger:"));
        row.addView(chargerList.button, lp);
        TextView pc = label("Computer:");
        pc.setPadding(16, 0, 0, 0);
        row.addView(pc);
        row.addView(computerList.button, lp);
        return row;
    }

    private TextView label(String s) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(15);
        Fonts.comic(t, false);
        return t;
    }

    /** below the shutdown screen's checkbox: how long the picture stays, on a slider from 0.5 to 10 s in quarters
     *  (left and right move it a quarter), "2.75 s" left of it; only while the checkbox is on */
    private View shutdownRow(Switches sw) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 8);
        final TextView value = new TextView(this);
        value.setTextSize(15);
        Fonts.comic(value, false);
        value.setMinWidth(64);
        shutdownMs = sw.shutdownMs();
        shutdownBar = new SeekBar(this);
        shutdownBar.setMax((SHUTDOWN_SLIDER_MAX - Switches.SHUTDOWN_MIN) / SHUTDOWN_STEP);
        shutdownBar.setKeyProgressIncrement(1);
        shutdownBar.setProgress((Math.min(shutdownMs, SHUTDOWN_SLIDER_MAX) - Switches.SHUTDOWN_MIN + SHUTDOWN_STEP / 2) / SHUTDOWN_STEP);
        final Runnable show = new Runnable() {
            public void run() {
                boolean on = boxes[Switches.SHUTDOWN].isChecked();
                value.setText(Switches.secs(shutdownMs) + " s");
                shutdownBar.setEnabled(on);
                value.setEnabled(on);
            }
        };
        shutdownBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar sb, int pr, boolean user) {
                if (user) shutdownMs = Switches.SHUTDOWN_MIN + pr * SHUTDOWN_STEP;
                show.run();
            }
            public void onStartTrackingTouch(SeekBar sb) {}
            public void onStopTrackingTouch(SeekBar sb) {}
        });
        boxes[Switches.SHUTDOWN].setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton c, boolean on) { show.run(); }
        });
        row.addView(value);
        row.addView(shutdownBar, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        show.run();
        return row;
    }

    /** below the NFC checkbox: the link phones get, in a text field (Sony's soft keyboard); only while the
     *  checkbox is on. Empty at first: "https://" to go on from. */
    private View nfcRow(Switches sw) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 8);
        nfcText = new EditText(this);
        nfcText.setSingleLine(true);
        nfcText.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_VARIATION_URI);
        nfcText.setFilters(new android.text.InputFilter[] {new android.text.InputFilter.LengthFilter(Switches.NFC_MAX)});
        nfcText.setTextSize(15);
        Fonts.comic(nfcText, false);
        nfcText.setText(sw.nfcUrl().length() > 0 ? sw.nfcUrl() : "https://");
        final CheckBox box = boxes[Switches.NFC];
        nfcText.setEnabled(box.isChecked());
        box.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton c, boolean on) { nfcText.setEnabled(on); }
        });
        row.addView(nfcText, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        return row;
    }

    /** below "Accent color": its hue on a slider (left and right move it, 5 degrees at a time; -180 and 180 are the
     *  same), and a square in the colours it gives Sony's orange: the accent above, the warnings and the level's marks
     *  below (left, right; their own rules: AccentHue); only while the checkbox is on */
    private View hueRow(Switches sw) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 8);
        final ImageView square = new ImageView(this);
        final TextView value = new TextView(this);
        value.setTextSize(15);
        Fonts.comic(value, false);
        value.setMinWidth(64);
        hueBar = new SeekBar(this);
        hueBar.setMax(180 - HUE_MIN);
        hueBar.setKeyProgressIncrement(5);
        hueBar.setProgress(sw.hue() - HUE_MIN);
        final Runnable show = new Runnable() {
            public void run() {
                boolean on = boxes[Switches.ACCENT].isChecked();
                int h = hueBar.getProgress() + HUE_MIN;
                value.setText(on ? (h > 0 ? "+" : "") + h + "\u00b0" : "off");
                square.setImageDrawable(swatch(AccentHue.colours(on ? h : 0), 48));
                hueBar.setEnabled(on);
                value.setEnabled(on);
                showPeak();      // peaking's square, if it takes the accent colour
            }
        };
        final int[] last = {sw.hue()};
        hueBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar sb, int pr, boolean user) {
                int h = pr + HUE_MIN;
                if (h == 0) { sb.setProgress((last[0] > 0 ? -5 : 5) - HUE_MIN); return; }   // 0 is off: on past it
                last[0] = h;
                show.run();
            }
            public void onStartTrackingTouch(SeekBar sb) {}
            public void onStopTrackingTouch(SeekBar sb) {}
        });
        boxes[Switches.ACCENT].setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton b, boolean on) { show.run(); }
        });
        row.addView(value);
        row.addView(hueBar, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        square.setPadding(12, 0, 0, 0);
        row.addView(square);
        show.run();
        return row;
    }

    /** a square of size px with a thin grey edge: the top two thirds in c[0] (the accent), the bottom third in c[1]
     *  (the warnings, left) and c[2] (the level, right) */
    private android.graphics.drawable.Drawable swatch(int[] c, int px) {
        android.graphics.Bitmap bm = android.graphics.Bitmap.createBitmap(px, px, android.graphics.Bitmap.Config.ARGB_8888);
        android.graphics.Canvas cv = new android.graphics.Canvas(bm);
        android.graphics.Paint p = new android.graphics.Paint();
        p.setColor(0xFF808080);
        cv.drawRect(0, 0, px, px, p);
        int in = px - 2, top = 1 + in * 2 / 3, mid = 1 + in / 2;
        p.setColor(c[0] | 0xFF000000); cv.drawRect(1, 1, px - 1, top, p);
        p.setColor(c[1] | 0xFF000000); cv.drawRect(1, top, mid, px - 1, p);
        p.setColor(c[2] | 0xFF000000); cv.drawRect(mid, top, px - 1, px - 1, p);
        android.graphics.drawable.BitmapDrawable d = new android.graphics.drawable.BitmapDrawable(getResources(), bm);
        d.setFilterBitmap(false);
        return d;
    }

    /** "Automatic timezone handling" (a checkbox: off is timezone = off), and below it the area and the place,
     *  which can only be chosen while it is on */
    private View zoneRow(LinearLayout.LayoutParams bp) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        tzBox = new CheckBox(this);
        tzBox.setText("Automatic timezone handling");
        tzBox.setTextSize(15);
        Fonts.comic(tzBox, false);
        tzBox.setChecked(zone != null);
        tzBox.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(android.widget.CompoundButton b, boolean on) { showZone(listZone()); }
        });
        box.addView(tzBox, bp);
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(40, 0, 0, 4);
        box.addView(row);
        areaList = new Picker();
        placeList = new Picker();
        areaList.owner = placeList.owner = tzBox;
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
        return box;
    }

    /** the lists, with z chosen (null: the first one); before the names are read, only z itself */
    private void showZone(String z) {
        String area = null, place = null;
        if (z != null && z.length() > 0) {
            int s = z.indexOf('/');
            area = s < 0 ? OTHER : z.substring(0, s);
            place = s < 0 ? z : z.substring(s + 1);
            List<String> ps = zones.get(area);
            if (ps == null) { ps = new ArrayList<String>(); zones.put(area, ps); }
            if (!ps.contains(place)) ps.add(place);      // a name this tzdata doesn't know (yet): kept as it is
        }
        List<String> areas = new ArrayList<String>();
        for (String a : zones.keySet()) if (!a.equals(OTHER)) areas.add(a);
        if (zones.containsKey(OTHER)) areas.add(OTHER);
        if (area == null && !areas.isEmpty()) area = areas.get(0);
        areaList.set(areas, areas.indexOf(area));
        // no area (timezone = off, before the names are read): no places; a TreeMap throws on a null key, and that
        // crash in onCreate took the whole camera down
        List<String> places = area == null ? null : zones.get(area);
        if (places == null) places = new ArrayList<String>();
        placeList.set(places, place != null ? places.indexOf(place) : -1);
    }

    /** the time zone the lists show (null: none); while the names aren't in yet, the one in the file */
    private String listZone() {
        if (!zonesRead) return zone;
        String area = areaList.selected(), place = placeList.selected();
        if (area == null || place == null) return null;
        return area.equals(OTHER) ? place : area + "/" + place;
    }

    /** the chosen time zone, or null for timezone = off (the checkbox off) */
    private String chosenZone() {
        return tzBox.isChecked() ? listZone() : null;
    }

    /** A list to choose from, looking like a Holo spinner. Not a Spinner: its drop-down list is a window of its own
     *  that no key of ours reaches, so MENU wouldn't close it, and its highlight is drawn unevenly on the camera.
     *  This one opens a drop-down list of our own (ListPopupWindow) which MENU and the half-press close. */
    private final List<Picker> pickers = new ArrayList<Picker>();    // every Picker (for wheel 2)

    private final class Picker {
        final Button button = new Button(SettingsActivity.this, null, android.R.attr.spinnerStyle);
        List<String> items = new ArrayList<String>();
        int sel = -1;
        Runnable changed;
        CheckBox owner;                      // the checkbox it can only be used with, if any

        Picker() {
            pickers.add(this);
            Fonts.comic(button, false);
            button.setGravity(Gravity.LEFT | Gravity.CENTER_VERTICAL);
            button.setSingleLine(true);
            button.setFocusable(true);       // the spinner style doesn't say so (a Spinner sets it itself): without
                                             // this the camera's keys go past it
            button.setOnClickListener(new View.OnClickListener() {
                public void onClick(View v) { open(); }
            });
        }

        void set(List<String> list, int i) {
            items = list;
            sel = i >= 0 && i < list.size() ? i : list.isEmpty() ? -1 : 0;
            button.setText(sel >= 0 ? list.get(sel) : "");
            button.setEnabled(!list.isEmpty() && (owner == null || owner.isChecked()));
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
            // Holo's highlight is a translucent nine-patch that the camera still drew with a darker middle (the panel
            // has 4 bits per colour): a plain one in its colour instead, (49, 110, 133), which the panel shows as the
            // highlight's own (51, 102, 136)
            lv.setSelector(new android.graphics.drawable.ColorDrawable(HIGHLIGHT));
            lv.setOnKeyListener(Navigation.keys(SettingsActivity.this, new Runnable() {
                public void run() { w.dismiss(); }
            }));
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

    /** The shutter half-press back to the camera each time we're in front: Sony's launcher gives it to Android again
     *  whenever it brings us back (coming back from the camera lands here when we were here), and then a half-press
     *  reached us instead of going to shooting (2026-12-18). As MainActivity does. */
    @Override
    protected void onResume() {
        super.onResume();
        Navigation.giveHalfPressToCamera(this);
    }

    private void apply() {
        final Switches sw = Switches.defaults();
        for (int g = 0; g < boxes.length; g++) if (boxes[g] != null) sw.set(g, boxes[g].isChecked());
        sw.setHue(hueBar.getProgress() + HUE_MIN);
        sw.setPeak(peak);
        sw.setPeakAccent(peakAccent.isChecked());
        sw.setNfcUrl(nfcText.getText().toString());
        sw.setShutdownMs(shutdownMs);
        if (sw.get(Switches.NFC) && !Switches.validUrl(sw.nfcUrl())) {
            AlertDialog d = new AlertDialog.Builder(this).setTitle("Settings")
                .setMessage("The NFC tag needs a link such as https://example.org/ (at most " + Switches.NFC_MAX
                    + " characters, no spaces)").setPositiveButton(android.R.string.ok, null).create();
            Navigation.keys(this, d);
            d.show();
            return;
        }
        final String tz = chosenZone();
        final boolean ssh = sshBox.isChecked();
        final String shell = Ssh.MODES[Math.max(shellList.sel, 0)], sftp = Ssh.MODES[Math.max(sftpList.sel, 0)];
        final boolean charge = chargeBox.isChecked();
        final String charger = ChargeWhileOn.CURRENTS[Math.max(chargerList.sel, 0)];
        final String computer = ChargeWhileOn.CURRENTS[Math.max(computerList.sel, 0)];
        apply.setEnabled(false);
        new Thread() {
            public void run() {
                final String error = write(ChargeWhileOn.with(Ssh.with(IniFile.withConfig(text, sw, tz), ssh, sftp, shell), charge, charger, computer),
                    sw.get(Switches.FS));
                if (error == null) {
                    applied = true;
                    StartService.restart(SettingsActivity.this);
                    runOnUiThread(new Runnable() { public void run() { finish(); } });
                } else runOnUiThread(new Runnable() {
                    public void run() {
                        apply.setEnabled(true);
                        AlertDialog d = new AlertDialog.Builder(SettingsActivity.this).setTitle("Settings")
                            .setMessage(error).setPositiveButton(android.R.string.ok, null).create();
                        Navigation.keys(SettingsActivity.this, d);
                        d.show();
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
                + ";echo " + token + " $? >/android/dev/a7hacks.wr";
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

    /** Up and down past the ends of the page wrap around: down from the last setting goes to the top (Apply, Cancel
     *  next to it), up from the top to the last setting. Left and right on the hue slider stop at its ends: held
     *  down, they would otherwise move the focus to whatever lies that way once the slider can't go further. */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        // the control wheels and C1 (Navigation.wheel): wheel 1 moves between the settings and Save, round (step:
        // never a change), wheel 2 changes the one there is (a slider, a drop-down list; never moves), wheel 3 does
        // nothing for now; C1 goes to Save (without saving). Clockwise is down and on.
        int w = Navigation.wheel(e.getScanCode());
        if (w != 0 || e.getScanCode() == Navigation.C1) {
            if (e.getAction() != KeyEvent.ACTION_DOWN) return true;
            if (e.getScanCode() == Navigation.C1) apply.requestFocus();
            else if (Math.abs(w) == 1) step(w > 0 ? 1 : -1);
            else if (Math.abs(w) == 2) change(getCurrentFocus(), w > 0 ? 1 : -1);
            return true;
        }
        if (e.getAction() == KeyEvent.ACTION_DOWN) {
            int k = e.getKeyCode();
            View cur = getCurrentFocus();
            if (cur != null && cur == hueBar && ((k == KeyEvent.KEYCODE_DPAD_LEFT && hueBar.getProgress() == 0)
                    || (k == KeyEvent.KEYCODE_DPAD_RIGHT && hueBar.getProgress() == hueBar.getMax())))
                return true;
            if (cur != null && (k == KeyEvent.KEYCODE_DPAD_DOWN || k == KeyEvent.KEYCODE_DPAD_UP)
                    && cur.focusSearch(k == KeyEvent.KEYCODE_DPAD_DOWN ? View.FOCUS_DOWN : View.FOCUS_UP) == null) {
                View to = k == KeyEvent.KEYCODE_DPAD_DOWN ? apply : lastFocusable(content);
                if (to != null && to != cur && to.requestFocus()) {
                    if (k == KeyEvent.KEYCODE_DPAD_UP) to.requestRectangleOnScreen(new android.graphics.Rect(0, 0, to.getWidth(), to.getHeight()));
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(e);
    }

    /** wheel 1: the next setting (DIR 1) or the one before (-1), in a ring: every one on the page that can take the
     *  focus now, in order (top down, left to right in a row), then Save, then the first again (from Cancel: as from
     *  Save). Never changes anything. */
    private void step(int dir) {
        ArrayList<View> ring = new ArrayList<View>();
        for (View v : content.getFocusables(View.FOCUS_FORWARD)) if (v.isEnabled() && v.isShown()) ring.add(v);
        ring.add(apply);
        View cur = getCurrentFocus();
        int i = ring.indexOf(cur == cancel ? apply : cur);
        int n = ring.size();
        int to = i < 0 ? (dir > 0 ? 0 : n - 1) : ((i + dir) % n + n) % n;
        View v = ring.get(to);
        if (v.requestFocus() && v != apply) v.requestRectangleOnScreen(new android.graphics.Rect(0, 0, v.getWidth(), v.getHeight()));
    }

    /** wheel 2 on view V: a slider a step (as left and right do, but at its end it stays: never on to another
     *  setting), a drop-down list the next or previous item (without opening it); anything else: nothing */
    private void change(View v, int dir) {
        if (v == null || !v.isEnabled()) return;
        if (v instanceof SeekBar) {
            Navigation.nudge(v, dir);
            return;
        }
        for (Picker p : pickers)
            if (p.button == v) {
                int i = p.sel + dir;
                if (i < 0 || i >= p.items.size()) return;
                p.set(p.items, i);
                if (p.changed != null) p.changed.run();
                return;
            }
    }

    /** the last view in v (depth first, from the end) that can take the focus now, or null */
    private static View lastFocusable(View v) {
        if (v == null || v.getVisibility() != View.VISIBLE || !v.isEnabled()) return null;
        if (v instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) v;
            for (int i = g.getChildCount() - 1; i >= 0; i--) {
                View f = lastFocusable(g.getChildAt(i));
                if (f != null) return f;
            }
        }
        return v.isFocusable() ? v : null;
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        // MENU: back to the main screen, nothing written (the half-press leaves the app, also nothing written)
        return Navigation.onKeyDown(this, keyCode, event, new Runnable() {
            public void run() { finish(); }
        }) || super.onKeyDown(keyCode, event);
    }
}
