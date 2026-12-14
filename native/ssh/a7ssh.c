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
 * Everything runs in a mount namespace of its own: /etc there is a RAM copy with a root account (the camera's
 * /etc has no passwd, which Dropbear and sftp-server need) and root's authorized_keys, and /tmp_network (where
 * pump keeps its socket, as with Sony) is RAM too. Outside, nothing changes but the network itself, the host
 * name, the host key (/android/data/ssh, flash, made once) and the status file.
 *
 * Airplane mode: the live state is a u32 in im.elf, in libInfraAirplaneMode.so's .bss (0x99c4), read through
 * /proc/PID/mem. Android's own setting only follows when an Android app opens.
 * Sony's Wi-Fi functions while ours runs: each one calls libWlanResource's startWlan first, which powers the chip
 * and loads the drivers; with ours loaded that insmod fails (EEXIST), Sony calls it a "System Error" and switches
 * off, writing its settings to flash on the way (the boot loop of 2026-12-06 came from such a write cut short).
 * Display MAC Address does it too, and nothing in Sony's UI stops it (no inhibit check). So: startWlan and stopWlan
 * both look at a flag first, libWlanResource.so .bss 0xfcc2 ("Wi-Fi started", in im.elf): startWlan returns at once
 * when it is set, stopWlan returns at once when it isn't, and otherwise deletes ath1 and ath0, unloads the drivers,
 * switches the chip off, tells the rest of Sony's software and clears the flag. While ours is up the loop sets it
 * (through /proc/PID/mem, one byte, only from 0 to 1, read back): Sony's functions then use our interfaces as they
 * are, and at their end Sony's stopWlan takes our Wi-Fi down the proper way. The loop sees the drivers or ath0
 * gone, cleans up its own programs, waits until Sony's Wi-Fi is no longer in use (its /tmp_network, its processes,
 * any of the drivers still loaded) and comes up again. For that stopWlan, ours has ath1 like Sony's (created over
 * nl80211). Our own way down clears the flag first. Tested on the ILCE-6000 emulator (its libWlanResource has the
 * flag at 0x17440): Display MAC Address, Access Point Set., WPS Push, Send to Smartphone, View on TV, airplane mode.
 * The lock: the flag alone left a gap. Sony's start is check-then-load, and so was ours: leaving a Wi-Fi screen
 * and opening one again within about a second (Sony idle for ~0.8 s in between) could start both at once. One
 * insmod then fails: Sony's gave a System Error (reproduced on the emulator), ours, unloading what Sony was
 * loading, a kernel oops and a watchdog reset (on the camera, 2026-12-11). Sony has no lock of its own: its normal
 * start and stop run on whichever UI thread asks (a sync callback on queue 0xa583f7), its staged start (power,
 * drivers, init in separate messages) on its own thread. So, at loop start, a wrapper (native/ssh/wlanlock.S, 244
 * bytes) goes into the unused tail of libWlanResource.so's code mapping in im.elf, and the GOT entries of
 * startWlan, stopWlan, wifiPowerOn, loadHostDrivers, initializeWlan and finalizeWlan (all of them called through
 * the GOT, only from inside the library) point at it: each then runs under flock(LOCK_EX) on the library's file,
 * re-entrant per thread (the owner's tid in the word after .bss). The loop takes the same flock around its own
 * bring-up (looking at Sony's Wi-Fi again under it, the chip's power pin too) until the flag is set, and around its
 * way down from clearing the flag to the power off; and only ever unloads drivers it loaded. Everything is checked
 * before writing (the file's hash, the code in memory, the tail and the word as the file has them, the GOT entries
 * unresolved or resolved), and again every round; without the lock in place there is no Wi-Fi. Tested on the
 * emulator (its library at other offsets): the race that gave the System Error at once, 16 times without a fault.
 * Leftovers: "Sony took ours down" (gone) is the flag back at 0 while we had set it, never just a driver missing
 * (our own suspend teardown unloads ath6kl_sdio first; taking that for Sony's doing once left the other drivers
 * loaded, and Sony's next start ended in a System Error). And drivers, chip power or a set flag that a dead loop
 * left behind, with no Sony session, are cleaned up after 10 s (leftovers).
 * The earlier way, Sony's "Wi-Fi resource busy" inhibit factor 0x69f, is gone: Display MAC Address ignored it, and
 * Send to Smartphone hung at "Accessing..." behind it.
 * Suspend (the camera switched off, warm; also its automatic power off, an empty battery ...): it must not happen
 * with our Wi-Fi up (with ath6kl loaded the UI hangs after the resume, cold boot needed; with ath6kl_sdio unloaded
 * and the chip off, mmcioWrapper, mmc_core and cfg80211 still loaded, it resumes fine). The warning: the camera
 * UI logs why it switches off ("[M_ROOT] setCautionOffFactor() OffFactor : OFF_BY_KEY", OFF_BY_APO1, ...) into
 * Sony's debug print buffer, a 32 KB ring in RAM (address and size in /proc/osal/ulogio), some 7 ms after the
 * switch and about 2 s before everything is frozen. The loop reads that buffer through /dev/mem every 150 ms (a
 * cached mapping: uncached reads are slow; the ring holds ~1.5 s of the UI's busiest logging; with every 50 ms the
 * loop as a whole took ~4.5 % of a core, 2026-12-13) and
 * then takes Wi-Fi down at once: first what a suspend can't stand (~150 ms: the programs killed, ath6kl_sdio
 * unloaded, the chip's power off; the freezer can catch a process between two system calls, so that part goes
 * first), then the rest (~0.4 s, mostly Sony's mmc_hwip_system_off in mmcioWrapper's unload). Up again only 10 s
 * (awake: the clocks stop during a suspend) later. (Sony's own Wi-Fi suspend step, wlanResource_sus, also sets a
 * flag, libWlanResource.so .bss 0xfcc3, checked as well; but only ~0.55 s before the freeze, and with our Wi-Fi up
 * it wasn't seen at all.) SIGUSR1 does the same teardown as a test and logs how long it took.
 *
 * Shells get BusyBox 1.38 (libbusybox.so, every applet) next to the camera's own busybox 1.13, which lacks a lot
 * (head, tr, cut, od, setsid ...): the loop puts a link per applet in /etc/bin (RAM, its namespace, so sessions see
 * it too), except for names the camera has as a program of its own (not a link to its busybox): those stay Sony's
 * (procps top and ps among them, better than BusyBox's). They use ncurses, and the camera only has the "linux"
 * terminal description: a session whose TERM the camera doesn't know (xterm-256color, say) gets TERM=linux.
 * A shell session's PATH has /etc/bin first, and its shell (also for ssh HOST COMMAND) is 1.38's ash. Every session
 * (sftp too) gets TZ, the camera's time zone as the app wrote it from A7HACKS.INI's timezone (TZFILE).
 *
 * The time: once per connection (once there is DNS: pump writes the DHCP server's to our RAM /etc/resolv.conf), the
 * loop runs "liba7ssh.so --ntp SERVER" (INI ntp, default pool.ntp.org). The camera keeps its time in its own
 * clock driver (udate, /proc/udm/udate), not in Linux's clock, and only the app can set it (Sony's TimeUtil, in
 * Java). So the child sets Linux's clock to the camera's, at the driver's tick (to ~10 ms), and runs BusyBox's
 * "ntpd -d -q": that steps Linux's clock when it is more than 1 s off and leaves it alone otherwise (no slewing,
 * it quits either way); -d prints each reply's offset, also when it doesn't step. The quickest reply's offset is
 * the camera clock's error (to a few ms plus half the network's round trip); the answer goes to
 * /android/dev/a7hacks.nt for the app, which corrects the camera's clock from 0.1 s on (setting it is good to
 * ~15 ms), and logs its drift:
 *   ntp step +SECONDS SERVER MONO | ntp same +SECONDS SERVER MONO | ntp error WHAT
 * (SECONDS: what the camera's clock must move, MONO: CLOCK_MONOTONIC in ms when measured). No answer: two more
 * tries a minute apart, then not until the next connection.
 *
 * Sessions: every key in authorized_keys has the forced command "liba7ssh.so --session SFTP SHELL" (the modes from
 * the INI, off, ro or rw). Dropbear passes what the client asked for in SSH_ORIGINAL_COMMAND: sftp-server's path
 * for the sftp subsystem, "" for a shell, the command otherwise. Off refuses. Ro first gives the session a mount
 * namespace of its own in which every writable mount that keeps data (the card's FuFsys, the flash file systems,
 * Sony's RAM disks ram8/ram9 that it saves to flash) is read-only; only proc, sysfs, devpts, tmpfs and cgroup stay
 * writable. That is a bind remount, so it changes nothing outside the session, and a root shell can undo it: it
 * guards against mistakes, it doesn't lock anyone out. A read-only sftp also gets sftp-server -R.
 *
 * mDNS: while up, the loop runs "liba7ssh.so --mdns HOST PORT" as a child (stopped with Dropbear, so on every way
 * down): a small responder on ath0 only, IPv4 and IPv6, for HOST.local (A, AAAA: the addresses as they are at each
 * answer) and the services _ssh._tcp and _sftp-ssh._tcp (PTR, SRV, TXT, and in _services._dns-sd._udp), so file
 * managers find the camera. It announces twice at start and when the addresses change, says goodbye (TTL 0) when
 * stopped, answers plain resolvers (source port not 5353) by unicast. No probing for name conflicts: HOST is the
 * camera's device name, which the owner picked.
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
#define _GNU_SOURCE
#include <ctype.h>
#include <poll.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/netlink.h>

#define LIBDIR "/android/data/lib/nl.peetz0r.a7hacks/lib/"
#define DROPBEAR LIBDIR "libdropbear.so"
#define SFTPSERVER LIBDIR "libsftpserver.so"
#define SELF LIBDIR "liba7ssh.so"
#define DEVNAME LIBDIR "liba7devname.so"           /* prints the camera's device name (native/ssh/devname.c) */
#define BUSYBOX LIBDIR "libbusybox.so"             /* BusyBox 1.38, every applet (native/busybox) */
#define APPLETS "/etc/bin"                          /* its applets as links, in the loop's namespace (see applets) */
#define SYSPATH "/sbin:/usr/sbin:/bin:/usr/bin"     /* the camera's own, as Dropbear sets it (localoptions.h) */
#define INI "/android/storage/sdcard0/A7HACKS.INI"
#define STATUS "/android/dev/a7hacks.sh"
#define LOG "/android/dev/a7hacks.sh.log"
#define WORK "/android/dev/a7hacks.sh.d"          /* wpa_supplicant's configuration and control socket */
#define HOSTKEY "/android/data/ssh/dropbear_ed25519_host_key"
#define NETWORKS "/android/data/system/wpa_supplicant.conf"
#define KMOD "/usr/kmod/"
#define HOTPLUG "/proc/sys/kernel/hotplug"
#define FWLOADER "/usr/bin/compat_firmware.sh"
#define IFACE "ath0"
#define UDATE "/proc/udm/udate"                    /* the camera's own clock (see ntp) */
#define TZFILE "/android/mnt/wv_cache/a7hacks-tz"   /* the time zone as a POSIX TZ string, from the app (SummerTime) */
#define TOAST "/android/dev/a7hacks.tt"            /* a toast for the OSD loop (see toast) */
#define APO "/android/dev/a7hacks-apo"           /* Sony's auto power-off mode, for the app to send (see apo) */
#define BATT "/android/dev/a7hacks.bt"           /* the battery level for the shell's prompt (see battery) */
#define NTPFILE "/android/dev/a7hacks.nt"          /* the time check's answer, for the app (see ntp) */

/* ---- settings: A7HACKS.INI [ssh] ---- */
#define MAXKEYS 16
static struct {
    int enabled, sftp, shell, port;     /* sftp, shell: OFF, RO or RW */
    char listen[64], ntp[128];          /* ntp: a server's name or address, "" for off */
    char *keys[MAXKEYS];
    int nkeys;
} cfg;

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}
enum { OFF, RO, RW };
static const char *const modes[] = {"off", "ro", "rw"};
static int mode(const char *v, int def) {
    for (int i = OFF; i <= RW; i++) if (!strcasecmp(v, modes[i])) return i;
    return def;
}
static int onoff(const char *v, int def) {
    if (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1")) return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcmp(v, "0")) return 0;
    return def;
}
/* the [ssh] section; as the app reads the rest: a # starts a comment anywhere, keys in any case */
static const char *ini = INI;
static void readcfg(void) {
    for (int i = 0; i < cfg.nkeys; i++) free(cfg.keys[i]);
    memset(&cfg, 0, sizeof cfg);
    cfg.sftp = RO; cfg.shell = OFF; cfg.port = 22;
    strcpy(cfg.listen, "any");
    strcpy(cfg.ntp, "pool.ntp.org");
    FILE *f = fopen(ini, "r");
    if (!f) return;
    char line[2048];
    int in = 0;
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#');
        if (h) *h = 0;
        char *l = trim(line);
        if (*l == '[') { char *e = strchr(l, ']'); if (e) { *e = 0; in = !strcasecmp(trim(l + 1), "ssh"); } continue; }
        char *eq = strchr(l, '=');
        if (!in || !eq) continue;
        *eq = 0;
        char *k = trim(l), *v = trim(eq + 1);
        if (!strcasecmp(k, "enabled")) cfg.enabled = onoff(v, 0);
        else if (!strcasecmp(k, "sftp")) cfg.sftp = mode(v, RO);
        else if (!strcasecmp(k, "shell")) cfg.shell = mode(v, OFF);
        else if (!strcasecmp(k, "port")) { int p = atoi(v); if (p > 0 && p < 65536) cfg.port = p; }
        else if (!strcasecmp(k, "listen") && *v && strlen(v) < sizeof cfg.listen) strcpy(cfg.listen, v);
        else if (!strcasecmp(k, "ntp") && strlen(v) < sizeof cfg.ntp) {
            int ok = *v && *v != '-';                /* a name or an address: no option for ntpd */
            for (const char *c = v; ok && *c; c++) ok = isalnum((unsigned char)*c) || strchr(".-:_[]", *c);
            if (!strcasecmp(v, "off")) cfg.ntp[0] = 0;
            else if (ok) strcpy(cfg.ntp, v);
        }
        else if (!strcasecmp(k, "key") && *v && cfg.nkeys < MAXKEYS && !strchr(v, '"')) cfg.keys[cfg.nkeys++] = strdup(v);
    }
    fclose(f);
}

/* ---- small helpers ---- */
static void status(const char *fmt, ...) {
    static char last[256];
    char s[256];
    va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof s, fmt, ap); va_end(ap);
    if (!strcmp(s, last)) return;
    strcpy(last, s);
    FILE *f = fopen(STATUS ".t", "w");
    if (!f) return;
    fprintf(f, "%s\n", s);
    fclose(f);
    rename(STATUS ".t", STATUS);
}
/* toasts: lines on the camera's screen one after the other, drawn by the helper's OSD loop (liba7hacks.so
 * --osd-loop, while A7HACKS.INI's osd is on): in TOAST a line "START END TEXT" each, the times in ms of
 * CLOCK_BOOTTIME (as that loop's clock; it drops what has ended, so toasts written while it doesn't run never show
 * up late). A newer file replaces the lot. N texts, MS[i] ms each. */
static void toasts(int n, char texts[][96], const unsigned *ms) {
    struct timespec t;
    if (clock_gettime(CLOCK_BOOTTIME, &t)) clock_gettime(CLOCK_MONOTONIC, &t);
    unsigned at = (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000);
    FILE *f = fopen(TOAST ".t", "w");
    if (!f) return;
    for (int i = 0; i < n; i++) { fprintf(f, "%u %u %s\n", at, at + ms[i], texts[i]); at += ms[i]; }
    fclose(f);
    rename(TOAST ".t", TOAST);
}
static void toast(const char *text) {
    char t[1][96];
    unsigned ms = 10000;
    snprintf(t[0], sizeof t[0], "%s", text);
    toasts(1, t, &ms);
}
static int writefile(const char *path, const char *data, int mode) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return -1;
    size_t n = strlen(data);
    int r = write(fd, data, n) == (ssize_t)n ? 0 : -1;
    close(fd);
    return r;
}
static char *readfile(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    size_t cap = 4096, n = 0;
    char *b = malloc(cap + 1);
    for (;;) {
        if (n == cap) b = realloc(b, (cap *= 2) + 1);
        ssize_t r = read(fd, b + n, cap - n);
        if (r <= 0) break;
        n += r;
    }
    close(fd);
    b[n] = 0;
    if (len) *len = n;
    return b;
}
static double mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void msleep(int ms) { struct timespec t = {ms / 1000, (ms % 1000) * 1000000L}; while (nanosleep(&t, &t) && errno == EINTR); }

/* ---- im.elf: airplane mode, the Wi-Fi board ---- */
/* is PID im.elf (its /proc/PID/stat says so)? */
static int isimelf(int pid) {
    char p[64], b[64];
    snprintf(p, sizeof p, "/proc/%d/stat", pid);
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return 0;
    b[n] = 0;
    char *s = strchr(b, '(');
    return s && !strncmp(s, "(im.elf)", 8);
}
/* im.elf's pid: the one found before while it still is im.elf (one small read), else a search through /proc */
static int imelf(void) {
    static int known = -1;
    if (known > 0 && isimelf(known)) return known;
    known = -1;
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *e;
    int pid = -1;
    while ((e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], b[128];
        snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t n = read(fd, b, sizeof b - 1);
        close(fd);
        if (n <= 0) continue;
        b[n] = 0;
        char *s = strchr(b, '(');
        if (s && !strncmp(s, "(im.elf)", 8)) { pid = atoi(e->d_name); break; }
    }
    closedir(d);
    return known = pid;
}
/* where library LIB starts in process PID (its first mapping), if it is the file of SIZE bytes we know */
static unsigned long libbase(int pid, const char *lib, long size) {
    struct stat st;
    char path[128];
    snprintf(path, sizeof path, "/usr/lib/%s", lib);
    if (stat(path, &st) || st.st_size != size) return 0;
    snprintf(path, sizeof path, "/proc/%d/maps", pid);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    unsigned long base = 0;
    while (fgets(line, sizeof line, f))
        if (strstr(line, lib)) { base = strtoul(line, 0, 16); break; }
    fclose(f);
    return base;
}
static int peek(int pid, unsigned long addr, void *buf, size_t n) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/mem", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int r = pread(fd, buf, n, addr) == (ssize_t)n ? 0 : -1;
    close(fd);
    return r;
}
/* 1 on, 0 off, -1 unknown (then the service stays down) */
static int airplane(void) {
    static int bpid = -1;
    static unsigned long b;
    int pid = imelf();
    if (pid < 0) return -1;
    if (pid != bpid || !b) { b = libbase(pid, "libInfraAirplaneMode.so", 7912); bpid = pid; }
    uint32_t v;
    if (!b || peek(pid, b + 0x99c4, &v, 4)) return -1;
    return v == 0 ? 0 : v == 1 ? 1 : -1;
}
/* Sony's Wi-Fi suspend step under way (its "suspending" flag, see above): 1, 0, or -1 unknown. The file and the
 * address are kept between calls: it runs every 300 ms (every 2nd look of the loop's). */
static int suspending(void) {
    static int fd = -1, fpid = -1;
    static unsigned long addr;
    int pid = imelf();
    if (pid < 0) return -1;
    if (pid != fpid || fd < 0) {
        if (fd >= 0) close(fd);
        char path[64];
        snprintf(path, sizeof path, "/proc/%d/mem", pid);
        unsigned long b = libbase(pid, "libWlanResource.so", 33116);
        fd = b ? open(path, O_RDONLY) : -1;
        addr = b + 0xfcc3;
        fpid = pid;
        if (fd < 0) return -1;
    }
    uint8_t f;
    if (pread(fd, &f, 1, addr) != 1) { close(fd); fd = -1; return -1; }
    return f == 1;
}
/* the board type (5) and channel (1) libWlanResource.so has; anything else and we don't touch the pins */
static int boardok(void) {
    int pid = imelf();
    if (pid < 0) return 0;
    unsigned long b = libbase(pid, "libWlanResource.so", 33116);
    uint8_t ch, type;
    if (!b || peek(pid, b + 0xfc01, &ch, 1) || peek(pid, b + 0xfcc5, &type, 1)) return 0;
    return ch == 1 && type == 5;
}

/* ---- Sony's "Wi-Fi started" flag (see the top) ---- */
#define WLAN_STARTED 0xfcc2
/* the flag's value (0 or 1), or -1 if it can't be read or isn't 0/1 */
static int wlanflag(void) {
    int pid = imelf();
    unsigned long b = pid > 0 ? libbase(pid, "libWlanResource.so", 33116) : 0;
    uint8_t f;
    if (!b || peek(pid, b + WLAN_STARTED, &f, 1)) return -1;
    return f <= 1 ? f : -1;
}
/* sets the flag from FROM to TO; 0 done, -1 not (it held something else, or can't be written) */
static int setwlanflag(int from, int to) {
    int pid = imelf();
    unsigned long b = pid > 0 ? libbase(pid, "libWlanResource.so", 33116) : 0;
    if (!b) return -1;
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/mem", pid);
    int fd = open(path, O_RDWR);
    if (fd < 0) return -1;
    uint8_t f, t = to;
    int r = -1;
    if (pread(fd, &f, 1, b + WLAN_STARTED) == 1 && f == from && pwrite(fd, &t, 1, b + WLAN_STARTED) == 1 &&
        pread(fd, &f, 1, b + WLAN_STARTED) == 1 && f == to) r = 0;
    close(fd);
    return r;
}

/* ---- a lock between Sony's Wi-Fi start/stop and ours (see the top) ---- */
#define WLANLIB "/usr/lib/libWlanResource.so"
/* native/ssh/wlanlock.S (clang -target armv7a-linux-gnueabi -c, then llvm-objcopy -O binary --only-section=.text) */
static const unsigned char wrapper[] = {
    0xb4, 0xc0, 0x9f, 0xe5, 0x09, 0x00, 0x00, 0xea, 0xb0, 0xc0, 0x9f, 0xe5, 0x07, 0x00, 0x00, 0xea, 0xac, 0xc0,
    0x9f, 0xe5, 0x05, 0x00, 0x00, 0xea, 0xa8, 0xc0, 0x9f, 0xe5, 0x03, 0x00, 0x00, 0xea, 0xa4, 0xc0, 0x9f, 0xe5,
    0x01, 0x00, 0x00, 0xea, 0xa0, 0xc0, 0x9f, 0xe5, 0xff, 0xff, 0xff, 0xea, 0xff, 0x41, 0x2d, 0xe9, 0x0c, 0x80,
    0xa0, 0xe1, 0xe0, 0x70, 0xa0, 0xe3, 0x00, 0x00, 0x00, 0xef, 0x00, 0x60, 0xa0, 0xe1, 0x88, 0x50, 0x9f, 0xe5,
    0x00, 0x40, 0xe0, 0xe3, 0x00, 0x10, 0x95, 0xe5, 0x06, 0x00, 0x51, 0xe1, 0x0d, 0x00, 0x00, 0x0a, 0x78, 0x00,
    0x8f, 0xe2, 0x02, 0x17, 0xa0, 0xe3, 0x05, 0x70, 0xa0, 0xe3, 0x00, 0x00, 0x00, 0xef, 0x00, 0x00, 0x50, 0xe3,
    0x07, 0x00, 0x00, 0xba, 0x00, 0x40, 0xa0, 0xe1, 0x04, 0x00, 0xa0, 0xe1, 0x02, 0x10, 0xa0, 0xe3, 0x8f, 0x70,
    0xa0, 0xe3, 0x00, 0x00, 0x00, 0xef, 0x04, 0x00, 0x70, 0xe3, 0xf9, 0xff, 0xff, 0x0a, 0x00, 0x60, 0x85, 0xe5,
    0x0f, 0x00, 0x9d, 0xe8, 0x38, 0xff, 0x2f, 0xe1, 0x00, 0x00, 0x8d, 0xe5, 0x00, 0x00, 0x54, 0xe3, 0x04, 0x00,
    0x00, 0xba, 0x00, 0x10, 0xa0, 0xe3, 0x00, 0x10, 0x85, 0xe5, 0x04, 0x00, 0xa0, 0xe1, 0x06, 0x70, 0xa0, 0xe3,
    0x00, 0x00, 0x00, 0xef, 0xff, 0x81, 0xbd, 0xe8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x2f, 0x75, 0x73, 0x72, 0x2f, 0x6c, 0x69, 0x62, 0x2f, 0x6c, 0x69, 0x62, 0x57, 0x6c, 0x61, 0x6e, 0x52, 0x65,
    0x73, 0x6f, 0x75, 0x72, 0x63, 0x65, 0x2e, 0x73, 0x6f, 0x00
};
#define WRAP_LIT0 0xbc                      /* six originals (Thumb bit set), then the owner word's address */
#define WRAP_LITOWNER 0xd4
/* libWlanResource.so 4.01: startWlan, stopWlan, wifiPowerOn, loadHostDrivers, initializeWlan, finalizeWlan; their
 * GOT entries; the first PLT entry (where an unresolved GOT entry points); the wrapper's place, in the unused tail of
 * the code mapping (a copy of the start of the data segment, never run or read); the owner word, the zero word right
 * after .bss (the rest of that page holds the section headers, unused once loaded) */
static const uint32_t wl_func[6] = {0x5eb4, 0x59d8, 0x5de4, 0x5410, 0x3d74, 0x41cc};
static const uint32_t wl_got[6] = {0xfa68, 0xfaf8, 0xfb30, 0xfa6c, 0xfad4, 0xfb04};
#define WL_PLT0 0x1ff0
#define WL_CAVE 0x7900
#define WL_OWNER 0xff48
#define WL_FNV 0x3d8bc42f6f4b0e91ULL        /* FNV-1a 64 of the whole file */
/* checks everything and, with APPLY, puts the wrapper in and the six GOT entries on it. 0: in place (now), 1: not
 * (yet: status only), -1: something isn't as expected, nothing written. Written through /proc/PID/mem. */
static int wlanlock(int apply) {
    size_t n;
    unsigned char *file = (unsigned char *)readfile(WLANLIB, &n);
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; file && i < n; i++) h = (h ^ file[i]) * 0x100000001b3ULL;
    int pid = imelf();
    unsigned long b = pid > 0 ? libbase(pid, "libWlanResource.so", 33116) : 0;
    if (!file || n != 33116 || h != WL_FNV || !b || b > 0xffffffffUL - 0x10000) { free(file); return -1; }
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/mem", pid);
    int fd = open(path, O_RDWR | O_CLOEXEC), r = -1;
    unsigned char want[sizeof wrapper], have[sizeof wrapper];
    memcpy(want, wrapper, sizeof want);
    for (int i = 0; i < 6; i++) { uint32_t v = b + wl_func[i] + 1; memcpy(want + WRAP_LIT0 + 4 * i, &v, 4); }
    uint32_t ow = b + WL_OWNER, owner, g[6];
    memcpy(want + WRAP_LITOWNER, &ow, 4);
    int ok = fd >= 0, in = 0, ours = 0;
    for (int i = 0; ok && i < 6; i++) {      /* the code in memory is this file's */
        unsigned char c[16];
        ok = pread(fd, c, 16, b + wl_func[i]) == 16 && !memcmp(c, file + wl_func[i], 16);
    }
    if (ok) ok = pread(fd, have, sizeof have, b + WL_CAVE) == (ssize_t)sizeof have;
    if (ok) { in = !memcmp(have, want, sizeof want); ok = in || !memcmp(have, file + WL_CAVE, sizeof have); }
    if (ok) ok = pread(fd, &owner, 4, b + WL_OWNER) == 4 && (in || !owner);    /* in: a thread's id, or 0 */
    for (int i = 0; ok && i < 6; i++) {
        ok = pread(fd, &g[i], 4, b + wl_got[i]) == 4;
        if (ok && g[i] == b + WL_CAVE + 8 * i) ours++;
        else if (ok) ok = g[i] == b + WL_PLT0 || g[i] == b + wl_func[i] + 1;     /* unresolved or resolved */
    }
    if (ok && in && ours == 6) r = 0;
    else if (ok && !apply) r = 1;
    else if (ok) {
        if (!in && (pwrite(fd, want, sizeof want, b + WL_CAVE) != (ssize_t)sizeof want ||
                    pread(fd, have, sizeof have, b + WL_CAVE) != (ssize_t)sizeof have || memcmp(have, want, sizeof want))) ok = 0;
        for (int i = 0; ok && i < 6; i++) {
            uint32_t v = b + WL_CAVE + 8 * i, back;
            if (g[i] == v) continue;
            ok = pwrite(fd, &v, 4, b + wl_got[i]) == 4 && pread(fd, &back, 4, b + wl_got[i]) == 4 && back == v;
        }
        r = ok ? 0 : -1;
    }
    if (fd >= 0) close(fd);
    free(file);
    return r;
}
/* our side of the lock: flock on the same file. WAITMS: how long to keep trying (in 50 ms steps, the suspend
 * warnings still watched by nap); 0 is one try. 0 got it (or had it), -1 not. */
static int lockfd = -1;
static int nap(int ms);
static int wlock(int waitms) {
    if (lockfd >= 0) return 0;
    int fd = open(WLANLIB, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    for (int t = 0;; t += 50) {
        if (!flock(fd, LOCK_EX | LOCK_NB)) { lockfd = fd; return 0; }
        if (errno != EWOULDBLOCK && errno != EINTR) break;
        if (t >= waitms || (waitms > 200 && nap(50))) break;
        if (waitms <= 200) msleep(50);
    }
    close(fd);
    return -1;
}
static void wunlock(void) { if (lockfd >= 0) { close(lockfd); lockfd = -1; } }
/* the chip's power pin (port 1, pin 4: GPIO block 0xf2910000, port 1's input register at +0x140, bit 4): 1 on,
 * 0 off, -1 unknown. Sony's staged start (wifiPowerOn first, the drivers in a later message) leaves it on with no
 * driver loaded yet. */
static int chippower(void) {
    static volatile uint32_t *gp;
    if (!gp) {
        int fd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
        void *m = fd >= 0 ? mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0xf2910000) : MAP_FAILED;
        if (fd >= 0) close(fd);
        if (m == MAP_FAILED) return -1;
        gp = m;
    }
    return !!(gp[0x140 / 4] & 0x10);
}

/* ---- Sony's own Wi-Fi ---- */
/* its /tmp_network outside our namespace (init's view), any of the Wi-Fi drivers loaded while ours is down (Sony's
 * stopWlan unloads them one by one), or (only with PROCS, every 10 s: a look through all of /proc costs) one of its
 * processes */
static int loaded(const char *name);
static int sonywifiprocs(void);
static int sonywifi(int ours, int procs) {
    static const char *const drv[] = {"cfg80211", "mmc_core", "mmcioWrapper", "ath6kl_sdio"};
    char *m = readfile("/proc/1/mounts", 0);
    int busy = m && strstr(m, " /tmp_network ");
    free(m);
    for (int i = 0; !ours && !busy && i < 4; i++) busy = loaded(drv[i]);
    if (busy) return 1;
    return procs && sonywifiprocs();
}
/* one of Sony's Wi-Fi processes runs (a look through all of /proc) */
static int sonywifiprocs(void) {
    int busy = 0;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    while (!busy && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0]) || atoi(e->d_name) == getpid()) continue;
        char p[64];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        size_t n;
        char *c = readfile(p, &n);
        if (!c) continue;
        for (size_t i = 0; i + 1 < n; i++) if (!c[i]) c[i] = ' ';
        if (strstr(c, "WS_SubProcess") || strstr(c, "/usr/lib/netconf/")) busy = 1;
        free(c);
    }
    closedir(d);
    return busy;
}

/* ---- the chip: /dev/gpio (Sony's libWlanResource, setPortToStartWlan_Stamina / setPortToStopWlan_Stamina) ---- */
struct gpio { uint32_t zero; uint8_t port, p1[3]; uint8_t pin, p2[3]; uint32_t mode; };
#define GPIO_SET 0xc0104702
static const int sdio[6] = {4, 5, 0, 1, 2, 3};   /* port 3: the SDIO lines, channel 1 */
static int gpio(int fd, int port, int pin, int mode) {
    struct gpio g;
    memset(&g, 0, sizeof g);
    g.port = port; g.pin = pin; g.mode = mode;
    return ioctl(fd, GPIO_SET, &g);
}
/* Sony waits 10000 + 1000 units of its timer before the pins and 3000 before the power pin, 1000 when switching
 * off: microseconds, by all appearances (the first tests waited that many milliseconds; nothing changed). Here
 * ten times the microseconds.
 * The power pin (port 1, pin 4) is what Sony's backup store says for this camera (0x00f90365, 0x00f90366). */
static int poweron(void) {
    int fd = open("/dev/gpio", O_RDWR);
    if (fd < 0) return -1;
    int r = 0;
    msleep(110);
    for (int i = 0; i < 6 && !r; i++) r = gpio(fd, 3, sdio[i], i ? 6 : 0xa);
    if (!r) { msleep(30); r = gpio(fd, 1, 4, 9); }
    close(fd);
    return r;
}
static int poweroff(void) {
    int fd = open("/dev/gpio", O_RDWR);
    if (fd < 0) return -1;
    int r = 0;
    for (int i = 0; i < 6; i++) r |= gpio(fd, 3, sdio[i], 5);
    msleep(10);
    r |= gpio(fd, 1, 4, 0x11);
    for (int i = 0; i < 6; i++) r |= gpio(fd, 3, sdio[i], 5);
    close(fd);
    return r;
}

/* ---- the drivers ---- */
static const char *const mods[] = {"cfg80211", "mmc_core", "mmcioWrapper", "ath6kl_sdio"};
static int loaded(const char *name) {
    char *m = readfile("/proc/modules", 0);
    int r = 0;
    if (m) {
        size_t n = strlen(name);
        for (char *l = m; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
            if (!strncmp(l, name, n) && l[n] == ' ') { r = 1; break; }
        free(m);
    }
    return r;
}
static int insmod(const char *name, const char *params) {
    char path[128];
    snprintf(path, sizeof path, KMOD "%s.ko", name);
    size_t n;
    char *b = readfile(path, &n);
    if (!b) return -1;
    int r = syscall(SYS_init_module, b, n, params);
    free(b);
    return r;
}
static int rmmod(const char *name) { return loaded(name) ? syscall(SYS_delete_module, name, O_NONBLOCK) : 0; }

/* ---- the interface ---- */
static int ifflags(int set, int clear) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct ifreq r;
    memset(&r, 0, sizeof r);
    strcpy(r.ifr_name, IFACE);
    int f = ioctl(s, SIOCGIFFLAGS, &r) ? -1 : r.ifr_flags;
    if (f >= 0 && (set || clear)) {
        r.ifr_flags = (f | set) & ~clear;
        if (ioctl(s, SIOCSIFFLAGS, &r)) f = -1;
    }
    close(s);
    return f;
}
static int ipv4(char *out, size_t n) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
    struct ifreq r;
    memset(&r, 0, sizeof r);
    strcpy(r.ifr_name, IFACE);
    int ok = !ioctl(s, SIOCGIFADDR, &r);
    close(s);
    if (ok) inet_ntop(AF_INET, &((struct sockaddr_in *)&r.ifr_addr)->sin_addr, out, n);
    return ok;
}
/* the interface's global IPv6 address, if any (/proc/net/if_inet6: scope 00) */
static int ipv6(char *out, size_t n) {
    FILE *f = fopen("/proc/net/if_inet6", "r");
    if (!f) return 0;
    char hex[33], dev[20];
    unsigned idx, plen, scope, fl;
    int ok = 0;
    while (fscanf(f, "%32s %x %x %x %x %19s", hex, &idx, &plen, &scope, &fl, dev) == 6)
        if (!strcmp(dev, IFACE) && scope == 0) {
            unsigned char a[16];
            for (int i = 0; i < 16; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); a[i] = v; }
            inet_ntop(AF_INET6, a, out, n);
            ok = 1;
            break;
        }
    fclose(f);
    return ok;
}

/* nl80211 over generic netlink, for what Sony does through its iw.so right after loading the driver (startWlan):
 * "iw dev ath0 interface add ath1 type managed" and "iw ath0/ath1 set power_save off". With power saving on, the
 * camera answers pings in ~180 ms instead of a few. ath1 matters for Sony's stopWlan (see the top): it deletes
 * ath1 before ath0 and gives up with "Software Error" if ath1 isn't there. */
#define GENL_ID_CTRL 16
#define CTRL_CMD_GETFAMILY 3
#define CTRL_ATTR_FAMILY_ID 1
#define CTRL_ATTR_FAMILY_NAME 2
#define NL80211_CMD_NEW_INTERFACE 7
#define NL80211_CMD_SET_POWER_SAVE 61
#define NL80211_ATTR_IFINDEX 3
#define NL80211_ATTR_IFNAME 4
#define NL80211_ATTR_IFTYPE 5
#define NL80211_ATTR_PS_STATE 93
#define NL80211_IFTYPE_STATION 2
#define NL80211_PS_DISABLED 0
struct genlmsghdr_ { uint8_t cmd, version; uint16_t reserved; };
static int nlattr(char *buf, int off, int type, const void *data, int len) {
    struct nlattr *a = (struct nlattr *)(buf + off);
    a->nla_type = type;
    a->nla_len = NLA_HDRLEN + len;
    memcpy(buf + off + NLA_HDRLEN, data, len);
    return off + NLA_ALIGN(a->nla_len);
}
/* sends a generic netlink request, returns the first answer's payload length (or -1) in buf */
static int genl(int s, int family, int cmd, char *buf, int len) {
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    h->nlmsg_len = len; h->nlmsg_type = family; h->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK; h->nlmsg_seq = time(0); h->nlmsg_pid = 0;
    struct genlmsghdr_ *g = (struct genlmsghdr_ *)NLMSG_DATA(h);
    g->cmd = cmd; g->version = 1; g->reserved = 0;
    if (send(s, buf, len, 0) != len) return -1;
    int n = recv(s, buf, 4096, 0);
    return n < (int)sizeof *h ? -1 : n;
}
#define GENL_HDR (NLMSG_HDRLEN + (int)sizeof(struct genlmsghdr_))
/* a generic netlink socket (2 s receive timeout) and nl80211's family id in *FAMILY; -1 if either fails */
static int nl80211(int *family) {
    int s = socket(AF_NETLINK, SOCK_RAW, 16 /* NETLINK_GENERIC */);
    if (s < 0) return -1;
    struct timeval tv = {2, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char buf[4096];
    memset(buf, 0, sizeof buf);
    int len = nlattr(buf, GENL_HDR, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
    int n = genl(s, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, buf, len);
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    *family = -1;
    if (n > 0 && h->nlmsg_type == GENL_ID_CTRL)
        for (int off = GENL_HDR; off + NLA_HDRLEN <= (int)h->nlmsg_len; ) {
            struct nlattr *a = (struct nlattr *)(buf + off);
            if (a->nla_len < NLA_HDRLEN) break;
            if (a->nla_type == CTRL_ATTR_FAMILY_ID) { *family = *(uint16_t *)(buf + off + NLA_HDRLEN); break; }
            off += NLA_ALIGN(a->nla_len);
        }
    if (*family > 0) return s;
    close(s);
    return -1;
}
/* IFNAME's power saving off: 0, or the kernel's -errno, or -1 */
static int powersave_off(const char *ifname) {
    unsigned idx = if_nametoindex(ifname);
    int family, s = idx ? nl80211(&family) : -1, r = -1;
    if (s < 0) return -1;
    char buf[4096];
    uint32_t ps = NL80211_PS_DISABLED;
    memset(buf, 0, sizeof buf);
    int len = nlattr(buf, GENL_HDR, NL80211_ATTR_IFINDEX, &idx, 4);
    len = nlattr(buf, len, NL80211_ATTR_PS_STATE, &ps, 4);
    int n = genl(s, family, NL80211_CMD_SET_POWER_SAVE, buf, len);
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    if (n > 0 && h->nlmsg_type == NLMSG_ERROR) r = ((struct nlmsgerr *)NLMSG_DATA(h))->error;
    close(s);
    return r;
}
/* a station interface NAME on PARENT's radio ("iw dev PARENT interface add NAME type managed"): 0 once NAME
 * exists, -1 if it doesn't (the kernel answers with the new interface, or with an error) */
static int addiface(const char *parent, const char *name) {
    unsigned idx = if_nametoindex(parent);
    int family, s = idx ? nl80211(&family) : -1;
    if (s < 0) return -1;
    char buf[4096];
    uint32_t type = NL80211_IFTYPE_STATION;
    memset(buf, 0, sizeof buf);
    int len = nlattr(buf, GENL_HDR, NL80211_ATTR_IFINDEX, &idx, 4);
    len = nlattr(buf, len, NL80211_ATTR_IFNAME, name, strlen(name) + 1);
    len = nlattr(buf, len, NL80211_ATTR_IFTYPE, &type, 4);
    genl(s, family, NL80211_CMD_NEW_INTERFACE, buf, len);
    close(s);
    return if_nametoindex(name) ? 0 : -1;
}

/* ---- children ---- */
static pid_t spawn(char *const argv[], int logfd) {
    pid_t p = fork();
    if (p) return p;
    setpgid(0, 0);                  /* its own process group: stop() ends Dropbear's sessions with it */
    sigset_t s;
    sigemptyset(&s);
    sigprocmask(SIG_SETMASK, &s, 0);
    signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL); signal(SIGHUP, SIG_DFL); signal(SIGCHLD, SIG_DFL);
    int nul = open("/dev/null", O_RDWR);
    dup2(nul, 0);
    dup2(logfd >= 0 ? logfd : nul, 1);
    dup2(logfd >= 0 ? logfd : nul, 2);
    execv(argv[0], argv);
    _exit(127);
}
static int run(char *const argv[]) {
    pid_t p = spawn(argv, -1);
    int st;
    if (p < 0 || waitpid(p, &st, 0) != p) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static void stop(pid_t *p) {
    if (*p <= 0) return;
    kill(-*p, SIGTERM);
    for (int i = 0; i < 30 && waitpid(*p, 0, WNOHANG) == 0; i++) msleep(100);
    if (waitpid(*p, 0, WNOHANG) == 0) { kill(-*p, SIGKILL); waitpid(*p, 0, 0); }
    kill(-*p, SIGKILL);             /* sessions that outlived it */
    *p = 0;
}
/* every process running PROG (Dropbear's sessions: each is a session leader of its own, out of stop()'s reach) */
static void killall(const char *prog) {
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    size_t n = strlen(prog);
    while ((e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], c[256];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t r = read(fd, c, sizeof c - 1);
        close(fd);
        if (r > 0 && (size_t)r > n && !memcmp(c, prog, n) && !c[n]) kill(atoi(e->d_name), SIGKILL);
    }
    closedir(d);
}
static int alive(pid_t *p) {
    if (*p <= 0) return 0;
    if (waitpid(*p, 0, WNOHANG) == *p) { *p = 0; return 0; }
    return 1;
}

/* ---- the namespace: RAM /etc and /tmp_network ---- */
/* /etc/profile for the shell sessions (BusyBox's ash reads it at login): aliases, the prompt with the battery level
 * (see battery), the owner's own additions from the flash */
static const char profile[] =
    "# every SSH login shell's: written by a7hacks' SSH loop into its /etc (RAM) at each start; your own\n"
    "# additions go in /android/data/ssh/profile (read last, kept)\n"
    "alias ll='ls -alF' la='ls -A' l='ls -CF'\n"
    "# the battery level (the loop asks every 30 s while sessions are open; ? until then), at least 3 wide (\" 5%\"):\n"
    "# green, yellow below 40%, red below 10%; then the folder\n"
    "_bl() { read -r _b 2>/dev/null < /android/dev/a7hacks.bt && printf %3s \"$_b\" || printf '?'; }\n"
    "_bc() {\n"
    "\tread -r _b 2>/dev/null < /android/dev/a7hacks.bt || { printf 0; return; }\n"
    "\t_b=${_b%\\%}\n"
    "\tif [ \"$_b\" -lt 10 ]; then printf 31; elif [ \"$_b\" -lt 40 ]; then printf 33; else printf 32; fi\n"
    "}\n"
    "PS1='[\\[\\e[$(_bc)m\\]$(_bl)\\[\\e[0m\\]] \\[\\e[1;34m\\]\\w\\[\\e[0m\\] \\$ '\n"
    "[ -r /android/data/ssh/profile ] && . /android/data/ssh/profile\n";
static int namespace(void) {
    size_t nd = 0, nt = 0;
    char *dh = readfile("/etc/dhcpd.conf", &nd), *tp = readfile("/etc/toprc", &nt);
    if (unshare(CLONE_NEWNS)) return -1;
    mount(0, "/", 0, MS_REC | MS_PRIVATE, 0);
    if (mount("tmpfs", "/etc", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=256k")) return -1;
    if (mount("tmpfs", "/tmp_network", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777,size=256k")) return -1;
    mkdir("/tmp_network/run", 0755);
    if (dh) { writefile("/etc/dhcpd.conf", dh, 0444); free(dh); }
    if (tp) { writefile("/etc/toprc", tp, 0644); free(tp); }
    symlink("../proc/mounts", "/etc/mtab");
    writefile("/etc/passwd", "root:x:0:0:root:/etc/root:/bin/sh\n", 0644);
    writefile("/etc/group", "root:x:0:\n", 0644);
    writefile("/etc/profile", profile, 0644);
    mkdir("/etc/root", 0700);
    mkdir("/etc/root/.ssh", 0700);
    return 0;
}
/* /etc/bin: a link to libbusybox.so as busybox, and one per applet ("busybox --list"), unless the camera has a program of that
 * name in SYSPATH that isn't its busybox (a link to it, or busybox itself); the number of links, -1 on failure */
static int applets(void) {
    int fd[2];
    if (mkdir(APPLETS, 0755) && errno != EEXIST) return -1;
    /* BusyBox goes by the name it was started under: "libbusybox.so" is no applet, "busybox" is itself */
    if (symlink(BUSYBOX, APPLETS "/busybox") && errno != EEXIST) return -1;
    if (pipe(fd)) return -1;
    char *a[] = {APPLETS "/busybox", "--list", 0};
    pid_t p = spawn(a, fd[1]);
    close(fd[1]);
    FILE *f = fdopen(fd[0], "r");
    if (!f) { close(fd[0]); waitpid(p, 0, 0); return -1; }
    char name[64];
    int n = 0;
    while (fgets(name, sizeof name, f)) {
        name[strcspn(name, "\n")] = 0;
        if (!*name || strchr(name, '/')) continue;
        int sony = 0;
        char path[PATH_MAX], real[PATH_MAX];
        for (const char *d = SYSPATH; *d && !sony; d += strcspn(d, ":") + !!d[strcspn(d, ":")]) {
            snprintf(path, sizeof path, "%.*s/%s", (int)strcspn(d, ":"), d, name);
            if (access(path, X_OK)) continue;
            const char *b = realpath(path, real) ? strrchr(real, '/') : 0;
            sony = !b || strcmp(b, "/busybox");
        }
        snprintf(path, sizeof path, APPLETS "/%s", name);
        if (!sony && (!symlink(BUSYBOX, path) || errno == EEXIST)) n++;
    }
    fclose(f);
    waitpid(p, 0, 0);
    return n;
}
static void authkeys(void) {
    FILE *f = fopen("/etc/root/.ssh/authorized_keys.t", "w");
    if (!f) return;
    fchmod(fileno(f), 0600);
    for (int i = 0; i < cfg.nkeys; i++)
        fprintf(f, "command=\"" SELF " --session %s %s\",no-port-forwarding,no-agent-forwarding,no-X11-forwarding %s\n",
                modes[cfg.sftp], modes[cfg.shell], cfg.keys[i]);
    fclose(f);
    rename("/etc/root/.ssh/authorized_keys.t", "/etc/root/.ssh/authorized_keys");
}
/* ---- one SSH session (the forced command): see the top ---- */
/* this process's own mount namespace, with every writable mount that keeps data read-only (bind remount: per
 * mount, the file system itself stays as it is); -1 if one of them couldn't be */
static int readonly(void) {
    static const char *const keep[] = {"proc", "sysfs", "devpts", "tmpfs", "cgroup", "rootfs", 0};
    if (unshare(CLONE_NEWNS) || mount(0, "/", 0, MS_REC | MS_PRIVATE, 0)) return -1;
    char *m = readfile("/proc/self/mounts", 0);
    if (!m) return -1;
    int bad = 0;
    for (char *l = m, *n; *l; l = n) {
        n = strchr(l, '\n');
        if (n) *n++ = 0; else n = l + strlen(l);
        char dev[128], dir[256], type[64], opt[512];
        if (sscanf(l, "%127s %255s %63s %511s", dev, dir, type, opt) != 4) continue;
        if (strcmp(opt, "rw") && strncmp(opt, "rw,", 3)) continue;
        int k = 0;
        while (keep[k] && strcmp(type, keep[k])) k++;
        if (keep[k]) continue;
        if (strchr(dir, '\\') || mount(0, dir, 0, MS_REMOUNT | MS_BIND | MS_RDONLY, 0)) bad = 1;  /* \040 ...: none here */
    }
    free(m);
    return bad ? -1 : 0;
}
static int session(const char *sftp, const char *shell) {
    const char *orig = getenv("SSH_ORIGINAL_COMMAND");
    int sub = orig && !strcmp(orig, SFTPSERVER);
    int m = mode(sub ? sftp : shell, OFF);
    if (m == OFF) { fprintf(stderr, "a7ssh: %s is off in A7HACKS.INI [ssh]\n", sub ? "sftp" : "shell"); return 1; }
    if (m == RO && readonly()) { fprintf(stderr, "a7ssh: couldn't make the file systems read-only, so no session\n"); return 1; }
    /* the camera's time zone as TZ (the app's POSIX string from A7HACKS.INI's timezone, see TZFILE), so that date,
     * ls, touch -d and sftp's long listings go by it, not by UTC; none without a timezone */
    char tzs[128];
    int fd = open(TZFILE, O_RDONLY | O_CLOEXEC), n = fd < 0 ? -1 : (int)read(fd, tzs, sizeof tzs - 1);
    if (fd >= 0) close(fd);
    if (n > 0) {
        while (n > 0 && (tzs[n - 1] == '\n' || tzs[n - 1] == '\r')) n--;
        tzs[n] = 0;
        int ok = n > 0;
        for (int i = 0; i < n; i++) if (tzs[i] < 0x21 || tzs[i] > 0x7e) ok = 0;
        if (ok) setenv("TZ", tzs, 1);
    }
    if (sub) execl(SFTPSERVER, SFTPSERVER, m == RO ? "-R" : (char *)0, (char *)0);
    /* a terminal the camera has no description for: "linux", the one it has (see the top) */
    const char *term = getenv("TERM");
    if (term && *term) {
        char ti[160];
        snprintf(ti, sizeof ti, "/usr/share/terminfo/%c/%s", term[0], term);
        if (strchr(term, '/') || access(ti, R_OK)) setenv("TERM", "linux", 1);
    }
    /* BusyBox 1.38 first (see the top); the camera's own shell if its links aren't there */
    int bb = !access(APPLETS "/sh", X_OK);
    if (bb) setenv("PATH", APPLETS ":" SYSPATH, 1);
    const char *sh = bb ? APPLETS "/sh" : "/bin/sh";
    if (orig && *orig) execl(sh, "sh", "-c", orig, (char *)0);
    else execl(sh, "-sh", (char *)0);
    fprintf(stderr, "a7ssh: %s\n", strerror(errno));
    return 1;
}

/* ---- mDNS (--mdns HOST PORT, a child of the loop while Wi-Fi is up): see the top ---- */
enum { T_A = 1, T_PTR = 12, T_TXT = 16, T_AAAA = 28, T_SRV = 33, T_ANY = 255 };
enum { R_A, R_AAAA, R_PTR_SSH, R_PTR_SFTP, R_SRV_SSH, R_SRV_SFTP, R_TXT_SSH, R_TXT_SFTP, R_SD_SSH, R_SD_SFTP, R_N };
static const char *const svc[2] = {"_ssh._tcp.local", "_sftp-ssh._tcp.local"};
static struct { char host[80], inst[2][96]; int port; struct in_addr v4; int has4; struct in6_addr v6[4]; int n6; } md;

/* ath0's addresses now: IPv4, and IPv6 (global and link-local, not the tentative ones); 1 if they changed */
static int mdaddrs(void) {
    struct in_addr v4 = {0};
    struct in6_addr v6[4];
    int has4 = 0, n6 = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s >= 0) {
        struct ifreq r;
        memset(&r, 0, sizeof r);
        strcpy(r.ifr_name, IFACE);
        if (!ioctl(s, SIOCGIFADDR, &r)) { v4 = ((struct sockaddr_in *)&r.ifr_addr)->sin_addr; has4 = 1; }
        close(s);
    }
    FILE *f = fopen("/proc/net/if_inet6", "r");
    char hex[33], dev[20];
    unsigned idx, plen, scope, fl;
    while (f && n6 < 4 && fscanf(f, "%32s %x %x %x %x %19s", hex, &idx, &plen, &scope, &fl, dev) == 6) {
        if (strcmp(dev, IFACE) || (fl & 0x40) || (scope != 0 && scope != 0x20)) continue;
        for (int i = 0; i < 16; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); v6[n6].s6_addr[i] = v; }
        n6++;
    }
    if (f) fclose(f);
    int changed = has4 != md.has4 || (has4 && v4.s_addr != md.v4.s_addr) || n6 != md.n6 || memcmp(v6, md.v6, n6 * sizeof *v6);
    md.v4 = v4; md.has4 = has4; md.n6 = n6;
    memcpy(md.v6, v6, n6 * sizeof *v6);
    return changed;
}
/* a name in DNS form, no compression; "a.b.c" */
static unsigned char *dnput(unsigned char *p, const char *name) {
    while (*name) {
        const char *d = strchr(name, '.');
        size_t l = d ? (size_t)(d - name) : strlen(name);
        *p++ = l;
        memcpy(p, name, l);
        p += l;
        name += l + (d ? 1 : 0);
    }
    *p++ = 0;
    return p;
}
static unsigned char *rr(unsigned char *p, const char *name, int type, int unique, unsigned ttl, const void *data, int len) {
    p = dnput(p, name);
    *p++ = type >> 8; *p++ = type;
    *p++ = unique ? 0x80 : 0; *p++ = 1;                 /* class IN, cache-flush bit for our own unique records */
    *p++ = ttl >> 24; *p++ = ttl >> 16; *p++ = ttl >> 8; *p++ = ttl;
    *p++ = len >> 8; *p++ = len;
    memcpy(p, data, len);
    return p + len;
}
/* record set K into P; *n += how many records */
static unsigned char *put(unsigned char *p, int k, unsigned ttl, int legacy, int *n) {
    unsigned host = ttl ? (legacy ? 10 : 120) : 0, other = ttl ? (legacy ? 10 : 4500) : 0;
    unsigned char d[300];
    int s = k & 1;                                       /* ssh or sftp-ssh, for the paired ones */
    switch (k) {
    case R_A: if (md.has4) { p = rr(p, md.host, T_A, !legacy, host, &md.v4, 4); ++*n; } break;
    case R_AAAA: for (int i = 0; i < md.n6; i++) { p = rr(p, md.host, T_AAAA, !legacy, host, &md.v6[i], 16); ++*n; } break;
    case R_PTR_SSH: case R_PTR_SFTP:
        s = k == R_PTR_SFTP;
        p = rr(p, svc[s], T_PTR, 0, other, d, dnput(d, md.inst[s]) - d); ++*n; break;
    case R_SRV_SSH: case R_SRV_SFTP: {
        s = k == R_SRV_SFTP;
        d[0] = d[1] = d[2] = d[3] = 0;                   /* priority, weight */
        d[4] = md.port >> 8; d[5] = md.port;
        p = rr(p, md.inst[s], T_SRV, !legacy, host, d, dnput(d + 6, md.host) - d); ++*n; break;
    }
    case R_TXT_SSH: case R_TXT_SFTP:
        s = k == R_TXT_SFTP;
        d[0] = 0;
        p = rr(p, md.inst[s], T_TXT, !legacy, other, d, 1); ++*n; break;
    case R_SD_SSH: case R_SD_SFTP:
        s = k == R_SD_SFTP;
        p = rr(p, "_services._dns-sd._udp.local", T_PTR, 0, other, d, dnput(d, svc[s]) - d); ++*n; break;
    }
    return p;
}
/* a name from a packet (pointers followed), lower case, dots between labels; offset past it, or -1 */
static int dnget(const unsigned char *b, int n, int o, char *out, int max) {
    int len = 0, end = -1, hops = 0;
    for (;;) {
        if (o >= n) return -1;
        int l = b[o];
        if (!l) { o++; break; }
        if ((l & 0xc0) == 0xc0) {
            if (o + 1 >= n || ++hops > 16) return -1;
            if (end < 0) end = o + 2;
            o = (l & 0x3f) << 8 | b[o + 1];
            continue;
        }
        if (l & 0xc0 || o + 1 + l > n || len + l + 2 > max) return -1;
        if (len) out[len++] = '.';
        for (int i = 0; i < l; i++) out[len++] = tolower(b[o + 1 + i]);
        o += 1 + l;
    }
    out[len] = 0;
    return end >= 0 ? end : o;
}
static int lceq(const char *a, const char *b) { return !strcasecmp(a, b); }
static int sock4 = -1, sock6 = -1;
static void mdsend(int fd, const unsigned char *b, int len, const struct sockaddr *to, socklen_t tl) {
    if (fd >= 0 && len > 12) sendto(fd, b, len, 0, to, tl);
}
static struct sockaddr_in grp4;
static struct sockaddr_in6 grp6;
/* everything we have, as an announcement (TTL 0: goodbye), to both groups */
static void announce(unsigned ttl) {
    unsigned char b[1500], *p = b + 12;
    int n = 0;
    for (int k = 0; k < R_N; k++) p = put(p, k, ttl, 0, &n);
    memset(b, 0, 12);
    b[2] = 0x84; b[6] = n >> 8; b[7] = n;
    mdsend(sock4, b, p - b, (struct sockaddr *)&grp4, sizeof grp4);
    mdsend(sock6, b, p - b, (struct sockaddr *)&grp6, sizeof grp6);
}
static void answer(int fd, const unsigned char *q, int n, const struct sockaddr *from, socklen_t fl) {
    if (n < 12 || (q[2] & 0x80) || (q[2] & 0x78)) return;            /* responses and other opcodes: not for us */
    int port = from->sa_family == AF_INET ? ntohs(((struct sockaddr_in *)from)->sin_port) : ntohs(((struct sockaddr_in6 *)from)->sin6_port);
    int legacy = port != 5353;                                       /* a plain resolver: unicast, its id, its question */
    int qd = q[4] << 8 | q[5], o = 12, ans = 0, add = 0;
    for (int i = 0; i < qd; i++) {
        char name[256];
        if ((o = dnget(q, n, o, name, sizeof name)) < 0 || o + 4 > n) return;
        int t = q[o] << 8 | q[o + 1];
        o += 4;
        int any = t == T_ANY;
        if (lceq(name, md.host)) {
            if (any || t == T_A) ans |= 1 << R_A, add |= 1 << R_AAAA;
            if (any || t == T_AAAA) ans |= 1 << R_AAAA, add |= 1 << R_A;
        }
        for (int s = 0; s < 2; s++) {
            if (lceq(name, svc[s]) && (any || t == T_PTR))
                ans |= 1 << (R_PTR_SSH + s), add |= 1 << (R_SRV_SSH + s) | 1 << (R_TXT_SSH + s) | 1 << R_A | 1 << R_AAAA;
            if (lceq(name, md.inst[s]) && (any || t == T_SRV)) ans |= 1 << (R_SRV_SSH + s), add |= 1 << R_A | 1 << R_AAAA;
            if (lceq(name, md.inst[s]) && (any || t == T_TXT)) ans |= 1 << (R_TXT_SSH + s);
        }
        if (lceq(name, "_services._dns-sd._udp.local") && (any || t == T_PTR)) ans |= 1 << R_SD_SSH | 1 << R_SD_SFTP;
    }
    add &= ~ans;
    if (!ans) return;
    unsigned char b[1500], *p = b + 12;
    memset(b, 0, 12);
    b[2] = 0x84;
    if (legacy) {
        if (o - 12 > 600) return;
        memcpy(b, q, 2);                                            /* its id */
        memcpy(p, q + 12, o - 12);                                  /* its questions (pointers stay valid) */
        p += o - 12;
        b[4] = q[4]; b[5] = q[5];
    }
    int na = 0, nr = 0;
    for (int k = 0; k < R_N; k++) if (ans & 1 << k) p = put(p, k, 1, legacy, &na);
    for (int k = 0; k < R_N; k++) if (add & 1 << k) p = put(p, k, 1, legacy, &nr);
    if (!na) return;                                                /* AAAA asked, no IPv6 address: nothing */
    b[6] = na >> 8; b[7] = na; b[10] = nr >> 8; b[11] = nr;
    if (legacy) mdsend(fd, b, p - b, from, fl);
    else if (fd == sock4) mdsend(fd, b, p - b, (struct sockaddr *)&grp4, sizeof grp4);
    else mdsend(fd, b, p - b, (struct sockaddr *)&grp6, sizeof grp6);
}
static volatile sig_atomic_t mdquit;
static void onmdquit(int s) { (void)s; mdquit = 1; }
static int mdns(const char *host, const char *port) {
    snprintf(md.host, sizeof md.host, "%s.local", host);
    for (int s = 0; s < 2; s++) snprintf(md.inst[s], sizeof md.inst[s], "%s.%s", host, svc[s]);
    md.port = atoi(port);
    signal(SIGTERM, onmdquit);
    signal(SIGINT, onmdquit);
    unsigned idx = if_nametoindex(IFACE);
    if (!idx) return 1;
    int one = 1, ttl = 255, zero = 0;
    grp4.sin_family = AF_INET; grp4.sin_port = htons(5353);
    inet_pton(AF_INET, "224.0.0.251", &grp4.sin_addr);
    grp6.sin6_family = AF_INET6; grp6.sin6_port = htons(5353); grp6.sin6_scope_id = idx;
    inet_pton(AF_INET6, "ff02::fb", &grp6.sin6_addr);
    sock4 = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a4 = {.sin_family = AF_INET, .sin_port = htons(5353)};
    struct ip_mreqn m4 = {.imr_multiaddr = grp4.sin_addr, .imr_ifindex = idx};
    if (sock4 >= 0 && (setsockopt(sock4, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) ||
                       setsockopt(sock4, SOL_SOCKET, SO_BINDTODEVICE, IFACE, sizeof IFACE) ||
                       bind(sock4, (struct sockaddr *)&a4, sizeof a4) ||
                       setsockopt(sock4, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m4, sizeof m4) ||
                       setsockopt(sock4, IPPROTO_IP, IP_MULTICAST_IF, &m4, sizeof m4) ||
                       setsockopt(sock4, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl) ||
                       setsockopt(sock4, IPPROTO_IP, IP_MULTICAST_LOOP, &zero, sizeof zero))) { close(sock4); sock4 = -1; }
    sock6 = socket(AF_INET6, SOCK_DGRAM, 0);
    struct sockaddr_in6 a6 = {.sin6_family = AF_INET6, .sin6_port = htons(5353)};
    struct ipv6_mreq m6 = {.ipv6mr_multiaddr = grp6.sin6_addr, .ipv6mr_interface = idx};
    if (sock6 >= 0 && (setsockopt(sock6, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one) ||
                       setsockopt(sock6, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) ||
                       setsockopt(sock6, SOL_SOCKET, SO_BINDTODEVICE, IFACE, sizeof IFACE) ||
                       bind(sock6, (struct sockaddr *)&a6, sizeof a6) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, &m6, sizeof m6) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_MULTICAST_IF, &idx, sizeof idx) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof ttl) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &zero, sizeof zero))) { close(sock6); sock6 = -1; }
    if (sock4 < 0 && sock6 < 0) { fprintf(stderr, "a7ssh: mdns: no socket (%s)\n", strerror(errno)); return 1; }
    fprintf(stderr, "a7ssh: mdns: %s%s%s\n", md.host, sock4 < 0 ? " (no IPv4)" : "", sock6 < 0 ? " (no IPv6)" : "");
    mdaddrs();
    double next = mono(), check = mono() + 1;
    int left = 2;                                       /* announcements: two, a second apart (RFC 6762 8.3) */
    while (!mdquit) {
        double now = mono();
        if (now >= check) {
            check = now + 1;
            if (getppid() == 1 || !if_nametoindex(IFACE)) return 0;     /* the loop or ath0 is gone */
            if (mdaddrs()) { left = 2; next = now; }
        }
        if (left && now >= next) { announce(1); left--; next = now + 1; }
        struct pollfd pf[2] = {{sock4, POLLIN, 0}, {sock6, POLLIN, 0}};
        if (poll(pf, 2, 250) <= 0) continue;
        for (int i = 0; i < 2; i++) {
            if (!(pf[i].revents & POLLIN)) continue;
            unsigned char q[1500];
            struct sockaddr_storage from;
            socklen_t fl = sizeof from;
            int n = recvfrom(pf[i].fd, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
            if (n > 0) answer(pf[i].fd, q, n, (struct sockaddr *)&from, fl);
        }
    }
    announce(0);                                        /* goodbye */
    return 0;
}

/* ---- the time (--ntp SERVER, a child of the loop once connected): see the top ---- */
/* the camera's clock as UTC seconds: 1, or 0 unset / unreadable. /proc/udm/udate:
 *    [TIME]
 *     2026/11/22 14:5:3 [LOCAL TIME]
 *    [AREA]
 *     <TD>60 <DST>0 [VALID]
 * local = UTC + TD + DST (minutes); "[UTC]" instead of "[LOCAL TIME]": no area set */
static int udate(long long *utc) {
    char *b = readfile(UDATE, 0), *p = b ? strstr(b, "[TIME]") : 0;
    int Y, M, D, h, mi, se, td = 0, dst = 0, n = 0, r = 0;
    if (p && sscanf(p + 6, " %d/%d/%d %d:%d:%d %n", &Y, &M, &D, &h, &mi, &se, &n) == 6 && n) {
        p += 6 + n;
        char *a = strstr(p, "<TD>"), *s = strstr(p, "<DST>");
        int local = !strncmp(p, "[LOCAL TIME]", 12);
        if ((local && a && s && sscanf(a + 4, "%d", &td) == 1 && sscanf(s + 5, "%d", &dst) == 1) || !strncmp(p, "[UTC]", 5))
            r = Y >= 2014 && Y <= 2099 && M >= 1 && M <= 12 && D >= 1 && D <= 31 && h <= 23 && mi <= 59 && se <= 60;
    }
    free(b);
    if (!r) return 0;
    static const short cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    long long days = (long long)(Y - 1970) * 365 + (Y - 1969) / 4 + cum[M - 1] + D - 1 + (M > 2 && (Y & 3) == 0);
    *utc = days * 86400 + h * 3600 + mi * 60 + se - (td + dst) * 60LL;
    return 1;
}
static int ntpanswer(const char *fmt, ...) {
    char s[256];
    va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof s, fmt, ap); va_end(ap);
    writefile(NTPFILE ".t", s, 0644);
    rename(NTPFILE ".t", NTPFILE);
    int fd = open(LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { dprintf(fd, "a7ssh: %s", s); close(fd); }
    return strncmp(s, "ntp error", 9) ? 0 : 1;
}
static int ntp(const char *server) {
    /* Linux's clock to the camera's, at its tick (it ticks over within a second; looked at every 2 ms) */
    long long t, t1;
    if (!udate(&t)) return ntpanswer("ntp error camera clock unset or unreadable\n");
    int i;
    for (i = 0; i < 600; i++) {
        msleep(2);
        if (!udate(&t1)) return ntpanswer("ntp error camera clock unreadable\n");
        if (t1 != t) break;
    }
    if (i == 600) return ntpanswer("ntp error camera clock stands still\n");
    struct timespec now = {(time_t)t1, 1000000};
    if (clock_settime(CLOCK_REALTIME, &now)) return ntpanswer("ntp error setting Linux's clock: %s\n", strerror(errno));
    /* ntpd -d: a line per reply, "ntpd: reply from IP: offset:+0.012345 delay:0.045678 ...", into a pipe; read
     * here (and copied to the log). In this process group (not spawn's own): the loop's kill(-group) on the way
     * down takes ntpd along. */
    int pf[2];
    if (pipe(pf)) return ntpanswer("ntp error pipe\n");
    pid_t p = fork();
    if (!p) {
        dup2(pf[1], 1); dup2(pf[1], 2);
        close(pf[0]); close(pf[1]);
        execl(APPLETS "/ntpd", "ntpd", "-d", "-q", "-n", "-p", server, (char *)0);
        _exit(127);
    }
    close(pf[1]);
    int lf = open(LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    FILE *f = fdopen(pf[0], "r");
    char line[512];
    double best = 0, bestdelay = 1e9;
    int replies = 0;
    while (f && fgets(line, sizeof line, f)) {
        if (lf >= 0) write(lf, line, strlen(line));
        char *o = strstr(line, " offset:"), *d = strstr(line, " delay:");
        if (!strstr(line, "reply from ") || !o || !d) continue;
        double off = strtod(o + 8, 0), del = strtod(d + 7, 0);
        replies++;
        if (del < bestdelay) { bestdelay = del; best = off; }  /* the quickest reply: the least uncertain */
    }
    if (f) fclose(f); else close(pf[0]);
    if (lf >= 0) close(lf);
    int ws;
    if (p < 0 || waitpid(p, &ws, 0) != p) return ntpanswer("ntp error no ntpd\n");
    struct timespec m;
    clock_gettime(CLOCK_MONOTONIC, &m);
    long long mono = m.tv_sec * 1000LL + m.tv_nsec / 1000000;
    if (!WIFEXITED(ws) || WEXITSTATUS(ws) || !replies) return ntpanswer("ntp error no answer from %s\n", server);
    /* every reply came before any step (-q quits right after it): the quickest one's offset is the camera
     * clock's error, stepped or not (the step only says ntpd agreed, past 1 s) */
    if (best > -0.1 && best < 0.1) return ntpanswer("ntp same %+.3f %s %lld\n", best, server, mono);
    return ntpanswer("ntp step %+.3f %s %lld\n", best, server, mono);
}

/* our wpa_supplicant.conf: the camera's saved networks (the network={...} blocks), our control socket */
static int wpaconf(void) {
    char *s = readfile(NETWORKS, 0);
    if (!s) return -1;
    mkdir(WORK, 0700);
    FILE *f = fopen(WORK "/wpa.conf", "w");
    if (!f) { free(s); return -1; }
    fchmod(fileno(f), 0600);
    fprintf(f, "ctrl_interface=" WORK "/ctrl\nupdate_config=0\nap_scan=1\n\n");
    int n = 0;
    for (char *p = strstr(s, "network={"); p; p = strstr(p, "network={")) {
        char *e = strchr(p, '}');
        if (!e) break;
        fprintf(f, "%.*s\n", (int)(e + 1 - p), p);
        p = e + 1; n++;
    }
    fclose(f);
    free(s);
    return n;
}

/* ---- the UI's power-off reason in Sony's debug print buffer (see the top) ---- */
static struct { int fd; unsigned long addr; size_t len; double last; char *buf, *prev; } plog = {-1};
/* the newest timestamp in the buffer; *off: a new power-off line. Only the part that changed since the last
 * look is parsed (from the line before it on): a memcmp of 32 KB costs next to nothing, parsing it all doesn't */
static double plogscan(int *off) {
    if (pread(plog.fd, plog.buf, plog.len, plog.addr) != (ssize_t)plog.len) return -1;
    plog.buf[plog.len] = 0;
    size_t lo = 0, hi = plog.len;
    if (off) {
        while (lo < plog.len && plog.buf[lo] == plog.prev[lo]) lo++;
        if (lo == plog.len) return plog.last;
        while (hi > lo && plog.buf[hi - 1] == plog.prev[hi - 1]) hi--;
        while (lo > 0 && plog.buf[lo - 1] != '\n') lo--;
        while (hi < plog.len && plog.buf[hi] != '\n') hi++;
    }
    memcpy(plog.prev, plog.buf, plog.len);
    char save = plog.buf[hi];
    plog.buf[hi] = 0;
    double newest = plog.last;
    static const char key[] = "setCautionOffFactor() ";
    char *end = plog.buf + hi;
    for (char *p = plog.buf + lo; (p = memchr(p, '[', end - p)); p++) {
        if (p[1] < '0' || p[1] > '9') continue;
        double t = strtod(p + 1, 0);
        if (t <= plog.last) continue;
        if (t > newest) newest = t;
        char *e = memchr(p, '\n', end - p);
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char *k = memmem(p, n, key, sizeof key - 1);
        if (off && k && !memmem(k, n - (k - p), "OFF_BY_NOTHING", 14)) *off = 1;
    }
    plog.buf[hi] = save;
    return newest;
}
static void ploginit(void) {
    char *s = readfile("/proc/osal/ulogio", 0), *a = s ? strstr(s, "Print Buffer Address") : 0, *z = s ? strstr(s, "Print Buffer Size") : 0;
    if (a && z && (a = strchr(a, ':')) && (z = strchr(z, ':'))) {
        plog.addr = strtoul(a + 1, 0, 16);
        plog.len = strtoul(z + 1, 0, 16);
    }
    free(s);
    if (!plog.addr || !plog.len || plog.len > (1 << 20)) return;
    plog.buf = malloc(plog.len + 1);
    plog.prev = malloc(plog.len);
    plog.fd = plog.buf && plog.prev ? open("/dev/mem", O_RDONLY) : -1;    /* cached: O_SYNC reads are slow */
    if (plog.fd >= 0) { double t = plogscan(0); if (t > 0) plog.last = t; }
}
/* the UI is switching the camera off (a new setCautionOffFactor line; every call), or Sony's Wi-Fi suspend flag is
 * up (a late backup: every 2nd call) */
static int offsoon(void) {
    static int n;
    int off = 0;
    if (plog.fd >= 0) { double t = plogscan(&off); if (t > plog.last) plog.last = t; }
    return off || (n++ % 2 == 0 && suspending() == 1);
}

/* ---- up and down ---- */
/* Sony's suspend step seen (by nap() during a bring-up, or by the loop): everything goes down at once */
static int susp;
static int nap(int ms) {
    for (int t = 0; t < ms; t += 50) {
        if (offsoon()) { susp = 1; return -1; }
        msleep(50);
    }
    return susp ? -1 : 0;
}
static struct { int on, power, mods, ifup, flag; pid_t wpa, sshd, mdns, pumpd, pumpc, ntp; char oldhost[65], host[64], hotplug[256]; time_t pumpat, sshdat, mdnsat, failat, ntpat; int ps, half, ntptries, ntpdone, conn, link, rs, assoc, evfd; pid_t evpid; char ssid[64]; double addrat, linkat; } st;
static int logfd = -1;
/* our subscription to wpa_supplicant's events (see wpaevents) ended */
static void wpaclose(void) {
    if (st.evfd >= 0) close(st.evfd);
    st.evfd = -1; st.evpid = 0;
    unlink(WORK "/ev");
}

/* Dropbear's sessions: its processes other than the listener (one per connection, from before the login on) */
static int sessions(void) {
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
static void apo(int hold) {
    if (hold == apono) return;
    apono = hold;
    if (!writefile(APO ".t", hold ? "APO/NO\n" : "APO/SPECIAL\n", 0644)) rename(APO ".t", APO);
    if (logfd >= 0) dprintf(logfd, "a7ssh: %s\n", hold ? "sessions open: auto power-off held off" : "no sessions: auto power-off as Sony has it");
}
/* the battery level ("95%") into BATT for the shell's prompt, every 30 s while sessions are open: from Android's
 * BatteryService (dumpsys battery, ~0.1 s), which asks im.elf; Linux has no battery driver here. In a child of its
 * own (killed after 10 s), so a slow answer never holds up the loop */
static void battery(int want) {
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
static int gone(void);
static void forget(void);
/* FAST: a suspend is coming (some 0.5 s left): no polite stops, no waits (150 ms for the lock at most) */
static void down2(int fast) {
    apo(0);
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
static void down(void) { down2(0); }
/* Sony's stopWlan took our Wi-Fi down at the end of one of its functions (interfaces, drivers, power, its flag):
 * only our own programs and state are left to clean up */
/* Sony's stopWlan clears its flag as its last step, and only our own way down clears it otherwise (st.flag first):
 * so the flag at 0 while we had set it, and our driver or interface gone, is Sony's doing. (Not ath6kl_sdio gone
 * alone: our suspend teardown unloads that one first, and the rest must still go.) */
static int gone(void) { return st.on && st.mods && st.flag && wlanflag() == 0 && (!loaded("ath6kl_sdio") || !if_nametoindex(IFACE)); }
/* a dead loop's programs: wpa_supplicant, pump (its socket was in that loop's namespace), the mDNS responder,
 * Dropbear */
static void orphans(void) {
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
static int leftovers(void) {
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
static void forget(void) {
    wpaclose();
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
static pid_t pumpdaemon(void) {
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
static int up(void) {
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
    /* from now on Sony's startWlan finds Wi-Fi started and uses ours (see the top) */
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
/* an IPv4 or IPv6 address (no DNS needed) */
static int literal(const char *s) {
    unsigned char a[16];
    char b[128];
    snprintf(b, sizeof b, "%s", s[0] == '[' ? s + 1 : s);
    b[strcspn(b, "]")] = 0;
    return inet_pton(AF_INET, b, a) == 1 || inet_pton(AF_INET6, b, a) == 1;
}
/* a socket of ours to wpa_supplicant's control socket, ours at WORK/NAME ("cli" for questions, "ev" for events) */
static int wpaopen(const char *name) {
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un me = {.sun_family = AF_UNIX}, it = {.sun_family = AF_UNIX};
    snprintf(me.sun_path, sizeof me.sun_path, WORK "/%s", name);
    snprintf(it.sun_path, sizeof it.sun_path, WORK "/ctrl/" IFACE);
    unlink(me.sun_path);
    if (bind(fd, (struct sockaddr *)&me, sizeof me) || connect(fd, (struct sockaddr *)&it, sizeof it)) {
        close(fd); unlink(me.sun_path); return -1;
    }
    return fd;
}
/* question Q, its answer into B (N): its length, or -1 when none within 100 ms (the loop must keep watching for a
 * suspend). Events ("<3>CTRL-EVENT-..." on a subscribed socket) in between aren't the answer: skipped. */
static int wpaask(int fd, const char *q, char *b, size_t n) {
    if (send(fd, q, strlen(q), 0) != (ssize_t)strlen(q)) return -1;
    double t0 = mono();
    for (;;) {
        int left = 100 - (int)((mono() - t0) * 1000);
        struct pollfd p = {fd, POLLIN, 0};
        if (left <= 0 || poll(&p, 1, left) != 1) return -1;
        int r = recv(fd, b, n - 1, 0);
        if (r <= 0) return -1;
        b[r] = 0;
        if (b[0] != '<') return r;
    }
}
/* the link as wpa_supplicant has it: 1 connected (wpa_state COMPLETED; the network's name in SSID, as it prints it:
 * bytes outside printable ASCII escaped), 0 not, -1 no answer */
static int wpastatus(char *ssid, size_t n) {
    int fd = wpaopen("cli");
    if (fd < 0) return -1;
    char b[2048];
    int r = wpaask(fd, "STATUS", b, sizeof b);
    close(fd);
    unlink(WORK "/cli");
    if (r <= 0) return -1;
    int done = 0;
    ssid[0] = 0;
    for (char *l = b; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0) {
        if (!strncmp(l, "ssid=", 5)) snprintf(ssid, n, "%.*s", (int)strcspn(l + 5, "\n"), l + 5);
        if (!strncmp(l, "wpa_state=COMPLETED", 19)) done = 1;
    }
    return done;
}
/* IPv6 off and on: its addresses and routes gone, the link-local one made anew, then (after its duplicate check,
 * ~1 s) the kernel asks for a router (3 solicitations, 4 s apart) */
static void v6restart(void) {
    writefile("/proc/sys/net/ipv6/conf/" IFACE "/disable_ipv6", "1\n", 0644);
    writefile("/proc/sys/net/ipv6/conf/" IFACE "/disable_ipv6", "0\n", 0644);
}
/* the link dropped (out of range, the AP let go, another network next): nothing of this network may stay, or the
 * next one gets its addresses, routes and DNS (seen 2026-12-13: home network to phone hotspot kept the home ones).
 * The DHCP client stopped (anew at once on the next link), the IPv4 address removed (its routes go with the last
 * one), IPv6 off and on (its addresses and routes go; the next router's advertisement brings new ones), our RAM
 * resolv.conf gone, the time check due again (once per connection). */
static void netforget(void) {
    if (st.pumpc > 0) { kill(st.pumpc, SIGTERM); waitpid(st.pumpc, 0, 0); }
    if (st.pumpd > 0) kill(st.pumpd, SIGTERM);
    st.pumpd = st.pumpc = 0;
    st.pumpat = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s >= 0) {
        struct ifreq r;
        memset(&r, 0, sizeof r);
        strcpy(r.ifr_name, IFACE);
        struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
        a->sin_family = AF_INET;
        a->sin_addr.s_addr = 0;
        ioctl(s, SIOCSIFADDR, &r);
        close(s);
    }
    v6restart();
    unlink("/etc/resolv.conf");
    if (st.ntp > 0) stop(&st.ntp);
    st.ntpdone = st.ntptries = 0; st.ntpat = 0;
    if (logfd >= 0) dprintf(logfd, "a7ssh: link down: addresses, routes, DHCP and DNS forgotten\n");
}
/* the link: gone (an event, the carrier, another network), or there (connected to SSID) */
static void linkdown(void) {
    if (st.conn) toast("WiFi off");
    if (st.assoc || st.link) netforget();
    st.conn = st.assoc = 0; st.addrat = 0; st.ssid[0] = 0;
}
static void linkup(const char *ssid) {
    st.assoc = 1; st.conn = 0; st.addrat = 0; st.rs = 0; st.linkat = mono();
    snprintf(st.ssid, sizeof st.ssid, "%s", ssid);
}
/* our picture made right by STATUS: connected to another network than we thought (or to none) is down first */
static void resync(void) {
    char ssid[64];
    int c = wpastatus(ssid, sizeof ssid);
    if (c < 0) return;
    if (st.assoc && (!c || strcmp(ssid, st.ssid))) linkdown();
    if (c && !st.assoc) linkup(ssid);
}
/* wpa_supplicant's events, every one (the carrier alone misses a switch to another known network: it is down for
 * less than a round, seen 2026-12-13): subscribed (ATTACH, then STATUS for where things stand) on a socket of ours,
 * anew when that fails or wpa_supplicant was started again; read each round without waiting. DISCONNECTED: down.
 * CONNECTED: up, to whichever network STATUS names (down first when it isn't ours: a switch without a DISCONNECTED
 * between). */
static void wpaevents(void) {
    if (st.evfd >= 0 && st.evpid != st.wpa) wpaclose();
    if (st.evfd < 0) {
        if (st.wpa <= 0) return;
        int fd = wpaopen("ev");
        if (fd < 0) return;
        char b[64];
        if (wpaask(fd, "ATTACH", b, sizeof b) < 2 || strncmp(b, "OK", 2)) { close(fd); unlink(WORK "/ev"); return; }
        st.evfd = fd; st.evpid = st.wpa;
        resync();
    }
    char b[2048];
    for (;;) {
        int r = recv(st.evfd, b, sizeof b - 1, MSG_DONTWAIT);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (r <= 0) { wpaclose(); break; }                     /* subscribed anew next round */
        b[r] = 0;
        if (strstr(b, "CTRL-EVENT-DISCONNECTED")) linkdown();
        else if (strstr(b, "CTRL-EVENT-CONNECTED")) {
            char ssid[64];
            int c = wpastatus(ssid, sizeof ssid);
            if (c > 0 && st.assoc && strcmp(ssid, st.ssid)) linkdown();
            if (!st.assoc) linkup(c > 0 ? ssid : "");
        }
    }
}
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
    /* the time, once per connection (see the top): once there is DNS (pump's resolv.conf), or with an address */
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
        else if (sony) { if (st.on) tend(); else if (!leftovers()) status("waiting sony"); }  /* Sony uses ours: leave it be */
        else if (!cfg.nkeys) { down(); status("nokeys"); }
        else if (air != 0) { down(); status(air < 0 ? "waiting airplane (unknown)" : "waiting airplane"); }
        else if (!st.on) { if (!st.failat) status("starting"); if (!up()) tend(); }
        else tend();
        for (int i = 0; i < 13 && !quit; i++) {        /* ~2 s, the power-off warnings every 150 ms */
            if (test) { test = 0; suspenddown("test"); }
            if (susp || offsoon()) {
                if (mono() >= holdoff) { suspenddown("suspend"); status("waiting suspend"); }
                else holdoff = mono() + 10;       /* the same pulse, still: only the hold-off longer */
                susp = 0;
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
