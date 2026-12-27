/* a7ssh - the SSH/SFTP service of α7-hacks (ILCE-7M2 firmware 4.01 only), shipped in the app as liba7ssh.so and
 * run as root by the app while A7HACKS.INI's [ssh] says enabled = on. Static, with musl (zig cc, native/ssh/build.sh).
 *
 * --run is a loop: every 2 s it decides whether the service should be up (SSH enabled, airplane mode off, Sony's
 * own Wi-Fi not in use when it starts; once up, Sony's Wi-Fi functions use ours, see below) and brings it up or
 * down. Up means, in this order:
 *   1. the Wi-Fi chip's power and SDIO pins on, through /dev/gpio, the way Sony's libWlanResource.so does it for
 *      this board (setPortToStartWlan_Stamina, board type 5, channel 1; both checked in im.elf first);
 *   2. the drivers: cfg80211, mmc_core, mmcioWrapper, ath6kl_sdio (ath6kl_p2p=1), with the kernel's firmware
 *      hotplug pointed at Sony's /usr/bin/compat_firmware.sh while they load; then, as Sony does, a second
 *      interface ath1 and power saving off on both, and Sony's "Wi-Fi started" flag set (see below);
 *   3. Sony's wpa_supplicant with our own configuration: the networks saved in the camera's Wi-Fi menu
 *      (/android/data/system/wpa_supplicant.conf), nothing else;
 *   4. Sony's DHCP client pump (IPv6 needs nothing: the kernel does it from router advertisements);
 *   5. Dropbear (liba7ssh's neighbour libdropbear.so), with OpenSSH's sftp-server (libsftpserver.so).
 * Down is the same backwards, the chip's power included. Never the drivers without the power: mmcioWrapper then
 * fails, and on its way out it switches the SDIO host off (mmc_hwip_system_off), after which Sony's own Wi-Fi
 * menu only says "An unexpected error has occurred." until the camera has been switched off and on.
 *
 * The files: settings.c (A7HACKS.INI [ssh]), util.c (the status line, toasts, files), sony.c (im.elf: airplane
 * mode, Sony's Wi-Fi flag, the lock between Sony's Wi-Fi and ours), chip.c (the chip's power, the drivers), net.c
 * (the interface, nl80211), wpa.c (wpa_supplicant, the link), updown.c (up and down), proc.c (children, the
 * namespace), session.c (--session, shells), mdns.c (--mdns), ntp.c (--ntp), plog.c (the power-off warning),
 * and here the loop and main; a7ssh.h has what they share.
 *
 * Status line in /android/dev/a7hacks.sh (RAM): up IPV4 [IPV6] [(power saving on)] | connecting | waiting suspend | waiting airplane | waiting sony |
 * nokeys | off | error ...; Dropbear's log in /android/dev/a7hacks.sh.log (cut back to nothing past 64 KB).
 * On screen: toasts (/android/dev/a7hacks.tt, drawn by the helper's OSD loop while A7HACKS.INI's osd is on), 10 s:
 * when connected, "WiFi: NAME [2a0d:..:d80a]" then "WiFi: NAME [192.168.1.2]" (the link up and the addresses; the
 * name from wpa_supplicant), and "WiFi off" when the link drops or the loop takes Wi-Fi down (not before a suspend:
 * the screen is going dark then anyway). The link is followed through wpa_supplicant's events (see wpaevents), the
 * carrier as a backup; when it drops, nothing of that network stays (see netforget). An AP's "disconnect" reaches
 * us only when it really lets go (~10 s later).
 */
#include "a7ssh.h"

/* while up: wpa_supplicant kept running, Dropbear (again 10 s after it ended, e.g. a listen address that isn't
 * there yet; before pump, so that IPv6 can be used while DHCP still waits), pump once connected (again every 30 s
 * until it has an address) */
static void tend(void) {
    if (!alive(&st.wpa)) {
        char *a[] = {"/usr/bin/wpa_supplicant", "-Dnl80211", "-i" IFACE, "-c" WORK "/wpa.conf", 0};
        st.wpa = spawn(a, -1);
    }
    int fl = ifflags(0, 0);
    int carrier = fl >= 0 && (fl & IFF_RUNNING);
    wpaevents();
    if (st.link && !carrier) linkdown();          /* the carrier as a backup to the events */
    if (!st.link && carrier) resync();
    st.link = carrier;
    int link = carrier && st.assoc;
    char v4[64] = "", v6[64] = "";
    int has4 = ipv4(v4, sizeof v4), has6 = ipv6(v6, sizeof v6);
    time_t now = time(0);
    /* a router asked for again 2 s into a link without an IPv6 address: ath0's carrier is up at association, before
     * wpa_supplicant's key handshake, so the kernel's first solicitations get lost and IPv6 came only with the
     * router's next unsolicited advertisement, up to minutes later (seen 2026-12-13); asked again, ~2 s */
    if (link && !has6 && !st.rs && mono() - st.linkat >= 2) { st.rs = 1; v6restart(); }
    if (!alive(&st.sshd) && now - st.sshdat >= 10) {
        st.sshdat = now;
        char port[96];
        if (!strcasecmp(cfg.listen, "any")) snprintf(port, sizeof port, "%d", cfg.port);
        else if (strchr(cfg.listen, ':')) snprintf(port, sizeof port, "[%s]:%d", cfg.listen, cfg.port);
        else snprintf(port, sizeof port, "%s:%d", cfg.listen, cfg.port);
        /* -I 120: a session without traffic for 2 minutes ends (keepalives don't count), so a forgotten shell or
         * a client that never closes (SFTP-SAF keeps its connection until Android kills it) doesn't stay */
        char *a[] = {DROPBEAR, "-F", "-R", "-r", HOSTKEY, "-I", "120", "-p", port, 0};
        st.sshd = spawn(a, logfd);
    }
    /* pump in the background (it may wait a long time for DHCP; the loop must keep watching for a suspend) */
    if (st.pumpc > 0 && waitpid(st.pumpc, 0, WNOHANG) == st.pumpc) {
        st.pumpc = 0;
        has4 = ipv4(v4, sizeof v4);
        if (has4) st.pumpd = pumpdaemon();
    }
    if (st.pumpc <= 0 && fl >= 0 && (fl & IFF_RUNNING) && !has4 && now - st.pumpat >= 30) {
        st.pumpat = now;
        /* no -d (pump's --no-dns): it writes the DHCP server's DNS to /etc/resolv.conf, our namespace's RAM one */
        char *a[] = {"/usr/sbin/pump", "-i", IFACE, "-h", st.host, 0};
        st.pumpc = spawn(a, -1);
    }
    if ((has4 || has6) && !alive(&st.mdns) && now - st.mdnsat >= 10) {
        st.mdnsat = now;
        char port[16];
        snprintf(port, sizeof port, "%d", cfg.port);
        char *a[] = {SELF, "--mdns", st.host, port, 0};
        st.mdns = spawn(a, logfd);
    }
    int ns = sessions();
    apo(ns > 0);
    battery(ns > 0);
    /* the time, once per connection (see ntp.c): once there is DNS (pump's resolv.conf), or with an address */
    int nws;
    if (st.ntp > 0 && waitpid(st.ntp, &nws, WNOHANG) == st.ntp) {
        st.ntp = 0;
        st.ntpdone = WIFEXITED(nws) && WEXITSTATUS(nws) == 0;
        if (!st.ntpdone && ++st.ntptries >= 3) st.ntpdone = 1;      /* no answer three times: next connection */
    } else if (st.ntp > 0) {
    } else if (cfg.ntp[0] && !st.ntpdone && now - st.ntpat >= 60 && (has4 || has6) && (!access("/etc/resolv.conf", R_OK) || literal(cfg.ntp))) {
        st.ntpat = now;
        char *a[] = {SELF, "--ntp", cfg.ntp, 0};
        st.ntp = spawn(a, -1);
    }
    /* connected (the link up and an address) or not any more: toasts (see toasts). Connected: the name with the
     * IPv6 address shortened (first and last group) for 5 s, then with the IPv4 one for 5 s; once both are there,
     * or one of them has been for 6 s (IPv6 comes ~4-6 s into a link, see above, DHCP ~2-3 s; or there's only one) */
    if (!link || !(has4 || has6)) st.addrat = 0;          /* "WiFi off": linkdown */
    else if (!st.conn) {
        if (!st.addrat) st.addrat = mono();
        if ((has4 && has6) || mono() - st.addrat >= 6) {
            char name[80], t[2][96];
            unsigned ms[2] = {5000, 5000};
            int n = 0;
            st.conn = 1;
            if (st.ssid[0]) snprintf(name, sizeof name, "WiFi: %s", st.ssid);
            else snprintf(name, sizeof name, "WiFi on");
            if (has6) {
                const char *last = strrchr(v6, ':');
                snprintf(t[n++], sizeof t[0], "%s [%.*s:..%s]", name, (int)strcspn(v6, ":"), v6, last ? last : "");
            }
            if (has4) snprintf(t[n++], sizeof t[0], "%s [%s]", name, v4);
            if (n == 1) ms[0] = 10000;
            toasts(n, t, ms);
        }
    }
    if (has4 || has6) status("up%s%s%s%s%s", has4 ? " " : "", v4, has6 ? " " : "", v6, st.ps ? " (power saving on)" : "");
    else status("connecting");
}

static volatile sig_atomic_t quit, test;
static void onsig(int s) { (void)s; quit = 1; }
static void onusr1(int s) { (void)s; test = 1; }

/* a suspend is coming (or SIGUSR1's test): everything down at once, the time it took in the log */
static double holdoff;
static void suspenddown(const char *why) {
    double t0 = mono();
    int was = st.on;
    down2(1);                      /* what a suspend can't stand first */
    double t1 = mono();
    down();                        /* then the rest: there's time (~2 s from the UI's line) */
    double t2 = mono();
    holdoff = t2 + 10;
    if (logfd >= 0) dprintf(logfd, "a7ssh: %s: %s in %.0f ms (all in %.0f ms)\n", why, was ? "down" : "nothing up", (t1 - t0) * 1000, (t2 - t0) * 1000);
}

/* another loop still running (an old one that is being stopped, say after an update): its pid, else 0 */
static pid_t otherloop(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    pid_t r = 0;
    while (!r && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0]) || atoi(e->d_name) == getpid()) continue;
        char p[64], c[128];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t n = read(fd, c, sizeof c - 1);
        close(fd);
        if (n <= 0) continue;
        c[n] = 0;
        size_t a0 = strlen(c);
        if ((ssize_t)a0 + 1 < n && strstr(c, "liba7ssh.so") && !strcmp(c + a0 + 1, "--run")) r = atoi(e->d_name);
    }
    closedir(d);
    return r;
}

static int loop(void) {
    /* never two loops at once: wait (up to 20 s) for one that is still taking Wi-Fi down */
    for (int i = 0; i < 40 && otherloop(); i++) msleep(500);
    st.evfd = -1;                                   /* none yet (see wpaclose) */
    if (otherloop()) { status("error another loop runs"); return 1; }
    unlink(APO);                                    /* a value from before (a test by hand): not news for the app */
    readcfg();
    if (!cfg.enabled) { status("off"); return 0; }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onsig;
    sigaction(SIGTERM, &sa, 0); sigaction(SIGINT, &sa, 0); sigaction(SIGHUP, &sa, 0);
    sa.sa_handler = onusr1;
    sigaction(SIGUSR1, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    if (namespace()) { status("error namespace: %s", strerror(errno)); return 1; }
    authkeys();
    mkdir("/android/data/ssh", 0755);
    logfd = open(LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    int na = applets();
    if (logfd >= 0) dprintf(logfd, "a7ssh: BusyBox applets in " APPLETS ": %d%s\n", na, na < 0 ? " (failed: the camera's shell)" : "");
    ploginit();
    if (logfd >= 0) dprintf(logfd, "a7ssh: print buffer %#lx (%zu bytes)%s\n", plog.addr, plog.len, plog.fd >= 0 ? "" : " not readable: only Sony's flag warns");
    int lockok = !wlanlock(1);
    if (logfd >= 0) dprintf(logfd, "a7ssh: lock around Sony's Wi-Fi start/stop %s\n", lockok ? "in place" : "NOT in place: no Wi-Fi");
    while (!quit) {
        struct stat ls;
        if (logfd >= 0 && !fstat(logfd, &ls) && ls.st_size > 65536) ftruncate(logfd, 0);
        static int cycle, sonyseen;
        if (gone()) forget();                        /* before the look at Sony's Wi-Fi: that depends on st.on */
        int air = airplane(), sony = sonywifi(st.on, cycle++ % 5 == 0 || sonyseen);
        sonyseen = sony;
        if (lockok && wlanlock(1)) {             /* every round: still in place (a GOT entry bound anew, im.elf ...) */
            lockok = 0;
            if (logfd >= 0) dprintf(logfd, "a7ssh: lock around Sony's Wi-Fi start/stop gone: no Wi-Fi\n");
        }
        if (mono() < holdoff) status("waiting suspend");          /* first: nothing slow while a suspend comes */
        else if (!lockok) { down(); status("error wlanlock"); }
        else if (sony) {                             /* Sony uses ours: leave it be; not connected: step aside */
            if (st.on && !st.assoc && sonywifi(1, 0)) stepaside();
            if (st.aside) status("waiting sony");
            else if (st.on) tend();
            else if (!leftovers()) status("waiting sony");
        }
        else if (!cfg.nkeys) { down(); status("nokeys"); }
        else if (air != 0) { down(); status(air < 0 ? "waiting airplane (unknown)" : "waiting airplane"); }
        else if (!st.on) { if (!st.failat) status("starting"); if (!up()) tend(); }
        else { stepback(); tend(); }
        for (int i = 0; i < 13 && !quit; i++) {        /* ~2 s, the power-off warnings every 150 ms */
            if (test) { test = 0; suspenddown("test"); }
            if (susp || offsoon()) {
                if (mono() >= holdoff) { suspenddown("suspend"); status("waiting suspend"); }
                else holdoff = mono() + 10;       /* the same pulse, still: only the hold-off longer */
                susp = 0;
            }
            /* not connected, or just now not any more: out of the way of Sony's menu at once, before it connects */
            if (st.on && !st.half && !st.aside && st.evfd >= 0) {
                wpaevents();
                if (!st.assoc && sonywifi(1, 0)) stepaside();
            }
            msleep(150);
        }
    }
    down();
    status("off");
    return 0;
}

static const char usage[] =
    "usage: liba7ssh.so --run [INI] | --down | --airplane | --lockstatus | --session SFTP SHELL | --ntp SERVER |\n"
    "       --mdns HOST PORT | --help\n"
    "\n"
    "The SSH/SFTP service of a7hacks, run as root by the app while A7HACKS.INI's [ssh] says enabled = on:\n"
    "  --run       the loop: Wi-Fi and Dropbear up while airplane mode is off and Sony's own Wi-Fi isn't in use,\n"
    "              down otherwise; status in " STATUS ", Dropbear's log in " LOG ".\n"
    "              SIGTERM: everything down, then it ends. INI: another file than " INI " (tests)\n"
    "  --down      takes down what a loop that died left behind (drivers, chip power); only with no loop running\n"
    "  --airplane  prints airplane mode as im.elf has it (on, off or unknown)\n"
    "  --lockstatus  whether the lock around Sony's Wi-Fi start/stop is in place, or could be (writes nothing);\n"
    "              the Wi-Fi chip's power pin\n"
    "  --mdns      HOST PORT: the mDNS responder on " IFACE " (HOST.local, _ssh._tcp, _sftp-ssh._tcp); the loop's child\n"
    "  --ntp       SERVER: Linux's clock to the camera's, then BusyBox's ntpd -d -q; the camera clock's error (the\n"
    "              quickest reply's offset) in " NTPFILE " for the app, which sets the camera's clock; the loop's\n"
    "              child, in its namespace (/etc/bin/ntpd), once per connection\n"
    "  --session   one SSH session, Dropbear's forced command: sftp or a shell (SSH_ORIGINAL_COMMAND), each off,\n"
    "              ro or rw\n"
    "\n"
    "[ssh] in A7HACKS.INI (a # starts a comment):\n"
    "  enabled = on|off      the service (default off)\n"
    "  sftp = off|ro|rw      SFTP; ro: nothing written (default ro)\n"
    "  shell = off|ro|rw     a root shell (and ssh HOST COMMAND), BusyBox 1.38's ash with all its applets in PATH;\n"
    "                        ro: the card and the flash read-only for it\n"
    "                        (default off). Ro guards against mistakes, it is no lock: root can remount rw\n"
    "  key = ssh-ed25519 ... a public key allowed in as root; one line per key\n"
    "  listen = any|ADDRESS  the address Dropbear listens on (default any)\n"
    "  port = 22             its port\n"
    "  ntp = pool.ntp.org    the time server the camera's clock is set from, once per connection; off: none\n"
    "Wi-Fi: the networks saved in the camera's own Wi-Fi menu. Host key: " HOSTKEY " (made once).\n"
    "Host name (DHCP, mDNS): the camera's device name (Edit Device Name), letters and digits, the rest '-'.\n"
    "\n"
    "This help text was written by an LLM\n";

int main(int argc, char **argv) {
    if ((argc == 2 || argc == 3) && !strcmp(argv[1], "--run")) { if (argc == 3) ini = argv[2]; return loop(); }
    if (argc == 4 && !strcmp(argv[1], "--mdns")) return mdns(argv[2], argv[3]);
    if (argc == 3 && !strcmp(argv[1], "--ntp")) return ntp(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "--lockstatus")) {
        int w = wlanlock(0), p = chippower();
        printf("lock wrapper: %s\nchip power pin: %s\n", w == 0 ? "in place" : w == 1 ? "not in place (can be put in)" : "can't be put in (something unexpected)",
               p < 0 ? "unknown" : p ? "on" : "off");
        return w < 0;
    }
    if (argc == 4 && !strcmp(argv[1], "--session")) return session(argv[2], argv[3]);
    if (argc == 2 && !strcmp(argv[1], "--airplane")) { int a = airplane(); puts(a < 0 ? "unknown" : a ? "on" : "off"); return 0; }
    if (argc == 2 && !strcmp(argv[1], "--down")) {
        orphans();
        st.on = st.mods = st.ifup = st.power = 1;
        char *m = readfile("/proc/1/mounts", 0);
        st.flag = !(m && strstr(m, " /tmp_network ")) && wlanflag() == 1;  /* Sony's flag too, if set, unless one of its sessions runs */
        free(m);
        char *h = readfile(HOTPLUG, 0);
        snprintf(st.hotplug, sizeof st.hotplug, "%s", h && strstr(h, FWLOADER) ? "\n" : h ? h : "\n");
        free(h);
        down();
        return 0;
    }
    fputs(usage, argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) ? stdout : stderr);
    return argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) ? 0 : 2;
}
