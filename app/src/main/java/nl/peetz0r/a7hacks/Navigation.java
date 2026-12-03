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
 * shooting (giveHalfPressToCamera; should it reach us anyway, it leaves the app from anywhere). Leaving is done the
 * way the camera's own apps do it.
 */
public class Navigation {
    static boolean isMenu(int keyCode) {
        return keyCode == KeyEvent.KEYCODE_MENU;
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

    /** For an activity's onKeyDown: the half-press leaves the app, MENU does back. True when the key was one of them. */
    static boolean onKeyDown(Activity a, int keyCode, KeyEvent event, Runnable back) {
        if (isHalfPress(keyCode, event)) {
            toMenu(a);
            return true;
        }
        if (isMenu(keyCode)) {
            back.run();
            return true;
        }
        return false;
    }

    /** A dialog: MENU closes it, the half-press closes it and leaves the app. Done when the key comes up, so that
     *  its release doesn't go to the screen below. */
    static void keys(final Activity a, final Dialog d) {
        d.setOnKeyListener(new DialogInterface.OnKeyListener() {
            public boolean onKey(DialogInterface di, int keyCode, KeyEvent event) {
                return closeOn(a, keyCode, event, new Runnable() { public void run() { d.dismiss(); } });
            }
        });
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
            if (half) toMenu(a);
        }
        return true;
    }
}
