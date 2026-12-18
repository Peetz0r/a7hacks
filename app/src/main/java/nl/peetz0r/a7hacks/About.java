package nl.peetz0r.a7hacks;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Paint;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewTreeObserver;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.InputStreamReader;
import java.text.ParseException;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** The info dialog: when the app and the helper were built (stored in UTC, shown in the camera's local time, the
 *  zone AppLog.setZone took from the camera's clock), the tzdata the summer time switch uses, the versions of
 *  the SSH service's Dropbear, sftp-server and BusyBox, and where the project lives. */
final class About {
    private static final int LINK = 0xFF33B5E5;     // Holo blue (android.R.color.holo_blue_light), as a link
    private static final Pattern VERSION = Pattern.compile("built (\\d{4}-\\d\\d-\\d\\d \\d\\d:\\d\\d:\\d\\d) UTC");
    private static final String PATTERN = "yyyy-MM-dd HH:mm:ss";
    private static final String SHOWN = "yyyy-MM-dd HH:mm";      // as shown: no seconds (room in the dialog)
    private static final int MODULE = 3;            // px per QR module
    private static final int QUIET = 2;             // white modules around it
    private static final int TZ_POLL = 500;         // ms, see show()
    private static volatile String helperBuilt;     // UTC, once found ("unknown" if not)

    private About() {}

    static void show(final Activity a) {
        TableLayout table = new TableLayout(a);
        row(table, "App", local(BuildConfig.BUILT));
        final TextView helper = row(table, "Helper", helperBuilt != null ? local(helperBuilt) : "...");
        if (helperBuilt == null) {
            final File lib = new File(a.getApplicationInfo().nativeLibraryDir, "liba7hacks.so");
            new Thread() {
                public void run() {
                    helperBuilt = version(lib);
                    // runOnUiThread, not helper.post: before the dialog is attached, Android 4.1's View.post queues
                    // on the calling thread (this one, which never runs it), and --version is that fast
                    a.runOnUiThread(new Runnable() {
                        public void run() { helper.setText(local(helperBuilt)); }
                    });
                }
            }.start();
        }

        String tz = SummerTime.inUse;      // the summer time switch's tzdata, once read (null: not yet, see below)
        final TextView tzRow = row(table, "tzdata", tz != null ? tz : "...");
        // the SSH service's parts: their versions as built (app/build.gradle reads them from the submodules)
        row(table, "Dropbear", BuildConfig.DROPBEAR);
        row(table, "sftp-server", "OpenSSH " + BuildConfig.OPENSSH);    // only that one program of OpenSSH's
        row(table, "BusyBox", BuildConfig.BUSYBOX);

        TextView link = new TextView(a);    // not clickable (no browser on the camera), but it looks like a link
        link.setText("peetz0r.nl/a7hacks");
        link.setTextSize(15);
        link.setTextColor(LINK);
        link.setPaintFlags(link.getPaintFlags() | Paint.UNDERLINE_TEXT_FLAG);
        Fonts.comic(link, false);
        link.setSingleLine(true);

        // our own OK, not the dialog's: on the camera that one comes out lower than its background image (a
        // nine-patch) needs, which then gets drawn with its edges through the middle. Like the restart button
        // was: its own height and vertical padding, wider at the sides.
        Button ok = new Button(a);
        ok.setText("OK");
        ok.setTextSize(16.5f);
        Fonts.comic(ok, false);
        ok.setPadding(42, ok.getPaddingTop(), 42, ok.getPaddingBottom());
        // drawn into a layer of its own first: Holo's focused background is translucent, and drawn straight onto
        // the dialog, Skia blends its stretched centre one unit darker than its edges, which the camera's display
        // (4 bits per colour) shows as a darker rectangle around the text. Onto an empty layer, then blended as a
        // whole, it comes out even.
        ok.setLayerType(View.LAYER_TYPE_SOFTWARE, null);

        // two columns: the times and versions at the left; the QR code, the link and OK under each other at the
        // right (one row each for the link and OK under the table pushed OK off the bottom of the camera's screen)
        LinearLayout right = new LinearLayout(a);
        right.setOrientation(LinearLayout.VERTICAL);
        right.setGravity(Gravity.CENTER_HORIZONTAL);
        right.addView(qr(a));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = 8;
        right.addView(link, lp);
        LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT);
        op.topMargin = 16;
        right.addView(ok, op);

        LinearLayout box = new LinearLayout(a);
        box.setGravity(Gravity.CENTER_VERTICAL);
        box.setPadding(20, 16, 20, 16);
        box.addView(table);
        LinearLayout.LayoutParams rp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT);
        rp.leftMargin = 24;         // the gap between the columns: small, so that the link fits at the full screen width
        box.addView(right, rp);

        final AlertDialog d = new AlertDialog.Builder(a)
            .setIcon(R.drawable.ic_launcher)
            .setTitle(Fonts.styled(a, a.getString(R.string.app_name)))
            .setView(box)
            .create();
        ok.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { d.dismiss(); }
        });
        Navigation.keys(a, d);
        d.show();
        // as wide as its content (at most the screen), not Holo's ~530 px of the camera's 640: the two columns need
        // more with the link on one line. Measured here, as neither a fixed 620 px (cut off the link's last letters)
        // nor WRAP_CONTENT does it: Android 4.x measures a WRAP_CONTENT dialog at a preferred width, then halfway to
        // the screen's, and a single-line TextView never says that's too narrow. After the first layout: what the
        // dialog's frame adds around our box, plus the box's own width, unconstrained.
        final View decor = d.getWindow().getDecorView();
        final LinearLayout content = box;
        decor.getViewTreeObserver().addOnGlobalLayoutListener(new ViewTreeObserver.OnGlobalLayoutListener() {
            public void onGlobalLayout() {
                if (content.getWidth() == 0) return;            // not laid out yet
                decor.getViewTreeObserver().removeGlobalOnLayoutListener(this);
                content.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED);
                int frame = decor.getWidth() - content.getWidth();
                int want = Math.min(content.getMeasuredWidth() + frame, a.getResources().getDisplayMetrics().widthPixels);
                if (want != decor.getWidth())
                    d.getWindow().setLayout(want, WindowManager.LayoutParams.WRAP_CONTENT);
            }
        });
        ok.requestFocus();

        // the tzdata not read yet: the summer time worker (StartService) reads it on its own schedule, so look
        // again every TZ_POLL ms while the dialog is open, until it's there
        if (tz == null) {
            final Handler h = new Handler(Looper.getMainLooper());
            h.postDelayed(new Runnable() {
                public void run() {
                    if (!d.isShowing()) return;
                    String now = SummerTime.inUse;
                    if (now != null) tzRow.setText(now);
                    else h.postDelayed(this, TZ_POLL);
                }
            }, TZ_POLL);
        }
    }

    /** the link as a QR code: res/drawable-nodpi/qr.png has one pixel per module (made with
     *  zint -b QRCODE --scale=0.5 --border=0 -d 'https://peetz0r.nl/a7hacks'), enlarged here without filtering
     *  (sharp edges), on white with a quiet zone */
    private static View qr(Activity a) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inScaled = false;
        Bitmap b = BitmapFactory.decodeResource(a.getResources(), R.drawable.qr, o);
        ImageView v = new ImageView(a);
        v.setImageBitmap(Bitmap.createScaledBitmap(b, b.getWidth() * MODULE, b.getHeight() * MODULE, false));
        v.setBackgroundColor(0xFFFFFFFF);
        v.setPadding(QUIET * MODULE, QUIET * MODULE, QUIET * MODULE, QUIET * MODULE);
        // exactly the code and its quiet zone: in the right column it was otherwise stretched to the column's width,
        // and the white background with it
        int quiet = 2 * QUIET * MODULE;
        v.setLayoutParams(new LinearLayout.LayoutParams(b.getWidth() * MODULE + quiet, b.getHeight() * MODULE + quiet));
        return v;
    }

    private static TextView row(TableLayout table, String label, String value) {
        TableRow r = new TableRow(table.getContext());
        TextView l = new TextView(table.getContext()), v = new TextView(table.getContext());
        l.setTextSize(15);
        v.setTextSize(15);
        Fonts.comic(l, false);
        Fonts.comic(v, false);
        l.setText(label);
        v.setText(value);
        v.setPadding(24, 0, 0, 0);
        r.addView(l);
        r.addView(v);
        table.addView(r);
        return v;
    }

    /** a time in UTC ("yyyy-MM-dd HH:mm:ss") in local time, without the seconds; anything else as it is */
    static String local(String utc) {
        SimpleDateFormat in = new SimpleDateFormat(PATTERN, Locale.US);
        in.setTimeZone(TimeZone.getTimeZone("UTC"));
        in.setLenient(false);
        try {
            Date t = in.parse(utc);
            SimpleDateFormat out = new SimpleDateFormat(SHOWN, Locale.US);
            out.setTimeZone(TimeZone.getDefault());
            return out.format(t);
        } catch (ParseException e) {
            return utc;
        }
    }

    /** the helper's build time (UTC), from its own --version (it needs no root for that), or why not */
    static String version(File lib) {
        try {
            final Process p = Runtime.getRuntime().exec(new String[] {lib.getPath(), "--version"});
            Thread watchdog = new Thread() {     // it answers at once; never wait on it for long
                public void run() {
                    try { Thread.sleep(5000); p.destroy(); } catch (InterruptedException e) { /* done in time */ }
                }
            };
            watchdog.start();
            try {
                BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), "US-ASCII"));
                String line = r.readLine();
                Matcher m = VERSION.matcher(line != null ? line : "");
                return m.find() ? m.group(1) : "unknown (" + (line != null ? line.trim() : "no answer") + ")";
            } finally {
                watchdog.interrupt();
                p.destroy();
            }
        } catch (Exception e) {
            return "unknown (" + e.getMessage() + ")";
        }
    }
}
