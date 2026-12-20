package nl.peetz0r.a7hacks;

import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.SystemClock;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Arrays;
import java.util.TreeMap;

public class StartService extends Service {
    static final String TAG = "A7hacks";
    static final String LOGFILE = "a7hacks.log";

    static long lastStart = 0;
    static Thread supervisor = null;
    /** The auto power-off mode for Sony (APO/NO while SSH sessions are open, then APO/SPECIAL; the SSH loop's). */
    static final File APO_FILE = new File("/dev/a7hacks-apo");
    static volatile long lastSamplerTry = 0;
    static volatile long lastExposureTry = 0;
    static volatile long lastLabelTry = 0;
    static volatile long lastOsdTry = 0;
    static volatile long lastFontTry = 0;
    /** the font loop to be replaced by a new one at once (Starter.replaceFont), not stopped and started later */
    static volatile boolean fontReplace = false;
    static volatile long lastClockTry = 0;
    static volatile long lastFsTry = 0;
    static volatile long lastSummerTry = 0;
    static volatile long lastSshTry = 0;
    /** A7HACKS.INI's [ssh] section (Ssh.section) as read last; null: not read (yet) */
    static volatile String sshSection = null;
    /** the [ssh] section the running SSH loop was started with (null: none started) */
    static String sshRunning = null;
    static volatile long lastChargeTry = 0;
    /** A7HACKS.INI's [charge_while_on] section (ChargeWhileOn.section) as read last; null: not read (yet) */
    static volatile String chargeSection = null;
    /** the [charge_while_on] section the running charge loop was started with (null: none started) */
    static String chargeRunning = null;
    /** From A7HACKS.INI [config]: the switches (see Switches); null until A7HACKS.INI is read. */
    static volatile Switches switches = null;
    /** The switches the helper's loops were last given (kept over a Restart, to see what went off); null: none yet. */
    static Switches applied = null;
    /** From A7HACKS.INI [config] timezone: an IANA time zone name for the summer time switch; null: leave it. */
    static volatile String timezoneWanted = null;
    static volatile boolean restartRequested = false;
    /** Lens profiles from A7HACKS.INI, read once (again after Restart); null until read. */
    static volatile TreeMap<Integer, LensProfiles.Profile> profiles = null;
    /** The lens profiles last read from a file (kept while A7HACKS.INI can't be opened). */
    static volatile TreeMap<Integer, LensProfiles.Profile> lastProfiles = null;

    // Java-side log of service events (start, failures) in the app's private storage, not on the SD card.
    // Readable from the Linux side at /android/data/data/nl.peetz0r.a7hacks/files/a7hacks.log
    @SuppressWarnings("deprecation")
    static synchronized void jlog(Context c, String msg) {
        try {
            FileOutputStream f = c.openFileOutput(LOGFILE, Context.MODE_APPEND | Context.MODE_WORLD_READABLE);
            f.write(((SystemClock.elapsedRealtime() / 1000) + "s " + msg + "\n").getBytes());
            f.close();
        } catch (Throwable t) {
            // nothing else we can do
        }
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(final Intent intent, int flags, int startId) {
        final String event = intent == null ? "null" : String.valueOf(intent.getStringExtra("event"));
        long now = SystemClock.elapsedRealtime();
        synchronized (StartService.class) {
            // manual launches always go through; the burst of PACKAGE_ADDED broadcasts at boot only once
            if (!"manual".equals(event) && lastStart != 0 && now - lastStart < 60000) {
                jlog(this, "event " + event + " (ignored, started recently)");
                return START_NOT_STICKY;
            }
            lastStart = now;
            jlog(this, "event " + event);
            if (supervisor != null && supervisor.isAlive()) return START_NOT_STICKY;
            final Context ctx = getApplicationContext();
            supervisor = new Thread("a7hacks-supervisor") {
                @Override
                public void run() { supervise(ctx); }
            };
            supervisor.setDaemon(true);
            supervisor.start();
        }
        return START_NOT_STICKY;
    }

    /**
     * Settings' Apply: stops the root sampler and all three liba7hacks.so loops (--exposure-patcher, --label-patcher, --font-patcher); the
     * supervisor then starts new ones, reads A7HACKS.INI again (so a changed switch takes effect)
     * and writes the lens info afresh. Call from a background thread (the root exec call may block briefly).
     * (A card put back in does only the A7HACKS.INI and lens info part of this: see supervise().)
     */
    static void restart(Context ctx) {
        jlog(ctx, "restart requested");
        AppLog.add("restart");
        try {
            Starter.stopSampler();
        } catch (Throwable t) {
            jlog(ctx, "stopping the sampler failed: " + t);
        }
        try {
            Starter.stopExposure();
        } catch (Throwable t) {
            jlog(ctx, "stopping the exposure loop failed: " + t);
        }
        try {
            Starter.stopLabel();
        } catch (Throwable t) {
            jlog(ctx, "stopping the label loop failed: " + t);
        }
        fontReplace = true;                 // the font loop: replaced in one go once the switches are written
        try {
            Starter.stopOsd();
        } catch (Throwable t) {
            jlog(ctx, "stopping the OSD loop failed: " + t);
        }
        try {
            Starter.stopFs();
        } catch (Throwable t) {
            jlog(ctx, "stopping the file system loop failed: " + t);
        }
        lastSamplerTry = 0;                 // start new ones right away
        lastExposureTry = 0;
        lastLabelTry = 0;
        lastOsdTry = 0;
        lastFontTry = 0;
        lastClockTry = 0;
        lastFsTry = 0;
        lastSummerTry = 0;
        restartRequested = true;
        synchronized (StartService.class) { lastStart = 0; }
    }

    private static byte[] readAll(File f) throws IOException {
        java.io.InputStream in = new java.io.FileInputStream(f);
        try {
            java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
            return b.toByteArray();
        } finally { in.close(); }
    }

    /** Reads A7HACKS.INI once the SD card is there. Returns false while there is no card. */
    static boolean loadProfiles() {
        File sd = Starter.sdRoot();
        if (sd == null) return false;
        File[] files = Starter.configFiles(sd);
        TreeMap<Integer, LensProfiles.Profile> p = LensProfiles.loadAll(files);
        java.util.Map<String, String> options = LensProfiles.loadOptions(files);
        File used = null;
        for (File f : files) if (f.isFile()) { used = f; break; }
        // Without the file system loop's patch the camera's SD card layer only opens names stored in capitals:
        // a7hacks.ini, as a PC may save it, is listed but can't be opened. Then what was read before stays (the
        // switches, the lenses), if anything was; and say so instead of only "not there".
        String hidden = used == null ? Starter.configName(sd) : null;
        if (hidden != null && switches != null) {
            profiles = lastProfiles != null ? lastProfiles : p;
            AppLog.add(hidden + " is on the SD card in another case, which the camera can't open now (file system: "
                + Starter.fsStatus() + "): keeping what it said before");
            return true;
        }
        try {
            String ini = used != null ? new String(readAll(used), "UTF-8") : null;
            sshSection = ini != null ? Ssh.section(ini) : "";
            chargeSection = ini != null ? ChargeWhileOn.section(ini) : "";
            String bad = ChargeWhileOn.problem(chargeSection);
            if (bad != null) AppLog.add(bad);
        } catch (IOException e) {
            AppLog.add("reading [ssh] from " + used.getName() + ": " + e);
        }
        switches = used != null ? Switches.from(options, new Switches.Log() {
            public void log(String line) { AppLog.add(line); }
        }) : Switches.defaults();
        String tz = options.get("timezone");                // off (or none): the camera's time zone is left alone
        timezoneWanted = tz == null || tz.length() == 0 || tz.equalsIgnoreCase("off") ? null : tz;
        profiles = p;
        lastProfiles = p;
        if (used != null) AppLog.add("read " + used.getName() + ": " + p.size() + " lenses");
        else AppLog.add(hidden == null ? "no A7HACKS.INI on the SD card"
            : hidden + " is on the SD card in another case, which the camera can't open now (file system: "
                + Starter.fsStatus() + "): rename it to A7HACKS.INI on a PC");
        return true;
    }

    /**
     * Hands the switches to the helper (Starter.writeSwitches) and its loops: a loop whose switches changed is stopped,
     * so that the supervisor starts it again with the new ones (each loop puts back, when it starts, what is off);
     * one with all of them off isn't started again, and its restore runs once instead (not the font loop, which
     * always runs: it puts Sony's pictures back from flash, and keeps whole any of ours that couldn't be). The first
     * time (applied null) every loop counts as changed. Returns false if the helper couldn't be told (try again).
     */
    /** The charge loop's status, for the log: "on charger 1400" is "charger, 1400 mA" and so on. */
    static String chargeText(String cw) {
        String[] w = cw.split(" ");
        if (w.length >= 3 && w[0].equals("on") && (w[1].equals("charger") || w[1].equals("computer") || w[1].equals("service")
                || w[1].equals("unknown")))
            return (w[1].equals("charger") ? "charger or power bank" : w[1].equals("service") ? "computer in the service mode"
                : w[1].equals("unknown") ? "something (no USB mode started)" : "computer") + ", "
                + (w[2].equals("0") ? "not charging" : "charging at " + w[2] + " mA");
        if (cw.equals("on idle")) return "ready, no cable";
        if (cw.equals("on probing")) return "cable in, a computer?";
        if (cw.equals("on wait")) return "a cable was in at the start: left as it is until it changes";
        return cw;
    }

    /** the switches file's words: the switches, and charging while on's "charge=CHARGER,COMPUTER" (its own section) */
    static String helperWords(Switches sw) {
        return sw.words() + ChargeWhileOn.word(chargeSection);
    }

    static boolean applySwitches(Switches sw, String tool, LensWriter.Tool lens, boolean fsRuns) {
        Switches was = applied;
        try {
            Starter.writeSwitches(helperWords(sw));
        } catch (Throwable t) {
            AppLog.add("could not hand the switches to the helper: " + t);
            return false;
        }
        String off = sw.offList();
        if (was == null || !off.equals(was.offList()))
            AppLog.add(off.length() == 0 ? "A7HACKS.INI: all switches on" : "A7HACKS.INI: switched off: " + off);
        try {
            // the font loop runs whatever its switches (it holds the pictures: see a7hacks.c, font)
            if (!sw.same(was, Switches.FONT_LOOP)) fontReplace = true;   // a new one at once (Starter.replaceFont)
            if (!sw.same(was, Switches.LABEL_LOOP)) { Starter.stopLabel(); lastLabelTry = 0; }   // puts back what is off
            if (!sw.same(was, Switches.OSD_LOOP)) { Starter.stopOsd(); lastOsdTry = 0; }   // it takes its pixels away
            int[] lensOnly = {Switches.LENS};
            if (!sw.same(was, lensOnly)) {
                if (sw.get(Switches.LENS)) { Starter.stopExposure(); lastExposureTry = 0; lastSamplerTry = 0; }
                else {
                    Starter.exposureOff(tool);
                    Starter.stopSampler();
                    String a = lens.run(LensBlock.OFF);
                    if (!a.startsWith("off") && !a.startsWith("same") && !a.startsWith("disabled"))
                        AppLog.add("lens info: switching it off: " + a);
                }
            }
            // the file system loop runs (from before A7HACKS.INI, or from before a restart) unless it's off now
            if (!sw.get(Switches.FS) && (fsRuns || was == null || was.get(Switches.FS))) Starter.fsOff(tool);
        } catch (Throwable t) {
            AppLog.add("switches: " + t);
        }
        applied = sw;
        return true;
    }

    /** The file system loop's status, for the log: "SD card: file names in any case; long file names; files'
     *  times with their offset from UTC (+60 min)". */
    static String fsText(String s) {
        if (!s.startsWith("on")) return "SD card file system: " + s;
        String names = "file names in capitals only", times = "files' times without their offset from UTC",
            lfn = "8.3 file names only";
        for (String w : s.split(" ")) {
            if (w.equals("l")) names = "file names in any case";
            else if (w.startsWith("lerr")) names += " (" + w + ")";
            else if (w.equals("n")) lfn = "long file names";
            else if (w.startsWith("nerr")) lfn += " (" + w + ")";
            else if (w.equals("znone")) times += " (the camera's clock isn't set)";
            else if (w.startsWith("zerr")) times += " (" + w + ")";
            else if (w.startsWith("z")) times = "files' times with their offset from UTC (" + w.substring(1) + " min)";
        }
        return "SD card: " + names + "; " + lfn + "; " + times;
    }

    /** Summer time on a thread of its own: reading the tzdata takes the camera some 17 s, and nothing else needs to
     *  wait for it (it only switches Sony's summer time, twice a year). The supervisor hands it what to do; it does
     *  one thing at a time, in the background, as SummerTime did before on the supervisor's own thread. */
    private static final class SummerWorker extends Thread {
        private final SummerTime summer;
        private String zone;
        private boolean configure, card;
        private Integer offset;
        private Double ntpStep;

        SummerWorker(SummerTime summer) {
            super("summer time");
            this.summer = summer;
            setDaemon(true);
        }

        /** From A7HACKS.INI: the zone (null: leave the camera alone); reads the tzdata. */
        synchronized void configure(String z) { zone = z; configure = true; card = true; notify(); }
        /** A card put back in: its tzdata may have changed. */
        synchronized void card() { card = true; notify(); }
        /** Once a minute: the camera's time zone plus summer time, from the clock (see SummerTime.tick). */
        synchronized void tick(int off) { offset = off; notify(); }
        /** A time server's answer: the camera's clock moved by STEP seconds (NetTime; on this thread, so never at
         *  the same time as a time zone change). */
        synchronized void ntp(double step) { ntpStep = step; notify(); }

        @Override
        public void run() {
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND);
            while (true) {
                String z;
                boolean cf, cd;
                Integer off;
                Double ns;
                synchronized (this) {
                    while (!configure && !card && offset == null && ntpStep == null) {
                        try { wait(); } catch (InterruptedException e) { return; }
                    }
                    z = zone; cf = configure; cd = card; off = offset; ns = ntpStep;
                    configure = false; card = false; offset = null; ntpStep = null;
                }
                if (ns != null) {
                    try {
                        AppLog.add("time server: " + NetTime.apply(ns.doubleValue()));
                    } catch (Throwable t) {
                        AppLog.add("time server: " + t);
                    }
                    lastClockTry = 0;                       // Linux's clock after the camera's, at once
                }
                try {
                    if (cf) summer.configure(z);
                    if (cd) summer.card();
                    if (off != null && summer.tick(off)) {      // read the clock again, and look again in 5 s
                        lastClockTry = 0;
                        lastSummerTry = SystemClock.elapsedRealtime() - 55000;
                    }
                } catch (Throwable t) {
                    AppLog.add("summer time: " + t);
                }
            }
        }
    }

    /** "3 min 33 s", "41 s" */
    static String took(int s) { return (s >= 60 ? s / 60 + " min " : "") + s % 60 + " s"; }

    /** Keeps the root sampler running and the camera's lens info up to date. Runs for as long as the process lives. */
    static void supervise(final Context ctx) {
        final SteadyShot setting = new SteadyShot(Starter.SAMPLE_FILE, 5000);
        final Starter.Tool tool = new Starter.Tool(ctx);
        jlog(ctx, "tool " + tool.path());
        LensWriter.Profiles lookup = new LensWriter.Profiles() {
            public LensProfiles.Profile get(int mm) {
                TreeMap<Integer, LensProfiles.Profile> p = profiles;
                return p == null ? null : p.get(Integer.valueOf(mm));
            }
        };
        LensWriter.Log log = new LensWriter.Log() {
            public void log(String line) { AppLog.add(line); }
        };
        LensWriter writer = new LensWriter(setting, lookup, tool, log);
        boolean loggedWaitSd = false, loggedStopped = false, exposureStopped = false;
        String exposureKind = null, labelKind = null, fontKind = null;
        boolean fontStopped = false;
        String picturesLogged = null;          // the "pN" last logged
        boolean accentLogged = false;
        boolean clockLogged = false;
        String irisLogged = null;
        String clockSeen = null;
        Integer clockOffset = null;            // the camera's time zone plus summer time (minutes), once known
        final SummerWorker summer = new SummerWorker(new SummerTime(ctx));
        summer.start();
        boolean summerConfigured = false;
        boolean cardIn = false, cardSeen = false;   // a card put (back) in: A7HACKS.INI and the tzdata read again
        String summerZone = null;              // the timezone the summer time was configured with
        long fsStarted = 0;                    // when the file system loop was first started (0: not yet)
        long iniFs = 0;                        // when it was started for reading A7HACKS.INI (0: not for this read)
        String fsLogged = null;                // its status as last logged
        final String clockOld = Starter.clockStatus();   // an answer from before (a restart): not news
        AppLog.add("Services started");
        boolean labelRan = false;              // the label loop has run (so it is the one to put Sony's labels back)
        String picturesOld = null;             // the "qN" last logged
        String halvesLogged = null;            // the "xN" last logged
        String sshLogged = null;               // the SSH loop's status as last logged
        String chargeLogged = null;            // the charge loop's status as last logged
        String ntpSeen = Starter.readLine(NetTime.STATUS);   // the time server's answer as last seen (an old one: not news)
        boolean dispLogged = false;
        String osdLogged = null;               // the OSD loop's status kind as last logged (on, off, error ...)
        boolean osdGlyphs = false;             // OsdGlyphs written (or tried) since the app started
        long shutdownLook = 0;                 // when SHUTDOWN.PNG was last looked for
        String shutdownLogged = null;          // what ShutdownPicture said last
        String apoSent = null;                 // the auto power-off mode last sent (null: none, or the file gone)
        long apoAt = 0;                        // when it was last sent
        while (true) {
            try {
                if (restartRequested) {
                    restartRequested = false;
                    profiles = null;
                    writer = new LensWriter(setting, lookup, tool, log);
                    loggedStopped = false;
                    exposureStopped = false;
                    exposureKind = null;
                    fontStopped = false;
                    fontKind = null;
                    labelKind = null;
                    picturesLogged = null;
                    accentLogged = false;
                    clockLogged = false;
                    irisLogged = null;
                    summerConfigured = false;
                    fsStarted = 0;
                    dispLogged = false;
                    picturesOld = null;
                    halvesLogged = null;
                }
                // a card put back in (the owner may have changed A7HACKS.INI or put tzdata on it on a PC): read
                // A7HACKS.INI again and write the lens info afresh, as restart() does, but leave the root loops running
                boolean in = Starter.sdRoot() != null;
                boolean cardBack = in && !cardIn && cardSeen;
                cardIn = in;
                if (in) cardSeen = true;
                if (cardBack && profiles != null) {
                    AppLog.add("SD card back: reading A7HACKS.INI");
                    profiles = null;
                    writer = new LensWriter(setting, lookup, tool, log);
                    loggedStopped = false;
                }
                // auto power-off: what the SSH loop wrote (APO/NO while sessions are open, then APO/SPECIAL), sent to
                // Sony's DAConnectionManagerService as its own apps do (WifiSettings: NO in onResume, SPECIAL in
                // onPause; the launcher SPECIAL for every app it starts). NO again every 5 s (an app started
                // meanwhile set SPECIAL; the shortest setting is 10 s), and only while the loop is up (a loop
                // killed with sessions open leaves NO behind)
                String apo = Starter.readLine(APO_FILE);
                String ssh = Starter.readLine(Starter.SSH_STATUS);
                if ("APO/NO".equals(apo) && (ssh == null || !ssh.startsWith("up"))) apo = "APO/SPECIAL";
                long now = SystemClock.elapsedRealtime();
                boolean changed = apo != null && !apo.equals(apoSent);
                if (changed || "APO/NO".equals(apo) && now - apoAt >= 5000) {
                    Intent i = new Intent("com.android.server.DAConnectionManagerService.apo");
                    i.putExtra("apo_info", apo);
                    ctx.sendBroadcast(i);
                    apoAt = now;
                    if (changed) AppLog.add("auto power-off: " + apo);
                }
                apoSent = apo;
                // The SD card is the way out: without one, nothing of ours runs as root. Should the helper ever make
                // the camera restart, over and over (the app starts with it), take the card out, uninstall the
                // app, and the card can go back in. So the card first; all the rest waits for it. Then the clock
                // (log times right from the start), the file system patches, A7HACKS.INI, and the rest.
                if (!in) {
                    if (!loggedWaitSd) {
                        AppLog.add("waiting for the SD card");
                        loggedWaitSd = true;
                    }
                    try { Thread.sleep(1000); } catch (InterruptedException e) { return; }
                    continue;
                }
                // 0. the clock: Linux's clock from the camera's own, now and then every minute (it stands still
                //    while the camera sleeps); the answer comes a moment later
                if (SystemClock.elapsedRealtime() - lastClockTry > 60000) {
                    boolean first = clockSeen == null;
                    lastClockTry = SystemClock.elapsedRealtime();
                    try {
                        Starter.setClock(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "clock start failed: " + t);
                    }
                    // the first time, its answer before anything else (at most 2 s: it waits for the camera's
                    // second to tick over), so that the clock is set, and said, first
                    for (int i = 0; first && i < 40; i++) {
                        String a = Starter.clockStatus();
                        if (a != null && !a.equals(clockOld)) break;
                        try { Thread.sleep(50); } catch (InterruptedException e) { return; }
                    }
                }
                String ck = Starter.clockStatus();
                if (ck != null && !ck.equals(clockSeen)) {
                    clockSeen = ck;
                    String[] w = ck.split(" ");
                    String zone = null;
                    for (String x : w)
                        if (x.length() > 1 && (x.charAt(0) == '+' || x.charAt(0) == '-')) {
                            try {
                                int off = Integer.parseInt(x.substring(x.charAt(0) == '+' ? 1 : 0));
                                zone = AppLog.setZone(off);
                                clockOffset = ck.startsWith("clock set") || ck.startsWith("clock same") ? off : null;
                            }
                            catch (NumberFormatException e) { /* not the offset */ }
                        }
                    if (ck.equals(clockOld)) { /* only the zone */ }
                    else if (ck.startsWith("clock set") && w.length >= 4)
                        AppLog.add("clock set from the camera: " + w[2] + " " + w[3] + (zone != null ? " " + zone : ""));
                    else if (!ck.startsWith("clock same"))
                        AppLog.add("clock: " + ck);
                }
                // 0b. A7HACKS.INI and the file system patches (the SD card's file names in any case; files' times
                //     with their offset from UTC: a root loop of their own, its switch "filesystem"). Which goes first
                //     depends on the card (a directory listing works without the patch, opening a name not stored in
                //     capitals doesn't): A7HACKS.INI in capitals is read first, and decides; a7hacks.ini in another
                //     case needs the patch first (the defaults until it is read: no switches file), and is read once
                //     the loop's first pass is done, or after 10 s without (then it can't be opened).
                Switches sw = switches;
                if (profiles == null) {
                    String name = Starter.configName(Starter.sdRoot());
                    if (name != null && !name.equals("A7HACKS.INI") && !Starter.caseBlind()) {
                        if (iniFs == 0) {          // this read: the patch first (filesystem on for it, the rest as they are)
                            iniFs = SystemClock.elapsedRealtime();
                            if (fsStarted == 0) fsStarted = iniFs;
                            lastFsTry = iniFs;
                            try {
                                Switches a = applied;
                                if (a == null) Starter.clearSwitches();
                                else Starter.writeSwitches(helperWords(a) + (a.get(Switches.FS) ? "" : " filesystem"));
                                Starter.startFs(tool.path());
                            } catch (Throwable t) {
                                jlog(ctx, "file system loop start failed: " + t);
                            }
                        }
                        if (!Starter.caseBlind() && SystemClock.elapsedRealtime() - iniFs < 10000) {
                            try { Thread.sleep(200); } catch (InterruptedException e) { return; }
                            continue;
                        }
                    }
                    boolean fsRuns = fsStarted != 0 || iniFs != 0;
                    iniFs = 0;
                    loadProfiles();
                    sw = switches;
                    if (sw == null || !applySwitches(sw, tool.path(), tool, fsRuns)) {
                        profiles = null;           // the helper wasn't told: read it again in a moment
                        try { Thread.sleep(1000); } catch (InterruptedException e) { return; }
                        continue;
                    }
                    // focus peaking's custom colour, A7HACKS.INI's, for the helper (RAM: gone at a reboot); before
                    // the font loop, which reads it
                    PeakingColor.apply(sw);
                }
                if (sw.get(Switches.FS) && SystemClock.elapsedRealtime() - lastFsTry > 30000) {
                    lastFsTry = SystemClock.elapsedRealtime();
                    if (fsStarted == 0) fsStarted = lastFsTry;
                    try {
                        Starter.startFs(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "file system loop start failed: " + t);
                    }
                }
                String fs = Starter.fsStatus();
                if (fs != null && !fs.equals(fsLogged)) {
                    fsLogged = fs;
                    AppLog.add(fsText(fs));
                }
                boolean lensOn = sw.get(Switches.LENS);
                // 1. root sampler (retry: the root channel may not be ready right at boot)
                if (lensOn && !setting.isFresh() && SystemClock.elapsedRealtime() - lastSamplerTry > 30000) {
                    lastSamplerTry = SystemClock.elapsedRealtime();
                    try {
                        Starter.startSampler();
                        jlog(ctx, "sampler start requested; sample file: " + setting.describe());
                    } catch (Throwable t) {
                        jlog(ctx, "sampler start failed: " + t);
                        AppLog.add("could not start the SteadyShot sampler: " + t);
                    }
                }
                // 1b. exposure loop (ISO AUTO minimum shutter speed); starting it again is a no-op while it runs
                if (lensOn && !exposureStopped && SystemClock.elapsedRealtime() - lastExposureTry > 30000) {
                    lastExposureTry = SystemClock.elapsedRealtime();
                    try {
                        Starter.startExposure(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "exposure loop start failed: " + t);
                    }
                }
                String ex = Starter.exposureStatus();
                if (ex != null) {
                    String kind = ex.startsWith("on ") ? "on" : ex;
                    if (!kind.equals(exposureKind)) {
                        if (kind.equals("on"))
                            AppLog.add("ISO AUTO minimum shutter speed follows the SteadyShot focal length");
                        else if (kind.equals("lens"))
                            AppLog.add("electronic lens attached: ISO AUTO uses the lens's own focal length");
                        else if (kind.equals("off")) {
                            if (exposureKind != null)
                                AppLog.add("ISO AUTO minimum shutter speed back to the camera's default");
                        } else if (kind.equals("badsig") || kind.equals("badsite")) {
                            AppLog.add("not changing the ISO AUTO minimum shutter speed: camera code is not as expected (" + kind + ")");
                            exposureStopped = true;
                        } else {
                            AppLog.add("ISO AUTO minimum shutter speed: " + ex);
                        }
                        exposureKind = kind;
                    }
                }
                // 1c. menu label loop ("SteadyS. Focal Len." -> "Manual Focal Length", peaking's "Yellow" -> "Custom");
                //     also a no-op while it runs. With both switches off only if it ran before (it puts them back).
                if ((sw.any(Switches.LABEL_LOOP) || labelRan) && SystemClock.elapsedRealtime() - lastLabelTry > 30000) {
                    lastLabelTry = SystemClock.elapsedRealtime();
                    labelRan = true;
                    try {
                        Starter.startLabel(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "label loop start failed: " + t);
                    }
                }
                String lb = Starter.labelStatus();
                if (lb != null) {
                    String kind = lb.startsWith("on ") ? "on" : lb.startsWith("waiting") ? "waiting" : lb;
                    if (!kind.equals(labelKind)) {
                        if (kind.equals("on")) {
                            String n = lb.substring(3).trim();
                            String what = (lensOn ? "\"SteadyS. Focal Len.\" reads \"Manual Focal Length\"" : "")
                                + (lensOn && sw.get(Switches.PEAKING) ? ", " : "")
                                + (sw.get(Switches.PEAKING) ? "peaking's \"Yellow\" reads \"Custom\"" : "");
                            AppLog.add((what.length() > 0 ? "menu labels: " + what : "menu labels: the camera's own")
                                + (n.equals("1") ? "" : " (" + n + " copies)"));
                        } else if (kind.equals("waiting")) {
                            AppLog.add("menu label: the English menu text isn't in the camera's memory (another language?);"
                                + " it gets renamed as soon as it is (looked through " + lb.substring(7).trim() + " MB)");
                        } else if (kind.equals("noui")) {
                            AppLog.add("menu label: camera UI not found yet");
                        } else {
                            AppLog.add("menu label: " + lb);
                        }
                        labelKind = kind;
                    }
                }
                // 1c'. our own things on Sony's OSD (osd): the clock; and the shutdown screen (shutdown): SHUTDOWN.PNG
                //     at a switch-off, looked for on the card every 10 s (a changed picture starts the loop anew: it
                //     reads it when it starts). The loop runs while either is on (shutdown only with a picture). With
                //     font off its text is in Univers, which only the app can render (OsdGlyphs): done first, once
                if (sw.get(Switches.SHUTDOWN) && (cardBack || SystemClock.elapsedRealtime() - shutdownLook > 10000)) {
                    shutdownLook = SystemClock.elapsedRealtime();
                    File sdr = Starter.sdRoot();
                    if (ShutdownPicture.needed(sdr)) {     // the loop maps the old picture: its room back first
                        Starter.stopOsd();
                        lastOsdTry = 0;
                        try { Thread.sleep(500); } catch (InterruptedException e) { return; }
                    }
                    String m = ShutdownPicture.update(sdr);
                    if (m != null && !m.equals(shutdownLogged)) AppLog.add("Shutdown screen: " + m);
                    if (m != null) shutdownLogged = m;
                    if (ShutdownPicture.changed()) { Starter.stopOsd(); lastOsdTry = 0; }
                } else if (!sw.get(Switches.SHUTDOWN)) shutdownLogged = null;
                boolean osdWanted = sw.get(Switches.OSD) || sw.get(Switches.SHUTDOWN) && ShutdownPicture.FILE.exists();
                if (osdWanted && SystemClock.elapsedRealtime() - lastOsdTry > 30000) {
                    lastOsdTry = SystemClock.elapsedRealtime();
                    if (!sw.get(Switches.FONT) && !osdGlyphs) {
                        String e = OsdGlyphs.write();
                        if (e != null) AppLog.add("On Screen Display: no Univers for its text (" + e + "): Comic Relief");
                        osdGlyphs = true;
                    }
                    try {
                        Starter.startOsd(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "OSD loop start failed: " + t);
                    }
                }
                // its status: "on PLACE FONT [shutdown WHAT]" (see a7hacks.c, --osd-loop)
                String od = osdWanted ? Starter.osdStatus() : null;
                String[] odw = od == null ? new String[0] : od.split(" ");
                String odKind = od == null ? null : od.startsWith("on") && odw.length >= 3
                    ? "on " + odw[2] + (odw.length >= 5 ? " " + odw[3] + " " + odw[4] : "") : od;
                if (odKind != null && !odKind.equals(osdLogged)) {
                    osdLogged = odKind;
                    if (!odKind.startsWith("on ")) AppLog.add("On Screen Display: " + od);
                    else {
                        if (sw.get(Switches.OSD)) AppLog.add("On Screen Display: the clock is on ("
                            + (odw[2].equals("univers") ? "Univers" : odw[2].equals("comic") ? "Comic Relief"
                            : "Comic Relief: the Univers glyphs couldn't be read") + ")");
                        if (odw.length >= 5) AppLog.add("Shutdown screen: " + (odw[4].equals("ready")
                            ? "ready (" + Switches.secs(sw.shutdownMs()) + " s)" : odw[4]));
                    }
                } else if (!osdWanted) osdLogged = null;
                // 1d. the font loop: UI font, pictures, accent colour, 24 hour time, F--, DISP Level, peaking colour
                //     (each by its switch; it runs with all of them off too: it puts Sony's pictures back, and holds
                //     any of ours it couldn't)
                // SSH/SFTP: its root loop while [ssh] says enabled = on; a changed section starts it anew (with
                // the new keys and options; that takes Wi-Fi down and up), enabled = off stops it
                String sshSec = sshSection;
                if (sshSec != null) {
                    boolean want = Ssh.enabled(sshSec);
                    try {
                        if (sshRunning != null && (!want || !sshSec.equals(sshRunning))) {
                            Starter.stopSsh();
                            AppLog.add(want ? "SSH: [ssh] changed, starting anew" : "SSH: off");
                            sshRunning = null;
                        }
                        if (want && (sshRunning == null || SystemClock.elapsedRealtime() - lastSshTry > 30000)) {
                            if (sshRunning == null) AppLog.add("SSH: on");
                            sshRunning = sshSec;
                            lastSshTry = SystemClock.elapsedRealtime();
                            Starter.startSsh(tool.sshPath());
                        }
                    } catch (Throwable t) {
                        jlog(ctx, "SSH loop: " + t);
                    }
                    String shs = sshRunning != null ? Starter.sshStatus() : null;
                    if (shs != null && !shs.equals(sshLogged)) {
                        sshLogged = shs;
                        AppLog.add("SSH: " + shs);
                    }
                    // the time server's answer (once per Wi-Fi connection): the camera's clock set by the summer
                    // time thread, which also sets its time zone
                    String nt = Starter.readLine(NetTime.STATUS);
                    if (nt != null && !nt.equals(ntpSeen)) {
                        ntpSeen = nt;
                        Double off = NetTime.offset(nt);
                        String drift = off != null ? NetTime.drift(off.doubleValue()) : null;
                        if (drift != null) AppLog.add("time server: " + drift);
                        if (off != null && nt.startsWith("ntp step ")) summer.ntp(off.doubleValue());
                        else if (off != null) AppLog.add(String.format(java.util.Locale.ROOT, "time server: the camera's clock is right (%+.3f s, %s)", off, nt.split(" ")[3]));
                        else if (!nt.startsWith("ntp step ") && !nt.startsWith("ntp same ")) AppLog.add("time server: " + nt.replaceFirst("^ntp ", ""));
                    }
                }
                // charging while on: its root loop while [charge_while_on] says enabled (the default); off stops it
                // (its stop puts Sony's USB back). New currents need no new loop: the running one reads the switches
                // file (applySwitches wrote it) every second and sets them at once, also for a cable that is in
                String chSec = chargeSection;
                if (chSec != null) {
                    boolean want = ChargeWhileOn.enabled(chSec);
                    try {
                        if (chargeRunning != null && !want) {
                            Starter.stopCharge();
                            AppLog.add("Charging while on: off");
                            chargeRunning = null;
                            chargeLogged = null;
                        }
                        if (chargeRunning != null && !chSec.equals(chargeRunning)) {
                            AppLog.add("Charging while on: [" + ChargeWhileOn.SECTION + "] changed: " + ChargeWhileOn.word(chSec).trim());
                            chargeRunning = chSec;
                        }
                        if (want && (chargeRunning == null || SystemClock.elapsedRealtime() - lastChargeTry > 30000)) {
                            chargeRunning = chSec;
                            lastChargeTry = SystemClock.elapsedRealtime();
                            Starter.startCharge(tool.path());
                        }
                    } catch (Throwable t) {
                        jlog(ctx, "charge loop: " + t);
                    }
                    String cw = chargeRunning != null ? Starter.chargeStatus() : null;
                    if (cw != null && !cw.equals(chargeLogged)) {
                        chargeLogged = cw;
                        AppLog.add("Charging while on: " + chargeText(cw));
                    }
                }
                String ft = Starter.fontStatus();
                if (fontReplace) {
                    fontReplace = false;
                    lastFontTry = SystemClock.elapsedRealtime();
                    try {
                        Starter.replaceFont(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "font loop replace failed: " + t);
                    }
                } else if (!fontStopped && SystemClock.elapsedRealtime() - lastFontTry > 30000) {
                    lastFontTry = SystemClock.elapsedRealtime();
                    try {
                        Starter.startFont(tool.path());
                    } catch (Throwable t) {
                        jlog(ctx, "font loop start failed: " + t);
                    }
                }
                // the pictures (and the accent colour) once they're all in: "pN" (while they're still being
                // done it reads "pN/T", which the screen shows as progress)
                boolean fontOn = sw.get(Switches.FONT), accentOn = sw.get(Switches.ACCENT);
                if (ft != null && ft.startsWith("on ")) {
                    String took = "";              // "sS": how long the patcher took to get the pictures in
                    for (String w : ft.split(" "))
                        if (w.length() > 1 && w.charAt(0) == 's' && Character.isDigit(w.charAt(1)))
                            took = " (in " + took(Integer.parseInt(w.substring(1))) + ")";
                    for (String w : ft.split(" ")) {
                        if (w.length() > 1 && w.charAt(0) == 'p' && Character.isDigit(w.charAt(1)) && w.indexOf('/') < 0
                                && !w.equals(picturesLogged) && (fontOn || accentOn)) {
                            picturesLogged = w;
                            boolean f = fontOn, a = accentOn;
                            AppLog.add("pictures: " + w.substring(1) + " of the camera's pictures (focal lengths, page"
                                + " numbers, AWB, ISO, ...) now have " + (f ? "their lettering in Comic Relief" : "")
                                + (f && a ? " and " : "") + (a ? "the accent colour turned " + sw.hue() + " degrees" : "") + took);
                        } else if (w.length() > 1 && w.charAt(0) == 'q' && Character.isDigit(w.charAt(1)) && !w.equals(picturesOld)) {
                            picturesOld = w;
                            AppLog.add("pictures: " + w.substring(1) + " left as they are (changed, but not by us, and Sony's"
                                + " original couldn't be read from flash), until the camera starts afresh (battery and USB out)");
                        } else if (w.length() > 1 && w.charAt(0) == 'x' && Character.isDigit(w.charAt(1)) && !w.equals(halvesLogged)) {
                            halvesLogged = w;
                            AppLog.add("menu font: " + w.substring(1) + " of its patched places were half the camera's own"
                                + " again (memory read back from flash while no font loop held it): put right");
                        } else if (w.length() > 1 && w.charAt(0) == 'd' && Character.isDigit(w.charAt(1)) && !dispLogged) {
                            dispLogged = true;
                            AppLog.add("DISP: Level shows the histogram too");
                        } else if (w.length() > 1 && w.charAt(0) == 'i' && Character.isDigit(w.charAt(1)) && !w.equals(irisLogged)) {
                            irisLogged = w;
                            AppLog.add("live view: the focal length (" + w.substring(1) + " mm) where the aperture would be (F--)");
                        } else if (w.length() > 1 && w.charAt(0) == 'h' && Character.isDigit(w.charAt(1)) && !clockLogged) {
                            clockLogged = true;
                            AppLog.add("playback: the time in 24 hours, with the date as set");
                        } else if (w.length() > 1 && w.charAt(0) == 'a' && Character.isDigit(w.charAt(1)) && !accentLogged) {
                            accentLogged = true;
                            AppLog.add("accent colour: the text the camera draws in orange is now turned " + sw.hue() + " degrees");
                        }
                    }
                }
                if (ft != null) {
                    String kind = ft.startsWith("on ") ? "on" : ft.startsWith("partial") ? "partial"
                        : ft.startsWith("off") ? "off" : ft;
                    if (!kind.equals(fontKind)) {
                        if (kind.equals("on") && !fontOn) {
                            // the UI font is switched off: nothing to say about it
                        } else if (kind.equals("on")) {
                            // "on N", "on N cM" (M cached characters marked for drawing again), "on N nocache",
                            // each possibly followed by "noicons" (the icon font isn't the one this was made for)
                            String[] f = ft.split(" ");
                            String c = f.length > 2 ? f[2] : "";
                            String fin = "";       // "fF": seconds the patcher took to get the font in
                            for (String w : f)
                                if (w.length() > 1 && w.charAt(0) == 'f' && Character.isDigit(w.charAt(1)))
                                    fin = ", in " + took(Integer.parseInt(w.substring(1)));
                            if (Arrays.asList(f).contains("noicons"))
                                AppLog.add("icons: keeping their own lettering (the icon font isn't the one this was made for)");
                            if (c.equals("nocache"))
                                AppLog.add("menu font: Comic Relief (the camera's character cache wasn't found, so the"
                                    + " characters it had already drawn stay in Univers" + fin + ")");
                            else if (c.startsWith("c") && !c.equals("c0"))
                                AppLog.add("menu font: Comic Relief (" + c.substring(1)
                                    + " characters the camera had kept from Univers get drawn again" + fin + ")");
                            else
                                AppLog.add("menu font: Comic Relief" + (fin.length() > 0 ? " (" + fin.substring(2) + ")" : ""));
                            // then "tK" (K labels the camera had kept as pictures get drawn again when next shown)
                            // or "nolabels" (that store wasn't found)
                            for (String w : f) {
                                if (w.equals("nolabels"))
                                    AppLog.add("labels: the camera's store of drawn labels wasn't found, so the ones"
                                        + " it had already drawn stay in Univers");
                                else if (w.length() > 1 && w.charAt(0) == 't' && Character.isDigit(w.charAt(1)))
                                    AppLog.add("labels: " + w.substring(1) + " the camera had already drawn get drawn"
                                        + " again in Comic Relief when next shown");
                                else if (w.equals("nopics"))
                                    AppLog.add("pictures: keeping their own lettering (the camera's picture files"
                                        + " aren't the ones this was made for)");
                            }
                        } else if (kind.equals("partial"))
                            AppLog.add("menu font: Comic Relief, " + ft.substring(8).trim()
                                + " parts in place (the rest once the camera has finished reading them)");
                        else if (kind.equals("off")) {
                            if (fontKind != null) AppLog.add(ft.equals("off pics")
                                ? "menu font: back to the camera's own (the pictures at the next start of the camera)"
                                : "menu font: back to the camera's own");
                        } else if (kind.equals("restoring")) {
                            // transient
                        } else {
                            AppLog.add("menu font: not changing it (" + ft + ")");
                            fontStopped = true;
                        }
                        fontKind = kind;
                    }
                }
                // 2. the lens info (manuallens; off: applySwitches switched it off)
                if (lensOn) writer.tick(SystemClock.elapsedRealtime());
                // 3. the time zone (A7HACKS.INI timezone: the Area and summer time): handed to its own thread (reading the built-in tzdata
                //    takes the camera some 17 s, and nothing else needs to wait for it), then once a minute, once
                //    Linux's clock is the camera's
                String tzw = timezoneWanted;
                if (!summerConfigured || (tzw == null ? summerZone != null : !tzw.equals(summerZone))) {
                    summer.configure(tzw);
                    summerZone = tzw;
                    summerConfigured = true;
                    summer.card();
                } else if (cardBack) summer.card();
                if (clockOffset != null && SystemClock.elapsedRealtime() - lastSummerTry > 60000) {
                    lastSummerTry = SystemClock.elapsedRealtime();
                    summer.tick(clockOffset);
                }
                if (writer.isStopped() && !loggedStopped) {
                    jlog(ctx, "lens writer stopped");
                    loggedStopped = true;
                }
            } catch (Throwable t) {
                jlog(ctx, "supervisor error: " + t);
            }
            try { Thread.sleep(1000); } catch (InterruptedException e) { return; }
        }
    }
}
