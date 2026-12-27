/* updown.c: bringing our Wi-Fi up and taking it down (see a7ssh.c). */
#include "a7ssh.h"

/* ---- up and down ---- */
/* Sony's suspend step seen (by nap() during a bring-up, or by the loop): everything goes down at once */
int susp;
int nap(int ms) {
    for (int t = 0; t < ms; t += 50) {
        if (offsoon()) { susp = 1; return -1; }
        msleep(50);
    }
    return susp ? -1 : 0;
}
struct state st;
int logfd = -1;

/* Dropbear's sessions: its processes other than the listener (one per connection, from before the login on) */
int sessions(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    size_t n = strlen(DROPBEAR);
    int k = 0;
    while ((e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0]) || atoi(e->d_name) == st.sshd) continue;
        char p[64], c[256];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t r = read(fd, c, sizeof c - 1);
        close(fd);
        if (r > 0 && (size_t)r > n && !memcmp(c, DROPBEAR, n) && !c[n]) k++;
    }
    closedir(d);
    return k;
}
/* the camera stays on while sessions are open: APO/NO, after the last one APO/SPECIAL (what Sony's launcher sends:
 * the menu setting in shooting mode, 1 minute in menus and apps), into APO for the app, which sends it to Sony's
 * DAConnectionManagerService (and NO again every 5 s, as an app started meanwhile sends SPECIAL). Dropbear's -I
 * ends forgotten sessions, so NO doesn't stay */
static int apono;
void apo(int hold) {
    if (hold == apono) return;
    apono = hold;
    if (!writefile(APO ".t", hold ? "APO/NO\n" : "APO/SPECIAL\n", 0644)) rename(APO ".t", APO);
    if (logfd >= 0) dprintf(logfd, "a7ssh: %s\n", hold ? "sessions open: auto power-off held off" : "no sessions: auto power-off as Sony has it");
}
/* the battery level ("95%") into BATT for the shell's prompt, every 30 s while sessions are open: from Android's
 * BatteryService (dumpsys battery, ~0.1 s), which asks im.elf; Linux has no battery driver here. In a child of its
 * own (killed after 10 s), so a slow answer never holds up the loop */
void battery(int want) {
    static pid_t pid;
    static double at;
    if (pid > 0 && waitpid(pid, 0, WNOHANG) != 0) pid = 0;
    if (pid > 0 || !want || (at && mono() - at < 30)) return;
    at = mono();
    pid = fork();
    if (pid) return;
    alarm(10);
    int pf[2];
    if (pipe(pf)) _exit(1);
    pid_t d = fork();
    if (!d) {
        int nul = open("/dev/null", O_WRONLY);
        dup2(pf[1], 1);
        if (nul >= 0) dup2(nul, 2);
        close(pf[0]); close(pf[1]);
        char *env[] = {"ANDROID_ROOT=/system", "ANDROID_DATA=/data", "LD_LIBRARY_PATH=/system/lib", 0};
        if (!chroot("/android") && !chdir("/")) execle("/system/bin/dumpsys", "dumpsys", "battery", (char *)0, env);
        _exit(127);
    }
    close(pf[1]);
    char b[2048], *l;
    size_t n = 0;
    ssize_t r;
    while (n < sizeof b - 1 && (r = read(pf[0], b + n, sizeof b - 1 - n)) > 0) n += r;
    b[n] = 0;
    if (d > 0) waitpid(d, 0, 0);
    int v;
    if ((l = strstr(b, "level:")) && sscanf(l + 6, "%d", &v) == 1 && v >= 0 && v <= 100) {
        char t[16];
        snprintf(t, sizeof t, "%d%%\n", v);
        if (!writefile(BATT ".t", t, 0644)) rename(BATT ".t", BATT);
    }
    _exit(0);
}
/* FAST: a suspend is coming (some 0.5 s left): no polite stops, no waits (150 ms for the lock at most) */
void down2(int fast) {
    apo(0);
    st.aside = 0;
    if (!st.on) return;
    if (st.conn) { st.conn = 0; if (!fast) toast("WiFi off"); }    /* fast: the camera is about to sleep anyway */
    st.addrat = 0; st.assoc = 0; st.ssid[0] = 0;
    wpaclose();
    /* the lock: not while Sony's start or stop runs. FAST (a suspend coming) waits 150 ms at most, then goes on
     * anyway; otherwise 5 s. Sony's stop may have taken ours down meanwhile: then only our programs are left. */
    if (wlock(fast ? 150 : 5000) && logfd >= 0) dprintf(logfd, "a7ssh: down without the lock\n");
    if (!fast && gone()) { forget(); wunlock(); return; }
    /* Sony's flag back first: from here on its startWlan loads the drivers again, and its suspend step doesn't
     * take them down at the same time as we do */
    if (st.flag) { setwlanflag(1, 0); st.flag = 0; }
    if (fast) {
        if (st.sshd > 0) { kill(-st.sshd, SIGKILL); waitpid(st.sshd, 0, 0); st.sshd = 0; }
        if (st.mdns > 0) { kill(-st.mdns, SIGKILL); waitpid(st.mdns, 0, 0); st.mdns = 0; }
        if (st.ntp > 0) { kill(-st.ntp, SIGKILL); waitpid(st.ntp, 0, 0); st.ntp = 0; }
        killall(DROPBEAR);
        if (st.wpa > 0) { kill(-st.wpa, SIGKILL); waitpid(st.wpa, 0, 0); st.wpa = 0; }
        if (st.pumpc > 0) { kill(st.pumpc, SIGKILL); waitpid(st.pumpc, 0, 0); }
        if (st.pumpd > 0) kill(st.pumpd, SIGKILL);
    } else {
        if (st.pumpc > 0) { kill(st.pumpc, SIGTERM); waitpid(st.pumpc, 0, 0); }
        stop(&st.mdns);                                 /* its goodbye, while the network is still there */
        stop(&st.ntp);
        stop(&st.sshd);
        killall(DROPBEAR);
        if (st.ifup) { char *a[] = {"/usr/sbin/pump", "-i", IFACE, "-k", 0}; run(a); }
        stop(&st.wpa);
    }
    st.pumpd = st.pumpc = 0;
    if (st.ifup) ifflags(0, IFF_UP);
    st.ifup = 0;
    if (!fast) msleep(200);
    int bad = 0;
    if (fast) {                    /* only what a suspend can't stand; the rest when half is seen (the loop) */
        if (st.mods && loaded("ath6kl_sdio") && rmmod("ath6kl_sdio")) bad = 1;
        if (st.power && poweroff()) bad = 1;
        st.power = 0;
        st.half = 1;
        wunlock();
        if (bad) status("error down: driver or power left");
        return;
    }
    for (int i = 3; st.mods && i >= 0; i--) if (rmmod(mods[i])) bad = 1;   /* only ours: never Sony's */
    if (st.mods) writefile(HOTPLUG, st.hotplug, 0644);
    st.mods = 0;
    if (st.power && poweroff()) bad = 1;
    st.power = 0;
    if (st.oldhost[0]) sethostname(st.oldhost, strlen(st.oldhost));
    st.oldhost[0] = 0;
    rmdir(WORK "/ctrl"); unlink(WORK "/wpa.conf"); rmdir(WORK);
    st.on = st.half = st.link = 0;
    wunlock();
    if (bad) status("error down: drivers or power left");
}
void down(void) { down2(0); }
/* Sony's stopWlan took our Wi-Fi down at the end of one of its functions (interfaces, drivers, power, its flag):
 * only our own programs and state are left to clean up */
/* Sony's stopWlan clears its flag as its last step, and only our own way down clears it otherwise (st.flag first):
 * so the flag at 0 while we had set it, and our driver or interface gone, is Sony's doing. (Not ath6kl_sdio gone
 * alone: our suspend teardown unloads that one first, and the rest must still go.) */
int gone(void) { return st.on && st.mods && st.flag && wlanflag() == 0 && (!loaded("ath6kl_sdio") || !if_nametoindex(IFACE)); }
/* a dead loop's programs: wpa_supplicant, pump (its socket was in that loop's namespace), the mDNS responder,
 * Dropbear */
void orphans(void) {
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0]) || atoi(e->d_name) == getpid()) continue;
        char p[64];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        size_t n;
        char *c = readfile(p, &n);
        if (!c) continue;
        for (size_t i = 0; i + 1 < n; i++) if (!c[i]) c[i] = ' ';
        if (strstr(c, WORK "/wpa.conf") || !strncmp(c, SELF " --mdns ", sizeof SELF " --mdns " - 1) ||
            !strncmp(c, SELF " --ntp ", sizeof SELF " --ntp " - 1) || !strncmp(c, "ntpd -q -n -p ", 14) ||
            (!strncmp(c, "/usr/sbin/pump -i " IFACE " -h", sizeof "/usr/sbin/pump -i " IFACE " -h" - 1) && !strstr(c, "netconf")))
            kill(atoi(e->d_name), SIGTERM);
        free(c);
    }
    if (d) closedir(d);
    msleep(500);
    killall(DROPBEAR);
}
/* drivers or the chip's power left behind by a loop of ours that died (killed half-way down, or while up) while
 * Sony's Wi-Fi isn't in use (no /tmp_network, which Sony mounts before its start and keeps for the whole session,
 * no process of its): after 10 s of that (Sony's staged start goes through such a state for a moment) the dead
 * loop's programs stopped, its drivers unloaded, the chip switched off and Sony's flag cleared (a loop killed
 * while up left it set), under the lock. 1 if it did. */
int leftovers(void) {
    static double since;
    int any = chippower() == 1;
    for (int i = 0; i < 4 && !any; i++) any = loaded(mods[i]);
    char *m = readfile("/proc/1/mounts", 0);
    int tmpnet = m && strstr(m, " /tmp_network ");
    free(m);
    if (st.on || !any || tmpnet || wlanflag() < 0 || sonywifiprocs()) { since = 0; return 0; }
    if (!since) { since = mono(); return 0; }
    if (mono() - since < 10) return 0;
    since = 0;
    if (wlock(3000)) return 0;
    m = readfile("/proc/1/mounts", 0);
    tmpnet = m && strstr(m, " /tmp_network ");
    free(m);
    int did = 0;
    if (!tmpnet && wlanflag() >= 0 && !sonywifiprocs()) {
        int bad = 0;
        orphans();
        for (int i = 3; i >= 0; i--) if (loaded(mods[i]) && rmmod(mods[i])) bad = 1;
        if (poweroff()) bad = 1;
        if (wlanflag() == 1 && setwlanflag(1, 0)) bad = 1;
        if (logfd >= 0) dprintf(logfd, "a7ssh: Wi-Fi drivers left behind by an earlier loop: unloaded%s\n", bad ? " (not all)" : "");
        did = 1;
    }
    wunlock();
    return did;
}
void forget(void) {
    wpaclose();
    st.aside = 0;
    st.assoc = st.conn = 0; st.ssid[0] = 0;
    if (st.pumpc > 0) { kill(st.pumpc, SIGTERM); waitpid(st.pumpc, 0, 0); }
    if (st.pumpd > 0) kill(st.pumpd, SIGTERM);
    stop(&st.mdns);
    stop(&st.ntp);
    stop(&st.sshd);
    killall(DROPBEAR);
    stop(&st.wpa);
    st.pumpd = st.pumpc = 0;
    if (st.mods) writefile(HOTPLUG, st.hotplug, 0644);
    if (st.oldhost[0]) sethostname(st.oldhost, strlen(st.oldhost));
    st.oldhost[0] = 0;
    rmdir(WORK "/ctrl"); unlink(WORK "/wpa.conf"); rmdir(WORK);
    if (st.flag) setwlanflag(1, 0);    /* Sony's stopWlan clears it; if something else took ours down, we do */
    st.on = st.half = st.mods = st.ifup = st.power = st.flag = st.link = 0;
    if (logfd >= 0) dprintf(logfd, "a7ssh: Sony's Wi-Fi took ours down\n");
}
/* pump's daemon (it forks off on its own): its pid, for a fast stop */
/* the host name: the camera's device name (Edit Device Name; liba7devname) as one DNS label:
 * letters and digits as they are, every run of anything else one '-', none at either end, at most 63 */
static void hostname(char *out, size_t n) {
    char raw[128] = "";
    int fd[2];
    if (!pipe(fd)) {
        char *a[] = {DEVNAME, 0};
        pid_t p = spawn(a, fd[1]);
        close(fd[1]);
        ssize_t k, got = 0;
        while (got < (ssize_t)sizeof raw - 1 && (k = read(fd[0], raw + got, sizeof raw - 1 - got)) > 0) got += k;
        close(fd[0]);
        int ws;
        if (p < 0 || waitpid(p, &ws, 0) != p || !WIFEXITED(ws) || WEXITSTATUS(ws)) got = 0;
        raw[got] = 0;
    }
    size_t j = 0;
    for (const char *c = raw; *c && *c != '\n' && j + 1 < n && j < 63; c++) {
        if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9')) out[j++] = *c;
        else if (j && out[j - 1] != '-') out[j++] = '-';
    }
    while (j && out[j - 1] == '-') j--;
    out[j] = 0;
    if (!j) snprintf(out, n, "ILCE-7M2");
}
pid_t pumpdaemon(void) {
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    pid_t r = 0;
    while (!r && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], c[64];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t n = read(fd, c, sizeof c - 1);
        close(fd);
        if (n > 0) { c[n] = 0; for (ssize_t i = 0; i < n; i++) if (!c[i]) c[i] = ' '; }
        if (n > 0 && !strncmp(c, "/usr/sbin/pump -i " IFACE " -h", sizeof "/usr/sbin/pump -i " IFACE " -h" - 1)) r = atoi(e->d_name);
    }
    closedir(d);
    return r;
}
/* the chip and the drivers; on any failure everything goes down again (never drivers without power) */
int up(void) {
    if (st.on) return 0;
    if (st.failat && time(0) - st.failat < 60) return -1;     /* after a failure: a minute before the next try */
    st.failat = time(0);
    st.on = 1;
    if (!boardok()) { down(); status("error unknown board"); return -1; }
    if (wpaconf() <= 0) { down(); status("error no saved networks"); return -1; }
    /* the lock first (Sony's start and stop wait for it), then a fresh look: Sony may have started since the loop
     * looked, or be half-way through its staged start (the chip on, no driver yet) */
    int busy = wlock(3000) || sonywifi(0, 1) || chippower() != 0;
    if (busy) { wunlock(); st.on = 0; st.failat = 0; status("waiting sony"); return -1; }
    int fl = wlanflag();                       /* 1: Sony's Wi-Fi thinks it is on */
    if (fl == 1) {
        /* Sony sets it only once its drivers are loaded, under the lock, and none are: a flag left set by a loop
         * of ours that died (killed, say), which would make Sony's next Wi-Fi function skip its start and fail.
         * Cleared; the next round starts. */
        if (!setwlanflag(1, 0) && logfd >= 0) dprintf(logfd, "a7ssh: Sony's Wi-Fi flag was left set, cleared\n");
        wunlock(); st.on = 0; st.failat = 0; status("waiting sony"); return -1;
    }
    if (fl < 0) { down(); status("error libWlanResource"); return -1; }
    if (poweron()) { down(); status("error power on"); return -1; }
    st.power = 1;
    if (nap(0)) { down2(1); return -1; }
    char *h = readfile(HOTPLUG, 0);
    snprintf(st.hotplug, sizeof st.hotplug, "%s", h ? h : "\n");
    free(h);
    writefile(HOTPLUG, FWLOADER "\n", 0644);
    st.mods = 1;
    for (int i = 0; i < 4; i++) {
        if (insmod(mods[i], i == 3 ? "ath6kl_p2p=1" : "")) { down(); status("error insmod %s: %s", mods[i], strerror(errno)); return -1; }
        if (nap(0)) { down2(1); return -1; }
    }
    for (int i = 0; i < 100 && ifflags(0, 0) < 0; i++) if (nap(100)) break;
    writefile(HOTPLUG, st.hotplug, 0644);
    if (susp) { down2(1); return -1; }
    if (ifflags(IFF_UP, 0) < 0) { down(); status("error no " IFACE); return -1; }
    st.ifup = 1;
    if (!if_nametoindex("ath1") && addiface(IFACE, "ath1")) { down(); status("error no ath1"); return -1; }
    st.ps = powersave_off(IFACE);
    powersave_off("ath1");
    /* from now on Sony's startWlan finds Wi-Fi started and uses ours (see sony.c) */
    if (setwlanflag(0, 1)) { down(); status("error libWlanResource flag"); return -1; }
    st.flag = 1;
    wunlock();                                 /* Sony's start, waiting for the lock, now finds ours up */
    hostname(st.host, sizeof st.host);
    gethostname(st.oldhost, sizeof st.oldhost - 1);
    sethostname(st.host, strlen(st.host));
    char *a[] = {"/usr/bin/wpa_supplicant", "-Dnl80211", "-i" IFACE, "-c" WORK "/wpa.conf", 0};
    st.wpa = spawn(a, -1);
    st.pumpat = st.sshdat = st.mdnsat = st.failat = st.ntpat = 0;
    st.ntptries = st.ntpdone = 0;                  /* the time: once per connection */
    st.evfd = -1; st.evpid = 0; st.assoc = st.conn = 0; st.ssid[0] = 0;
    return 0;
}
