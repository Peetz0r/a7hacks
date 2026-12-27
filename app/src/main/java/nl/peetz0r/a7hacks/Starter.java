package nl.peetz0r.a7hacks;

import android.content.Context;
import android.os.Environment;
import android.os.SystemClock;

import com.github.ma1co.openmemories.tweak.NativeException;
import com.github.ma1co.openmemories.tweak.Shell;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.util.Random;

public class Starter {
    // The camera's SteadyShot focal length (mm, u16 little endian) lives in the Backup store under this id.
    // Android apps can't read it, so a tiny root loop samples it into a file once a second.
    // The file goes on /dev, which is RAM (the Android side has no /tmp, and its /data is flash).
    // Root sees it as /android/dev/a7hacks.ss, the app (inside the Android chroot) as /dev/a7hacks.ss.
    // A pid file (.p) keeps a second loop from being started. The whole command must stay under 255
    // characters (limit of the root exec call), hence the cd and the short relative names.
    static final File SAMPLE_FILE = new File("/dev/a7hacks.ss");
    static final String SAMPLER =
        "cd /android/dev;read p<a7hacks.ss.p;if [ -n \"$p\" ]&&[ -d /proc/$p ];then :;else " +
        "(while :;do /usr/bin/bk.elf r 10713ca>a7hacks.ss.t 2>&1;mv a7hacks.ss.t a7hacks.ss;sleep 1;done)" +
        ">/dev/null 2>&1 &echo $!>a7hacks.ss.p;fi";
    static final int MAX_COMMAND = 255;

    public static void startSampler() throws NativeException {
        if (SAMPLER.length() > MAX_COMMAND)
            throw new NativeException("command too long");
        Shell.exec(SAMPLER);
    }

    /** Stops the sampler loop and clears its files (the supervisor starts a new one). */
    public static void stopSampler() throws NativeException {
        Shell.exec("cd /android/dev;read p<a7hacks.ss.p;[ -n \"$p\" ]&&kill $p;rm -f a7hacks.ss a7hacks.ss.t a7hacks.ss.p");
    }

    /** Starts "tool option" as a root loop in the background, unless the one in the pid file
     *  /android/dev/a7hacks.KIND.p still runs. One that runs from a helper an update has replaced (its program
     *  "(deleted)") is stopped first and started anew from the new one: the camera's app storage is vfat, which
     *  frees a deleted file's space only when the last process using it ends, and the camera never ends them (it
     *  boots from a snapshot), so each update that left the old loops running lost 4.4 MB for good (until a
     *  dosfsck). A loop still busy writing holds off its stop a moment: then the next try (30 s on) starts it. */
    private static void startLoop(String tool, String option, String kind) throws NativeException {
        String cmd = "cd /android/dev;read p<a7hacks." + kind + ".p;ls -l /proc/$p/exe|grep -q eted&&kill $p&&sleep 1;"
            + "[ -e /proc/$p/exe ]||{ " + tool + " " + option + " >/dev/null 2>&1 &echo $!>a7hacks." + kind + ".p;}";
        if (cmd.length() > MAX_COMMAND) throw new NativeException("command too long");
        Shell.exec(cmd);
    }

    /** Stops the root loop in the pid file /android/dev/a7hacks.KIND.p (its changes stay in place), and takes its
     *  status away: the next one's comes from the loop started next, not the one stopped. */
    private static void stopLoop(String kind) throws NativeException {
        Shell.exec("cd /android/dev;read p<a7hacks." + kind + ".p;[ -n \"$p\" ]&&kill $p;rm -f a7hacks." + kind + ".p a7hacks." + kind);
    }

    /** Stops the root loop KIND and runs "tool option" once, which puts the camera's own back (and waits for it). */
    private static void restoreLoop(String tool, String option, String kind) throws NativeException {
        String cmd = "cd /android/dev;read p<a7hacks." + kind + ".p;[ -n \"$p\" ]&&kill $p;rm -f a7hacks." + kind + ".p a7hacks." + kind + ";"
            + tool + " " + option + " >/dev/null 2>&1";
        if (cmd.length() > MAX_COMMAND) throw new NativeException("command too long");
        Shell.exec(cmd);
    }

    /**
     * The switches (A7HACKS.INI [config], see Switches): the names of the ones on, for the helper's loops, in
     * /dev/a7hacks.on (RAM). Each loop reads it when it starts; no file: everything on.
     */
    static void writeSwitches(String words) throws NativeException {
        String cmd = "cd /android/dev;echo " + words + " >a7hacks.on.t;mv a7hacks.on.t a7hacks.on";
        if (cmd.length() > MAX_COMMAND) throw new NativeException("command too long");
        Shell.exec(cmd);
    }

    /** No switches file: a loop started now does the defaults (all but font and accentcolor, until A7HACKS.INI is
     *  read and says otherwise). */
    static void clearSwitches() throws NativeException {
        Shell.exec("rm -f /android/dev/a7hacks.on");
    }

    /**
     * Exposure focal length: "liba7hacks.so --exposure-patcher" runs as a root loop next to the sampler. While no
     * electronic lens is attached it makes the camera's ISO AUTO minimum shutter speed use the SteadyShot focal
     * length (otherwise it falls back to 1/60), and it undoes that as soon as one is attached. Status in
     * /dev/a7hacks.ex.
     */
    static final File EXPOSURE_STATUS = new File("/dev/a7hacks.ex");

    static void startExposure(String tool) throws NativeException {
        startLoop(tool, "--exposure-patcher", "ex");
    }

    /** Stops the exposure loop (its change stays in place until a new loop or a reboot takes over). */
    static void stopExposure() throws NativeException {
        stopLoop("ex");
    }

    /** Stops the exposure loop and puts the camera's own call back (manuallens off). */
    static void exposureOff(String tool) throws NativeException {
        restoreLoop(tool, "--exposure-restore", "ex");
    }

    /** The exposure loop's last status line, or null. */
    static String exposureStatus() {
        return readLine(EXPOSURE_STATUS);
    }

    /**
     * Menu label: "liba7hacks.so --label-patcher" runs as a root loop too. It renames the English menu item
     * "SteadyS. Focal Len." to "Manual Focal Length" in the camera UI's memory (same length; a reboot puts the
     * original back). Status in /dev/a7hacks.ui: "on N" | "waiting MB" | "noui" | "error ...".
     */
    static final File LABEL_STATUS = new File("/dev/a7hacks.ui");

    static void startLabel(String tool) throws NativeException {
        startLoop(tool, "--label-patcher", "ui");
    }

    /** Stops the label loop (the rename stays; the supervisor starts a new loop, which finds it in place). */
    static void stopLabel() throws NativeException {
        stopLoop("ui");
    }

    /** The label loop's last status line, or null. */
    static String labelStatus() {
        return readLine(LABEL_STATUS);
    }

    /**
     * Our own things on Sony's OSD (A7HACKS.INI osd): "liba7hacks.so --osd-loop", a root loop while osd is on; for
     * now a clock. A stop (SIGTERM) makes it put Sony's pixels back first. Status in /dev/a7hacks.od:
     * "on LCD|EVF|menu|none" (where the clock is) | "off" | "error ...".
     */
    static final File OSD_STATUS = new File("/dev/a7hacks.od");

    static void startOsd(String tool) throws NativeException {
        startLoop(tool, "--osd-loop", "od");
    }

    static void stopOsd() throws NativeException {
        stopLoop("od");
    }

    /** The OSD loop's last status line, or null. */
    static String osdStatus() {
        return readLine(OSD_STATUS);
    }

    /**
     * UI font: "liba7hacks.so --font-patcher" runs as a root loop as well. It writes Comic Relief outlines over
     * the Univers ones in the camera's cached copy of its UI font file (same layout, nothing written to flash)
     * and keeps them there, and marks the characters the UI had already drawn (and kept) as stale, so they get
     * drawn again. It does the same for the lettering inside the icons (Sony_DI_Icons.ttf) and in the camera's
     * pictures (the image_*.uxc files: focal lengths, page numbers, AWB, ISO, ...), and in Android's own font (the
     * launcher, its menus and other apps; the launcher and the keyboard are restarted to show it), and turns the orange accent
     * colour green (the pictures and color_cmn.uxc), and the smaller patches (24 hour time, F--, DISP Level, the
     * peaking colour): each as the switches say (writeSwitches). The labels the camera had already drawn and kept as pictures (menu items, page numbers, icons) are taken out
     * of its store, so they get drawn again in the new font when next shown. "--font-restore" puts the camera's
     * own back. Status in /dev/a7hacks.ft:
     * "on N [cM | nocache] [tK | nolabels] [pP | nopics] [aA] [noicons] [noandroid] [xX]" | "off [pics]" |
     * "partial N/M" | "off" | "badfile" | "error ...".
     */
    static final File FONT_STATUS = new File("/dev/a7hacks.ft");

    static void startFont(String tool) throws NativeException {
        startLoop(tool, "--font-patcher", "ft");
    }

    /** Replaces the font loop with a new one (a restart, new switches): the old one stopped and the new one started as
     *  soon as it has ended (at most 3 s; still there then: the next try, 30 s on, as startLoop), all in one command,
     *  not stopped here and started on the service's next round: while no font loop runs, nothing holds our pages,
     *  and the kernel may drop some and read Sony's back from flash next to others still ours (the new loop puts such
     *  half patched ranges right, font.c fhalf, but better they don't come about). Kept short for MAX_COMMAND (an
     *  earlier, longer one never ran at all: "command too long", 2026-12-18): the old status goes first, on its own;
     *  no pid (no file) fails at the kill; the wait is 10 rounds of 0.3 s. */
    static void replaceFont(String tool) throws NativeException {
        String cmd = "cd /android/dev;read p<a7hacks.ft.p;e=/proc/$p/exe;"
            + "kill $p&&for i in 1 2 3 4 5 6 7 8 9 0;do [ -e $e ]&&usleep 300000;done;"
            + "[ -e $e ]||{ " + tool + " --font-patcher >/dev/null 2>&1 &echo $!>a7hacks.ft.p;}";
        if (cmd.length() > MAX_COMMAND) throw new NativeException("command too long");
        Shell.exec("rm -f /android/dev/a7hacks.ft");
        Shell.exec(cmd);
    }

    /**
     * SSH/SFTP: "liba7ssh.so --run" (native/ssh/a7ssh/) runs as a root loop of its own while A7HACKS.INI's [ssh]
     * says enabled = on; it reads that section itself and brings Wi-Fi and the server up while airplane mode is off.
     * Stopping it takes Wi-Fi down (a few seconds); stopSsh waits for that, so a new loop never meets an old one's
     * drivers. Status in /dev/a7hacks.sh: "up IPV4 [IPV6]" | "connecting" | "waiting airplane" | "waiting sony" |
     * "nokeys" | "off" | "error ...".
     */
    static final File SSH_STATUS = new File("/dev/a7hacks.sh");

    static void startSsh(String tool) throws NativeException {
        startLoop(tool, "--run", "sh");
    }

    static void stopSsh() throws NativeException {
        Shell.exec("cd /android/dev;read p<a7hacks.sh.p;[ -n \"$p\" ]&&kill $p&&{ i=0;while [ -d /proc/$p ]&&[ $i -lt 20 ];do sleep 1;i=$((i+1));done;};rm -f a7hacks.sh.p");
    }

    static String sshStatus() {
        return readLine(SSH_STATUS);
    }

    /**
     * Charging while on (A7HACKS.INI [charge_while_on], ChargeWhileOn): "liba7hacks.so --charge-loop", a root loop while
     * enabled is on. It keeps the camera UI from opening its USB screens for a cable, tells the UI itself when a
     * computer answers (USB mode as usual), and sets the charger's current for each. A stop (SIGTERM) puts Sony's
     * behaviour back. Status in /dev/a7hacks.cw: "on idle" | "on probing" | "on computer MA" | "on charger MA" |
     * "on wait" | "off" | "error ...".
     */
    static final File CHARGE_STATUS = new File("/dev/a7hacks.cw");

    static void startCharge(String tool) throws NativeException {
        startLoop(tool, "--charge-loop", "cw");
    }

    static void stopCharge() throws NativeException {
        stopLoop("cw");
    }

    static String chargeStatus() {
        return readLine(CHARGE_STATUS);
    }

    /**
     * The hardware monitor screen (HwMonitor): "liba7hacks.so --hw-loop", a root loop while the screen is open. Once a
     * second it writes the screen's rows to /dev/a7hacks.hw, one per line, "LABEL<tab>VALUE<tab>HELP", an empty line
     * for a gap (native/helper/monitor.c, which also has the same screen for a terminal: liba7hwmonitor.so). It ends by
     * itself after 10 minutes; the screen starts it again while it is open.
     */
    static final File HW_STATUS = new File("/dev/a7hacks.hw");

    static void startHwLoop(String tool) throws NativeException {
        startLoop(tool, "--hw-loop", "hw");
    }

    static void stopHwLoop() throws NativeException {
        stopLoop("hw");
    }

    /** The font loop's last status line, or null. */
    static String fontStatus() {
        return readLine(FONT_STATUS);
    }

    /**
     * File system: "liba7hacks.so --fs-patcher" runs as a root loop of its own, started before A7HACKS.INI is read:
     * the SD card's file names are found in any case (so a7hacks.ini, as a PC may save it, is found), long file
     * names work, and files on an exFAT card get the camera's offset from UTC in their times. Its status, in
     * /dev/a7hacks.fs after each pass: "on l z+60 n" (names in any case; offset +60 minutes; long names), with
     * "lerrN" / "zerrN" / "znone" / "nerrN" for what isn't in.
     */
    static final File FS_STATUS = new File("/dev/a7hacks.fs");

    static void startFs(String tool) throws NativeException {
        startLoop(tool, "--fs-patcher", "fs");
    }

    /** Stops the file system loop, leaving its changes in place (a new one finds them done and carries on). */
    static void stopFs() throws NativeException {
        stopLoop("fs");
    }

    /** Stops the file system loop and puts the camera's own back (filesystem off). */
    static void fsOff(String tool) throws NativeException {
        restoreLoop(tool, "--fs-restore", "fs");
    }

    /** The file system loop's last status line, or null (its first pass isn't done yet). */
    static String fsStatus() {
        return readLine(FS_STATUS);
    }

    /** What the card's file times count from as we see them, in minutes east of UTC: the file system loop's "z+60"; without
     *  its patch 0 (Sony's card layer takes them for UTC). */
    static int cardOffset() {
        String s = fsStatus();
        java.util.regex.Matcher m = java.util.regex.Pattern.compile(" z([+-])(\\d+)( |$)").matcher(s != null ? s : "");
        return !m.find() ? 0 : Integer.parseInt(m.group(2)) * (m.group(1).equals("-") ? -1 : 1);
    }

    /** The camera finds the SD card's file names in any case (the file system loop's "l"). */
    static boolean caseBlind() {
        String s = fsStatus();
        return s != null && (" " + s + " ").contains(" l ");
    }

    /**
     * The clock: "liba7hacks.so --set-clock" sets Linux's clock (which the boot snapshot leaves at 1970) from the
     * camera's own date and time (its udate driver), RAM only. It runs once and answers in /dev/a7hacks.ck:
     * "clock set Y-M-D h:m:s +OFF (alarm|tod)" | "clock same +OFF" | "clock unset" | "clock error ...",
     * OFF being the camera's time zone plus summer time, in minutes east of UTC.
     */
    static final File CLOCK_STATUS = new File("/dev/a7hacks.ck");

    static void setClock(String tool) throws NativeException {
        String cmd = "cd /android/dev;" + tool + " --set-clock >/dev/null 2>&1 &";
        if (cmd.length() > MAX_COMMAND) throw new NativeException("command too long");
        Shell.exec(cmd);
    }

    /** The clock's last answer, or null. */
    static String clockStatus() {
        return readLine(CLOCK_STATUS);
    }

    static String readLine(File file) {
        try {
            FileInputStream in = new FileInputStream(file);
            try {
                byte[] b = new byte[100];
                int n = in.read(b);
                return n > 0 ? new String(b, 0, n, "UTF-8").trim() : null;
            } finally {
                in.close();
            }
        } catch (IOException e) {
            return null;
        }
    }

    /** Root of the SD card as the Android side sees it, or null while no card with a DCIM folder is there. */
    public static File sdRoot() {
        File[] candidates = {
            new File("/storage/sdcard0"), new File("/mnt/sdcard"), Environment.getExternalStorageDirectory()
        };
        for (File c : candidates)
            if (c != null && new File(c, "DCIM").isDirectory()) return c;
        return null;
    }

    /** The settings file: A7HACKS.INI in the root of the SD card. The camera's SD card layer (FuFsys) only finds 8.3
     *  names, and on its own only those stored in capitals; with the file system loop's patch (caseBlind(), in before
     *  A7HACKS.INI is read) a7hacks.ini or A7hacks.ini as a PC may save it is found too. */
    static File[] configFiles(File sd) {
        return new File[] {new File(sd, "A7HACKS.INI")};
    }

    /** The settings file's name as it is on the card (any case: listing a directory works without the file system
     *  loop's patch, only opening needs it), or null if there is none. */
    static String configName(File sd) {
        String[] names = sd.list();
        if (names != null) for (String n : names) if (n.equalsIgnoreCase("A7HACKS.INI")) return n;
        return null;
    }

    /**
     * Runs liba7hacks.so --lens-write / --lens-read (shipped as the app's "native library", so Android installs
     * it executable) as root. It answers in /android/dev/a7hacks.st (RAM), tagged with a request number.
     */
    static final class Tool implements LensWriter.Tool {
        private static final File STATUS = new File("/dev/a7hacks.st");     // /android/dev/a7hacks.st for root
        private static final int NUMBERS = 51;     // room for "--lens-write id 1 fnum fden anum aden mnum mden " and spaces
        private final String path;
        private int id = 1 + new Random().nextInt(100000);

        Tool(Context ctx) {
            path = "/android" + ctx.getApplicationInfo().nativeLibraryDir + "/liba7hacks.so";
        }

        String path() { return path; }

        /** the SSH service's loop, next to the helper */
        String sshPath() { return path.substring(0, path.lastIndexOf('/') + 1) + "liba7ssh.so"; }

        public int nameBudget() {
            return Math.max(0, (MAX_COMMAND - path.length() - NUMBERS) / 2);
        }

        public String run(String args) throws Exception {
            int req = id++;
            String cmd = path + " --lens-write " + req + " " + args;
            if (cmd.length() > MAX_COMMAND) throw new Exception("command too long");
            Shell.exec(cmd);
            String tag = req + " ";
            long until = SystemClock.elapsedRealtime() + 3000;
            while (true) {
                String s = readStatus();
                if (s != null && s.startsWith(tag)) return s.substring(tag.length()).trim();
                if (SystemClock.elapsedRealtime() > until) return "error no answer from " + path;
                Thread.sleep(50);
            }
        }

        private static String readStatus() {
            try {
                FileInputStream in = new FileInputStream(STATUS);
                try {
                    byte[] b = new byte[600];
                    int n = in.read(b);
                    return n > 0 ? new String(b, 0, n, "UTF-8") : null;
                } finally {
                    in.close();
                }
            } catch (IOException e) {
                return null;
            }
        }
    }
}
