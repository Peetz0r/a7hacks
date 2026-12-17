/* sony.c: im.elf (airplane mode, the Wi-Fi board), Sony's "Wi-Fi started" flag, the lock between Sony's Wi-Fi
 * start/stop and ours, Sony's own Wi-Fi (see a7ssh.c).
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
 * drivers, init in separate messages) on its own thread. So, at loop start, a wrapper (native/ssh/a7ssh/wlanlock.S, 244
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
 * Send to Smartphone hung at "Accessing..." behind it. */
#include "a7ssh.h"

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
int airplane(void) {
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
int suspending(void) {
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
int boardok(void) {
    int pid = imelf();
    if (pid < 0) return 0;
    unsigned long b = libbase(pid, "libWlanResource.so", 33116);
    uint8_t ch, type;
    if (!b || peek(pid, b + 0xfc01, &ch, 1) || peek(pid, b + 0xfcc5, &type, 1)) return 0;
    return ch == 1 && type == 5;
}

/* ---- Sony's "Wi-Fi started" flag (see the top of this file) ---- */
#define WLAN_STARTED 0xfcc2
/* the flag's value (0 or 1), or -1 if it can't be read or isn't 0/1 */
int wlanflag(void) {
    int pid = imelf();
    unsigned long b = pid > 0 ? libbase(pid, "libWlanResource.so", 33116) : 0;
    uint8_t f;
    if (!b || peek(pid, b + WLAN_STARTED, &f, 1)) return -1;
    return f <= 1 ? f : -1;
}
/* sets the flag from FROM to TO; 0 done, -1 not (it held something else, or can't be written) */
int setwlanflag(int from, int to) {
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

/* ---- a lock between Sony's Wi-Fi start/stop and ours (see the top of this file) ---- */
#define WLANLIB "/usr/lib/libWlanResource.so"
/* native/ssh/a7ssh/wlanlock.S (clang -target armv7a-linux-gnueabi -c, then llvm-objcopy -O binary --only-section=.text) */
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
int wlanlock(int apply) {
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
int wlock(int waitms) {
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
void wunlock(void) { if (lockfd >= 0) { close(lockfd); lockfd = -1; } }
/* the chip's power pin (port 1, pin 4: GPIO block 0xf2910000, port 1's input register at +0x140, bit 4): 1 on,
 * 0 off, -1 unknown. Sony's staged start (wifiPowerOn first, the drivers in a later message) leaves it on with no
 * driver loaded yet. */
int chippower(void) {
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
int sonywifi(int ours, int procs) {
    static const char *const drv[] = {"cfg80211", "mmc_core", "mmcioWrapper", "ath6kl_sdio"};
    char *m = readfile("/proc/1/mounts", 0);
    int busy = m && strstr(m, " /tmp_network ");
    free(m);
    for (int i = 0; !ours && !busy && i < 4; i++) busy = loaded(drv[i]);
    if (busy) return 1;
    return procs && sonywifiprocs();
}
/* one of Sony's Wi-Fi processes runs (a look through all of /proc) */
int sonywifiprocs(void) {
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
