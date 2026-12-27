package nl.peetz0r.a7hacks;

import android.app.Activity;
import android.app.Dialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.view.KeyEvent;
import android.view.View;

/**
 * The camera's keys, the same on every screen: MENU goes back one step (a dialog or drop-down list closes, the
 * settings go back to the main screen, the main screen leaves the app), the shutter half-press goes straight to
 * shooting (giveHalfPressToCamera; should it reach us anyway, it closes a dialog, and leaves the app if the camera
 * hasn't taken over: leaveSoon). Leaving is done the
 * way the camera's own apps do it.
 */
public class Navigation {
    static boolean isMenu(int keyCode) {
        return keyCode == KeyEvent.KEYCODE_MENU;
    }

    /** The camera's control wheels and C1 button: Android has no key codes for them (Sony's Generic.kl), so they come
     *  as key 0 with these scan codes (ScalarInput's ISV_DIAL_1/2/3, ISV_KEY_CUSTOM1; seen with getevent 2026-12-16).
     *  Each click of a wheel is a down and an up. */
    static final int WHEEL1_CW = 525, WHEEL1_CCW = 526, WHEEL2_CW = 528, WHEEL2_CCW = 529, WHEEL3_CW = 635,
        WHEEL3_CCW = 634, C1 = 622, C3 = 588;      // C3: ISV_KEY_CUSTOM (getevent 2026-12-27; not _CUSTOM3)

    /** which wheel a scan code is (1, 2, 3), and which way: +1 clockwise, -1 the other; 0 for any other key */
    static int wheel(int scan) {
        switch (scan) {
            case WHEEL1_CW: return 1;
            case WHEEL1_CCW: return -1;
            case WHEEL2_CW: return 2;
            case WHEEL2_CCW: return -2;
            case WHEEL3_CW: return 3;
            case WHEEL3_CCW: return -3;
            default: return 0;
        }
    }

    /** the shutter half-press: the camera reports it as key 0 with scan code 517 */
    static boolean isHalfPress(int keyCode, KeyEvent event) {
        return event.getScanCode() == 517 || keyCode == KeyEvent.KEYCODE_FOCUS;
    }

    /** Close the app, every screen of it, and show the camera's application menu (the Android home screen). */
    public static void toMenu(Activity a) {
        a.finishAffinity();             // Android 4.1 (API 16), which the camera has
        a.startActivity(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).setFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    /**
     * The shutter half-press to the camera itself, so it goes straight to shooting, as it does in the camera's app
     * list. Sony's DAConnectionManagerService keeps a list of the keys Android gets; the others go to the camera.
     * The app list (Sony's launcher) leaves the shutter out of it, but when it starts an app it sends the list again
     * with KEY_S1_1, KEY_S1_2 and KEY_S2 in (Sony's own apps draw the whole camera UI themselves). This sends the
     * same list as the launcher, under its names as it does, without the half-press; the full press stays ours.
     * Found in the launcher's log (DAConnectionManagerService-JNI "pkey"), ScalarAUtilities.notifyAppInfo.
     */
    static void giveHalfPressToCamera(Activity a) {
        Intent i = new Intent("com.android.server.DAConnectionManagerService.AppInfoReceive");
        i.putExtra("large_category", "");
        i.putExtra("small_category", "");
        i.putExtra("package_name", "com.sony.scalar.dlsys.scalaralauncher");
        i.putExtra("class_name", "com.sony.scalar.dlsys.scalaralauncher.ScalarALauncher");
        i.putExtra("pkey", new String[] {"KEY_LANC", "KEY_EVF", "KEY_MENU", "KEY_AFMF", "KEY_FN", "KEY_SK1", "KEY_SK2",
            "KEY_S2"});
        a.sendBroadcast(i);
    }

    /** For an activity's onKeyDown: the half-press leaves the app (leaveSoon), MENU does back. True when the key was
     *  one of them. */
    static boolean onKeyDown(Activity a, int keyCode, KeyEvent event, Runnable back) {
        if (isHalfPress(keyCode, event)) {
            if (event.getRepeatCount() == 0) leaveSoon(a);
            return true;
        }
        if (isMenu(keyCode)) {
            back.run();
            return true;
        }
        return false;
    }

    /** A dialog: MENU closes it, the half-press closes it and leaves the app (leaveSoon). Done when the key comes up, so that
     *  its release doesn't go to the screen below. */
    static void keys(final Activity a, final Dialog d) {
        d.setOnKeyListener(new DialogInterface.OnKeyListener() {
            public boolean onKey(DialogInterface di, int keyCode, KeyEvent event) {
                return closeOn(a, keyCode, event, new Runnable() { public void run() { d.dismiss(); } });
            }
        });
    }

    /** The same, with FIRST in front: the keys it takes (true) go no further */
    static void keys(final Activity a, final Dialog d, final DialogInterface.OnKeyListener first) {
        d.setOnKeyListener(new DialogInterface.OnKeyListener() {
            public boolean onKey(DialogInterface di, int keyCode, KeyEvent event) {
                return first.onKey(di, keyCode, event)
                    || closeOn(a, keyCode, event, new Runnable() { public void run() { d.dismiss(); } });
            }
        });
    }

    /** wheel 2 on a slider: a step (DIR 1 up, -1 down), as right and left do, but at its end it stays (never on to
     *  another view) */
    static void nudge(View slider, int dir) {
        int k = dir > 0 ? KeyEvent.KEYCODE_DPAD_RIGHT : KeyEvent.KEYCODE_DPAD_LEFT;
        slider.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_DOWN, k));
        slider.dispatchKeyEvent(new KeyEvent(KeyEvent.ACTION_UP, k));
    }

    /** The same for a view that has the keys of something else that closes (a drop-down list): close runs on MENU and
     *  the half-press, which then leaves the app too. */
    static View.OnKeyListener keys(final Activity a, final Runnable close) {
        return new View.OnKeyListener() {
            public boolean onKey(View v, int keyCode, KeyEvent event) {
                return closeOn(a, keyCode, event, close);
            }
        };
    }

    private static boolean closeOn(Activity a, int keyCode, KeyEvent event, Runnable close) {
        boolean half = isHalfPress(keyCode, event);
        if (!half && !isMenu(keyCode)) return false;
        if (event.getAction() == KeyEvent.ACTION_UP) {
            close.run();
            if (half) leaveSoon(a);
        }
        return true;
    }

    /** The half-press reached us: the camera normally takes it itself (giveHalfPressToCamera), and then Sony's launcher
     *  closes us. So we only leave for the app list (toMenu) if we are still in front a second later (our window has
     *  the focus): leaving at once while the camera took over too left Sony's launcher on top of its black one,
     *  ignoring every key, the screen black (2026-12-18, a half-press with the peaking colour picker open). */
    static void leaveSoon(final Activity a) {
        final View w = a.getWindow().getDecorView();
        w.postDelayed(new Runnable() {
            public void run() { if (w.hasWindowFocus() && !a.isFinishing()) toMenu(a); }
        }, 1000);
    }
}
