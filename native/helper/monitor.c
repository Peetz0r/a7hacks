/* monitor.c: the hardware monitor: temperatures, battery, CPU, memory and a few other readings, in the style of an
 * old BIOS setup screen. Two front ends share the readings and the rows here (label, value, help text):
 *
 * liba7hwmonitor.so (a binary of its own: a7hwmonitor.c; hwmonitor here) the screen itself, in a terminal (an SSH
 *                session): 80x25, box drawing characters in UTF-8, ANSI
 *                colours as 24-bit RGB (CGA's blue, white, red; the top line a scrolling blue-to-black gradient).
 *                As the app's: up and down (arrows, or k and j) move the red highlight, the help panel shows that
 *                row's help. New readings every second; Q or Ctrl+C ends it, leaving the last screen there and the
 *                cursor below it. Not on a terminal (stdin): no keys, no highlight, a general help text.
 * --hw-loop      for the app's screen (HwMonitor.java, which adds the selection and the help panel): the rows, once a
 *                second, to /android/dev/a7hacks.hw, one per line, "LABEL<tab>VALUE<tab>HELP" (UTF-8; a newline in
 *                HELP as the two characters \n), an empty line for a gap. Ends by itself after 10 minutes (the app starts it again while the screen is open, so a
 *                crashed app never leaves it running) or at a stop (SIGTERM).
 *
 * Where the readings come from (all only read; nothing is written but the status file):
 * - the SoC's ADC (CXD90014, kernel arch/arm/mach-cxd90014/adc.c), through /dev/mem: unit U at physical 0xf2406000 +
 *   0x1000 * U, channel C's 10-bit result at +0x14 + 4 * C, read only while the unit's mode (+8) is 2 (running), as
 *   the kernel leaves units 0 and 1. From the service manual and the schematic: unit 1 channel 11 IMAGER_TEMP1 and
 *   channel 9 CHARGE_MOTOR_TEMP (4.7k pull-ups), unit 0 channel 3 AS_TEMPERATURE (47k pull-up).
 *   The ADC is ratiometric (1023 = the pull-up's supply), so R = Rpull * N / (1023 - N); the thermistors' types
 *   aren't known: 10k B3400 on the 4.7k lines, 47k B4000 on the 47k one fit what was measured (a few degrees off
 *   at most, we think).
 * - the viewfinder's temperature: unit 1 channel 10 (EVF_TEMP), a line from the OLED panel itself, only while the
 *   viewfinder is on. It carries the temperature (~700-715), and once a second, for ~4 frames, a reference (~600-615)
 *   that drifts along with it: av-cam's own formula (at its offset 0x104f10) is (temperature - reference - 90) * 3100 /
 *   1023 degrees C, so 3 degrees a count. Averages of a minute, looked at every 50 ms, give ~0.3 (evffeed).
 * - Darwin, the power microcontroller, which measures the battery: its RAM, peeked with adjust command 0xce (uipc.c):
 *   AN00 battery voltage at 0x20003c98 (100k/47k divider; Darwin's ADC is ratiometric to its 3.15 V supply, so
 *   3.15 V / 1024 = 3.076 mV a count), AN07 BATT_TEMP at 0x20002858 (8x averaged; 4.7k pull-up). The voltage
 *   every second, the temperature every 5. Darwin runs an adjust request only when its step differs from the
 *   one before; the charge loop counts from below 0x8000, this from 0x8000 up, so the two don't send the same step
 *   twice in a row.
 * - Linux: /proc/uptime (since the last cold start: all the camera's clocks count the time switched off), the start
 *   time of av-cam's kernel thread liro-kliro_1 (made anew at every switch-on: mem.c, isav) for the time switched on,
 *   /proc/stat, /proc/meminfo, /sys/devices/system/cpu/online, statfs of the SD card
 *   (/android/storage/sdcard0), /proc/net/wireless (the signal level of any Wi-Fi connection, Sony's too: the
 *   kernel has cfg80211's wireless extensions), and our own loops' status files: a7hacks.cw (charging while on),
 *   a7hacks.sh (SSH: the addresses).
 * - the shutter count: av-cam's record of the last photo holds the count its EXIF data gets (ShutterCount), a 32-bit
 *   word at physical 0x83f8aa70 (through /dev/mem; found by comparing av-cam's memory before and after a shot, the
 *   same in two more copies at 0x83f8b3f8 and 0x83f8ca38). It is 0 from a switch-on until the next photo (movies
 *   don't count), so then the settings store's count (property 0x01850005, +0x20: the next photo's, saved at
 *   switch-off; uipc.c, bkread) less one.
 * - Android: the battery level, from its BatteryService (dumpsys battery in the Android chroot, as the SSH prompt
 *   does: Linux has no battery driver here; the service asks im.elf), every 10 s, in a child given 2 s.
 * A reading that isn't there shows as "--". Not shown, on purpose: the load average (always high: av-cam's kliro
 * threads count as running), the mode dial (unit 1 channels 2 and 3; one can look at it), Darwin's AN04
 * UNREG_CUR_MON at 0x20003cba (only the lens, image stabilisation and shutter unit's current, over a 0.05 ohm shunt:
 * not the battery's; its zero follows the battery voltage). */
#include <stdio.h>
#include <signal.h>
#include <string.h>
#include <poll.h>
#include <termios.h>
#include <sys/wait.h>
#include <unistd.h>
#include "a7hacks.h"

#define ADC_PA 0xf2406000u
#define SHOT_PA 0x83f8aa70u           /* av-cam: the last photo's shutter count (also at 0x83f8b3f8, 0x83f8ca38) */
#define SHOT_BK 0x01850005u           /* the settings store: +0x20 the next photo's count, as of the last switch-off */
#define LOOP_ROUNDS 600
#define SDCARD "/android/storage/sdcard0"
#define SHSTATUS "/android/dev/a7hacks.sh"

static int stopping(void) {
    u32 set[2] = {0, 0};
    return sc(SYS_RT_SIGPENDING, (long)set, 8, 0, 0, 0) == 0 && (set[0] & (1u << (15 - 1) | 1u << (2 - 1)));
}
static void nap(u32 ms) { long ts[2] = {(long)(ms / 1000), (long)(ms % 1000) * 1000000L}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }

/* a whole (small) file to B, 0-terminated; its length, or -1 */
static int slurp(const char *path, char *b, int n) {
    int f = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    if (f < 0) return -1;
    int k = 0, r;
    while (k < n - 1 && (r = sc(SYS_READ, f, (long)(b + k), n - 1 - k, 0, 0)) > 0) k += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    b[k] = 0;
    return k;
}
/* the number after KEY in T (for /proc/meminfo); 0 if not there */
static unsigned long long after(const char *t, const char *key) {
    int n = 0; while (key[n]) n++;
    for (const char *p = t; *p; p++) {
        if ((p == t || p[-1] == '\n') && same(p, key, n)) {
            p += n;
            while (*p == ' ' || *p == ':') p++;
            unsigned long long v = 0;
            while (*p >= '0' && *p <= '9') v = v * 10 + (unsigned long long)(*p++ - '0');
            return v;
        }
    }
    return 0;
}

/* ---- the readings ---- */
static volatile u8 *adc, *shotpage;
static int darwin;
struct hw {
    int a[3];                         /* ADC: u1.11 imager, u1.9 motor, u0.3 AS; -1 none */
    int bv, bt;                       /* Darwin: AN00, BATT_TEMP; -1 none */
    int bvage, btage;          /* failed peeks since each one's last reading (peek) */
    long up, on;                      /* seconds since the cold start, and switched on since */
    int cpu;                          /* percent (-1 not yet), since the reading before */
    unsigned long long ctot, cidle;
    char online[16];
    unsigned long long memtotal, memused;   /* kB */
    unsigned long long sdfree, sdtotal;     /* bytes */
    char cw[64], sh[128];
    int level;                        /* battery %, -1 none */
    int dbm, wifi;                    /* Wi-Fi signal level; wifi: an interface is listed */
    long shots, saved;                /* av-cam's last photo's count (0: none since switch-on), the settings
                                         store's (the next photo's, as of the last switch-off); -1 none */
};
static struct hw hw;

/* N bytes of physical memory from PA (page aligned), read only; 0 if not */
static volatile u8 *physmap(u32 pa, u32 n) {
    int f = sc(SYS_OPEN, (long)"/dev/mem", 0x101000 /* O_RDONLY | O_SYNC */, 0, 0, 0);
    if (f < 0) return 0;
    long m = sc6(SYS_MMAP2, 0, n, 1 /* PROT_READ */, 1 /* MAP_SHARED */, f, pa >> 12);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    return (unsigned long)m < 0xfffff000ul ? (volatile u8 *)m : 0;
}
static void adcopen(void) { adc = physmap(ADC_PA, 0x2000); }
static int adcread(int unit, int ch) {
    if (!adc) return -1;
    volatile u8 *u = adc + 0x1000 * unit;
    if (*(volatile u16 *)(u + 8) != 2) return -1;           /* that unit isn't running */
    return *(volatile u16 *)(u + 0x14 + 4 * ch) & 0x3ff;
}

/* ---- the viewfinder's temperature ----
 * Each reading goes into the sums of its second, the last 60 seconds count. A reading below both levels: the viewfinder
 * is off (the line then fades from ~400 to ~80 over a minute), all forgotten. A reference counts once the temperature
 * is back after it, so that the line's way up or down at a switch can't pass for one. */
#define EVFSECS 60
#define EVFSETTLE 500                 /* ms after it comes on: not yet steady */
#define EVFREFS 3                     /* reference readings before there is a temperature (a few seconds) */
static struct { u32 sec, tsum, rsum; u16 tn, rn; } evfs[EVFSECS];
static u32 evfsince, evfpsum, evfpn;  /* when it came on (0: off); the reference readings not counted yet */
static void evffeed(int v, u32 ms) {
    if (v < 560 || v > 760) {
        memset(evfs, 0, sizeof evfs);
        evfsince = evfpsum = evfpn = 0;
        return;
    }
    if (!evfsince) evfsince = ms | 1;
    if (ms - evfsince < EVFSETTLE) return;
    if (v < 660) { evfpsum += (u32)v; evfpn++; return; }
    if (v < 680) return;                                  /* between the two levels: neither */
    u32 sec = ms / 1000;
    int i = (int)(sec % EVFSECS);
    if (evfs[i].sec != sec) { evfs[i].sec = sec; evfs[i].tsum = evfs[i].rsum = 0; evfs[i].tn = evfs[i].rn = 0; }
    evfs[i].tsum += (u32)v; evfs[i].tn++;
    evfs[i].rsum += evfpsum; evfs[i].rn = (u16)(evfs[i].rn + evfpn);
    evfpsum = evfpn = 0;
}
/* the averages of the last minute: 1, or 0 when there are none (off, or only just on) */
static int evfmean(u32 ms, double *temp, double *ref) {
    u32 sec = ms / 1000, ts = 0, rs = 0, tn = 0, rn = 0;
    for (int i = 0; i < EVFSECS; i++)
        if (sec - evfs[i].sec < EVFSECS) { ts += evfs[i].tsum; tn += evfs[i].tn; rs += evfs[i].rsum; rn += evfs[i].rn; }
    if (!tn || rn < EVFREFS) return 0;
    *temp = (double)ts / tn; *ref = (double)rs / rn;
    return 1;
}
static double evfdegrees(double temp, double ref) { return (temp - ref - 90) * 3100 / 1023; }
static void evftick(void) { evffeed(adcread(1, 10), msclock(1)); }

/* the battery level from Android's BatteryService ("level: 83" in dumpsys battery), or -1 */
static int batterylevel(void) {
    int pf[2];
    if (pipe(pf)) return -1;
    pid_t d = fork();
    if (d < 0) { close(pf[0]); close(pf[1]); return -1; }
    if (!d) {
        hold(0);                                        /* not our blocked signals in dumpsys */
        dup2(pf[1], 1);
        close(pf[0]); close(pf[1]);
        close(2);
        char *env[] = {"ANDROID_ROOT=/system", "ANDROID_DATA=/data", "LD_LIBRARY_PATH=/system/lib", 0};
        char *argv[] = {"dumpsys", "battery", 0};
        if (!chroot("/android") && !chdir("/")) execve("/system/bin/dumpsys", argv, env);
        _exit(127);
    }
    close(pf[1]);
    char b[2048];
    int n = 0;
    u32 t0 = msclock(1);
    while (n < (int)sizeof b - 1) {                     /* 2 s at most */
        u32 spent = msclock(1) - t0;
        if (spent >= 2000) break;
        struct pollfd p = {pf[0], POLLIN, 0};
        if (poll(&p, 1, (int)(2000 - spent)) <= 0) break;
        long r = read(pf[0], b + n, sizeof b - 1 - n);
        if (r <= 0) break;
        n += (int)r;
    }
    b[n] = 0;
    close(pf[0]);
    kill(d, SIGKILL);
    waitpid(d, 0, 0);
    for (const char *p = b; *p; p++) {
        if (same(p, "level:", 6)) {
            p += 6; while (*p == ' ') p++;
            int v = 0, k = 0;
            while (*p >= '0' && *p <= '9' && k++ < 3) v = v * 10 + (*p++ - '0');
            return k && v <= 100 ? v : -1;
        }
    }
    return -1;
}

/* the first interface's signal level in /proc/net/wireless (dBm; its "level" column), after two header lines */
static void wifisignal(void) {
    char t[1024];
    hw.wifi = 0;
    if (slurp("/proc/net/wireless", t, sizeof t) <= 0) return;
    const char *p = t;
    for (int i = 0; i < 2 && *p; i++) { while (*p && *p != '\n') p++; if (*p) p++; }
    while (*p == ' ') p++;
    while (*p && *p != ':' && *p != '\n') p++;
    if (*p != ':') return;
    p++;
    for (int col = 0; col < 3; col++) {                 /* status, link quality, level */
        while (*p == ' ') p++;
        if (col < 2) { while (*p && *p != ' ' && *p != '\n') p++; continue; }
        int neg = *p == '-'; if (neg) p++;
        int v = 0, k = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); k++; }
        if (!k) return;
        hw.dbm = neg ? -v : v;
        if (hw.dbm > 0) hw.dbm -= 256;                  /* the old unsigned style: 200 = -56 dBm */
        hw.wifi = 1;
    }
}

/* a reading from Darwin's RAM: the word at A, KIND 'v' AN00 (the battery voltage: this reading in the low half, the
 * one before in the high half, so the two are close), 't' BATT_TEMP (the low half; the high half 0). Darwin's reply
 * doesn't say which peek it answers, and now and then it answers the one before (after a busy reply, it seems):
 * the voltage then showed the word of AN04 (UNREG_CUR_MON, peeked here once) as 0.00 V. So a reply of the wrong shape counts as none, as one that doesn't come (busy
 * with the charge loop's request, say): tried once more, else the last reading OLD stays for up to 5 failed tries
 * (AGE counts them), so that a value doesn't blink to "--" or a wrong number; -1 when there is none */
static int fits(int kind, u32 v) {
    int lo = (int)(v & 0xffff), hi = (int)(v >> 16), d = lo - hi;
    if (kind == 'v') return lo > 0 && lo < 1024 && hi > 0 && hi < 1024 && d > -64 && d < 64;
    return hi == 0 && lo > 0 && lo < 1024;
}
static int peek(u32 a, int kind, int *age, int old) {
    u32 v;
    for (int t = 0; t < 2; t++)
        if (darwin && dpeek(a, &v) && fits(kind, v)) { *age = 0; return (int)(v & 0xffff); }
    return old >= 0 && ++*age <= 5 ? old : -1;
}
static void sample(int round) {
    static const u8 chans[3][2] = {{1, 11}, {1, 9}, {0, 3}};
    for (int i = 0; i < 3; i++) hw.a[i] = adcread(chans[i][0], chans[i][1]);
    hw.bv = peek(0x20003c98u, 'v', &hw.bvage, hw.bv);
    if (round % 5 == 0) hw.bt = peek(0x20002858u, 't', &hw.btage, hw.bt);
    if (round % 10 == 0) hw.level = batterylevel();
    wifisignal();
    hw.shots = shotpage ? (long)*(volatile u32 *)(shotpage + (SHOT_PA & 0xfff)) : -1;
    if (hw.shots > 10000000) hw.shots = -1;               /* not a count: the address isn't what we think */
    if (round % 10 == 0) {                                /* it changes only at a switch-off */
        u8 b[0x28];
        hw.saved = darwin && bkread(SHOT_BK, b, sizeof b) == sizeof b ? (long)rd32(b + 0x20) : -1;
    }

    char t[2048];
    hw.up = slurp("/proc/uptime", t, sizeof t) > 0 ? (long)after(t, "") : -1;     /* its first number */
    hw.on = -1;                                       /* since av-cam's thread started: /proc/PID/stat field 22, */
    static int av;                                    /* in clock ticks (USER_HZ, 100) since the cold start */
    if (!av || !isav(av)) av = avfind();
    if (av && hw.up >= 0) {
        char path[40];
        procpath(path, av, "stat");
        if (slurp(path, t, sizeof t) > 0) {
            const char *p = t, *q;
            for (q = t; *q; q++) if (*q == ')') p = q;   /* after the name, which may hold anything */
            for (int f = 2; f < 22 && *p; p++) if (*p == ' ') f++;
            unsigned long long st = 0;
            while (*p >= '0' && *p <= '9') st = st * 10 + (unsigned long long)(*p++ - '0');
            if (st && (long)(st / 100) <= hw.up) hw.on = hw.up - (long)(st / 100);
        }
    }
    hw.cpu = -1;
    if (slurp("/proc/stat", t, sizeof t) > 0 && same(t, "cpu ", 4)) {
        unsigned long long f[8] = {0}, tot = 0;
        const char *p = t + 4;
        for (int i = 0; i < 8; i++) {
            while (*p == ' ') p++;
            while (*p >= '0' && *p <= '9') f[i] = f[i] * 10 + (unsigned long long)(*p++ - '0');
            tot += f[i];
        }
        unsigned long long idle = f[3] + f[4];
        if (hw.ctot && tot > hw.ctot) hw.cpu = (int)(100 - (idle - hw.cidle) * 100 / (tot - hw.ctot));
        hw.ctot = tot; hw.cidle = idle;
    }
    hw.online[0] = 0;
    if (slurp("/sys/devices/system/cpu/online", hw.online, sizeof hw.online) > 0)
        for (char *p = hw.online; *p; p++) if (*p == '\n') *p = 0;
    hw.memtotal = hw.memused = 0;
    if (slurp("/proc/meminfo", t, sizeof t) > 0) {
        hw.memtotal = after(t, "MemTotal");
        unsigned long long avail = after(t, "MemFree") + after(t, "Buffers") + after(t, "Cached");
        hw.memused = hw.memtotal > avail ? hw.memtotal - avail : 0;
    }
    u32 st[24] = {0};                                         /* statfs64: ARM EABI layout, 84 bytes */
    hw.sdfree = hw.sdtotal = 0;
    if (sc(266 /* SYS_STATFS64 */, (long)SDCARD, 84, (long)st, 0, 0) == 0) {
        unsigned long long bs = st[1], blocks = st[2] | (unsigned long long)st[3] << 32, avail = st[6] | (unsigned long long)st[7] << 32;
        hw.sdtotal = bs * blocks; hw.sdfree = bs * avail;
    }
    hw.cw[0] = hw.sh[0] = 0;
    slurp(CWSTATUS, hw.cw, sizeof hw.cw);
    slurp(SHSTATUS, hw.sh, sizeof hw.sh);
    for (char *p = hw.cw; *p; p++) if (*p == '\n') *p = 0;
    for (char *p = hw.sh; *p; p++) if (*p == '\n') *p = 0;
}

/* ---- the EV dial (an easter egg: a bar along the bottom line) ----
 * The exposure compensation dial is a real potentiometer over two ADC lines (u1.7 and u1.8; KEY_AD_4/5), with
 * mechanical detents but every position in between readable. Below 0 u1.7 stays at ~982 and u1.8 rises from 0
 * (-3.0) to 982 (0.0); above 0 the other way round. The values at the detents, 1/3 EV apart (Peter's, measured):
 * about 1024/9 a step, except the last one, as neither line tops out at full scale. */
static const short evsteps[10] = {0, 116, 232, 346, 458, 570, 682, 792, 904, 982};
#define EVHALF 40                                     /* cells each side of the middle: 3 EV */
/* where the bar ends, in eighths of a cell from the middle: -8*EVHALF (-3 EV) to 8*EVHALF (+3 EV), 0 at 0.0 EV;
 * towards 0 (part of an eighth draws nothing), 0 without the ADC */
static int evbar(void) {
    int a = adcread(1, 7), b = adcread(1, 8);
    if (a < 0 || b < 0) return 0;
    int neg = b < a, v = neg ? b : a;                 /* the line that moves on this side */
    int t = 9 * 256;                                  /* 1/256ths of a third of a stop from the end (+-3.0) */
    if (v < evsteps[9] - 4)                           /* (a few counts of noise at 0.0: nothing) */
        for (int i = 0; i < 9; i++)
            if (v < evsteps[i + 1]) { t = i * 256 + (v - evsteps[i]) * 256 / (evsteps[i + 1] - evsteps[i]); break; }
    int e = (9 * 256 - t) * 8 * EVHALF / (9 * 256);   /* from the middle: 9 thirds = EVHALF cells */
    return neg ? -e : e;
}

/* ---- the rows ---- */
#define MAXROWS 255
struct row { const char *label; char value[80]; char help[400]; };
static struct row rows[MAXROWS];
static int nrows;

/* a thermistor's temperature (°C, rounded) from its ADC count N: pull-up RP, NTC R0 at 25 °C, B; -999 if out of range */
static int ntc(int n, double rp, double r0, double b) {
    if (n < 5 || n > 1018) return -999;
    double r = rp * n / (1023 - n);
    double t = 1.0 / (1.0 / 298.15 + __builtin_log(r / r0) / b) - 273.15;
    return (int)(t < 0 ? t - 0.5 : t + 0.5);
}
static const char *dash = "--";

static struct row *add(const char *label, const char *help) {
    struct row *r = &rows[nrows++];
    r->label = label; r->value[0] = 0;
    snprintf(r->help, sizeof r->help, "%s", help);
    return r;
}
static void gap(void) { struct row *r = &rows[nrows++]; r->label = 0; r->value[0] = r->help[0] = 0; }
static void more(struct row *r, const char *fmt, long long a, long long b) {
    int k = 0; while (r->help[k]) k++;
    snprintf(r->help + k, sizeof r->help - k, fmt, a, b);
}
static void hms(char *b, int n, long s) {
    if (s < 0) { snprintf(b, n, "%s", dash); return; }
    if (s >= 86400) snprintf(b, n, "%ldd %02ld:%02ld:%02ld", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60);
    else snprintf(b, n, "%02ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
}
/* "37 % " and a bar of 16 cells in eighths of a cell, for PCT */
static void bar(char *b, int n, int pct) {
    if (pct < 0) { snprintf(b, n, "%s", dash); return; }
    if (pct > 100) pct = 100;
    /* " ", then Fira Mono's eighth blocks (one is exactly a pixel wide on the camera's 8-pixel cells) up to the full
     * one; the bar's empty cells are U+00A0, so that both screens find the bar's cells (TRACKCELL) */
    static const char *const eighth[9] = {"\xc2\xa0", "\xe2\x96\x8f", "\xe2\x96\x8e", "\xe2\x96\x8d",
        "\xe2\x96\x8c", "\xe2\x96\x8b", "\xe2\x96\x8a", "\xe2\x96\x89", "\xe2\x96\x88"};
    int e = (pct * 128 + 50) / 100, k = snprintf(b, n, "%d %% ", pct);
    for (int i = 0; i < 16 && k < n; i++) {
        int m = e - 8 * i;
        k += snprintf(b + k, n - k, "%s", eighth[m < 0 ? 0 : m > 8 ? 8 : m]);
    }
}
static void temp(const char *label, const char *help, int n, double rp, double r0, double b) {
    struct row *r = add(label, help);
    int t = ntc(n, rp, r0, b);
    if (t == -999) snprintf(r->value, sizeof r->value, "%s", dash);
    else snprintf(r->value, sizeof r->value, "%d \xc2\xb0" "C", t);
    if (n >= 0) more(r, "\n\nRaw: %lld (%lld \xce\xa9)", n, n < 1023 ? (long long)(rp * n / (1023 - n) + 0.5) : 0);
}
static void build(void) {
    struct row *r;
    nrows = 0;
    r = add("Uptime", "Time since the camera last started from cold (a battery change, a crash).\n\n"
        "Switching off only suspends it, so the time it was off counts too.");
    hms(r->value, sizeof r->value, hw.up);
    r = add("Time switched on", "Time since the camera was last switched on.");
    hms(r->value, sizeof r->value, hw.on);
    r = add("Shutter count", "Photos taken over the camera's life.");
    if (hw.shots > 0) snprintf(r->value, sizeof r->value, "%ld", hw.shots);
    else if (hw.saved > 0) {                          /* no photo since switch-on: the stored count, less one */
        snprintf(r->value, sizeof r->value, "%ld", hw.saved - 1);
        more(r, "\n\nNo photo since switch-on: the count saved at the last switch-off.", 0, 0);
    } else snprintf(r->value, sizeof r->value, "%s", dash);
    gap();

    r = add("CPU load", "All 4 CPU cores together.");
    bar(r->value, sizeof r->value, hw.cpu);
    if (hw.cpu >= 0) more(r, "\n\n%lld %%.", hw.cpu, 0);
    if (hw.online[0]) { int k = 0; while (r->help[k]) k++; snprintf(r->help + k, sizeof r->help - k, " Cores online: %s.", hw.online); }
    r = add("Memory usage", "Linux sees only some of it, the rest is used by the DSP.");
    bar(r->value, sizeof r->value, hw.memtotal ? (int)(hw.memused * 100 / hw.memtotal) : -1);
    if (hw.memtotal) more(r, "\n\n%lld of %lld MB in use.", (long long)(hw.memused / 1024), (long long)(hw.memtotal / 1024));
    r = add("SD card usage", "Space used on the memory card.");
    bar(r->value, sizeof r->value, hw.sdtotal ? (int)((hw.sdtotal - hw.sdfree) * 100 / hw.sdtotal) : -1);
    if (hw.sdtotal) {
        unsigned long long f = hw.sdfree / 1000000, t = hw.sdtotal / 1000000;
        more(r, "\n\n%lld.%lld GB", (long long)(f / 1000), (long long)(f % 1000 / 100));
        more(r, " of %lld GB free.", (long long)(t / 1000), 0);
    }
    gap();

    temp("Image sensor", "IMAGER_TEMP1\n\nA thermistor behind the image sensor.", hw.a[0], 4700, 10000, 3400);
    temp("Shutter motor driver", "CHARGE_MOTOR_TEMP\n\nA thermistor motor driver for the shutter winding mechanism.", hw.a[1], 4700, 10000, 3400);
    temp("Image stabilisation", "AS_TEMPERATURE\n\nA thermistor on the image stabilisation unit.", hw.a[2], 47000, 47000, 4000);
    temp("Battery bay", "BATT_TEMP\n\nA thermistor on the flatcable assembly near the top place, read via the PMIC.", hw.bt, 4700, 10000, 3400);
    r = add("Viewfinder OLED", "EVF_TEMP\n\nA sensor inside the OLED panel, averaged over a minute. Only works while the viewfinder is on.");
    double et, er;
    if (evfmean(msclock(1), &et, &er)) {
        double t = evfdegrees(et, er);
        snprintf(r->value, sizeof r->value, "%d \xc2\xb0" "C", (int)(t < 0 ? t - 0.5 : t + 0.5));
        more(r, "\n\nRaw: %lld, reference %lld", (long long)(et + 0.5), (long long)(er + 0.5));
    } else snprintf(r->value, sizeof r->value, "%s", dash);
    gap();

    r = add("Battery level", "The battery charge as the stock firmware computes it.");
    if (hw.level >= 0) snprintf(r->value, sizeof r->value, "%d %%", hw.level);
    else snprintf(r->value, sizeof r->value, "%s", dash);
    r = add("Battery voltage", "Measured through a 100k/47k divider.");
    if (hw.bv >= 0) {
        long mv = (long)hw.bv * 3150 * 147 / (1024 * 47);  /* 3.15 V / 1024 a count, then the 100k/47k divider */
        long cv = (mv + 5) / 10;                         /* rounded to hundredths first: 7995 mV is 8.00 V */
        snprintf(r->value, sizeof r->value, "%ld.%02ld V", cv / 100, cv % 100);
        more(r, "\n\nRaw: %lld", hw.bv, 0);
    } else snprintf(r->value, sizeof r->value, "%s", dash);
    r = add("USB power", "USB controller charging state: port detection and current setting.");
    {
        const char *c = hw.cw;
        unsigned ma = 0;
        int svc = same(c, "on service ", 11), unk = same(c, "on unknown ", 11);
        if (same(c, "on charger ", 11) || same(c, "on computer ", 12) || svc || unk) {
            for (const char *p = c + (c[4] == 'o' ? 12 : 11); *p >= '0' && *p <= '9'; p++) ma = ma * 10 + (unsigned)(*p - '0');
            const char *what = svc ? "Service mode" : unk ? "Unknown" : c[4] == 'h' ? "Charger" : "Computer";
            if (!ma) snprintf(r->value, sizeof r->value, "%s, not charging", what);
            else if (ma >= 1000) snprintf(r->value, sizeof r->value, "%s, %u.%u A", what, ma / 1000, ma % 1000 / 100);
            else snprintf(r->value, sizeof r->value, "%s, %u mA", what, ma);
        } else if (eq(c, "on idle")) snprintf(r->value, sizeof r->value, "Unplugged");
        else if (eq(c, "on probing")) snprintf(r->value, sizeof r->value, "Probing...");
        else if (eq(c, "on wait")) snprintf(r->value, sizeof r->value, "Plugged in");
        else snprintf(r->value, sizeof r->value, "%s", c[0] && !eq(c, "off") ? "Error" : "Off");
        if (c[0] && !eq(c, "off")) { int k = 0; while (r->help[k]) k++; snprintf(r->help + k, sizeof r->help - k, "\n\nStatus:\n%s.", c); }
    }
    gap();

    /* the SSH loop's status while up: "up [IPV4] [IPV6] [(power saving on)]" (a7ssh.c); either address may be missing
     * (while Wi-Fi starts, IPv6 can be there before IPv4), so each by its form: with a ':' IPv6, else IPv4 */
    char v4[48] = "", v6[48] = "";
    if (same(hw.sh, "up ", 3)) {
        const char *p = hw.sh + 3;
        for (int w = 0; w < 4; w++) {
            char a[48]; int k = 0, colon = 0;
            while (*p == ' ') p++;
            if (*p == '(') break;                     /* " (power saving on)" after them */
            while (*p && *p != ' ') { if (*p == ':') colon = 1; if (k < 47) a[k++] = *p; p++; }
            a[k] = 0;
            char *d = colon ? v6 : v4;
            if (k && !d[0]) for (int i = 0; i <= k; i++) d[i] = a[i];
        }
    }
    r = add("Wi-Fi signal", "Above -60 dBm: good\nBelow -80 dBm: poor");
    if (hw.wifi) snprintf(r->value, sizeof r->value, "%d dBm", hw.dbm);
    else snprintf(r->value, sizeof r->value, "Off");
    static const char iphelp[] = "The camera's addresses on WiFi.";
    r = add("Legacy IPv4 (deprecated)", iphelp);
    if (v4[0]) snprintf(r->value, sizeof r->value, "%s", v4);
    else if (same(hw.sh, "up", 2)) snprintf(r->value, sizeof r->value, "%s", dash);   /* up, no IPv4 (yet) */
    else {
        const char *s = hw.sh;
        snprintf(r->value, sizeof r->value, "%s", eq(s, "connecting") ? "Connecting" : same(s, "waiting", 7) ?
            "Waiting" : same(s, "error", 5) ? "Error" : "Off");
        if (s[0] && !eq(s, "off")) { int k = 0; while (r->help[k]) k++; snprintf(r->help + k, sizeof r->help - k, " Status: %s.", s); }
    }
    r = add("IPv6", iphelp);
    snprintf(r->value, sizeof r->value, "%s", v6[0] ? v6 : dash);
}

/* ---- the screen (terminal) ---- */
#define W 80
#define H 25
enum { BLACK, BLUE, RED, WHITE, YELLOW, TRACK };    /* labels white, values yellow, a bar's cells on TRACK */
/* a bar's cells (bar): the eighth blocks and U+00A0, its empty ones */
#define TRACKCELL(c) (((c) >= 0x2588 && (c) <= 0x258f) || (c) == 0xa0)
static u32 gch[H][W];                             /* each cell's character: a Unicode code point */
static u8 gfg[H][W], gbg[H][W];

static int u8next(const char **s) {               /* the next code point of a UTF-8 string, 0 at the end */
    const u8 *p = (const u8 *)*s;
    int c = *p;
    if (!c) return 0;
    if (c < 0x80) { *s += 1; return c; }
    if (c < 0xe0 && p[1]) { *s += 2; return (c & 0x1f) << 6 | (p[1] & 0x3f); }
    if (c < 0xf0 && p[1] && p[2]) { *s += 3; return (c & 0x0f) << 12 | (p[1] & 0x3f) << 6 | (p[2] & 0x3f); }
    if (p[1] && p[2] && p[3]) { *s += 4; return (c & 0x07) << 18 | (p[1] & 0x3f) << 12 | (p[2] & 0x3f) << 6 | (p[3] & 0x3f); }
    *s += 1; return '?';
}
static int ulen(const char *s) { int n = 0; while (u8next(&s)) n++; return n; }
static void put(int row, int col, const char *s, int fg, int bg) {
    int c;
    while ((c = u8next(&s)) && col < W) {
        if (col >= 0) { gch[row][col] = (u32)c; gfg[row][col] = (u8)fg; gbg[row][col] = (u8)bg; }
        col++;
    }
}
static void hline(int row, int from, int to, const char *s) { for (int c = from; c <= to; c++) put(row, c, s, WHITE, BLUE); }

/* the blue-to-black gradient of the top line at column COL, the animation at step PHASE: a level 0..15, the blue
 * 0x00..0xff in steps of 0x11 (every blue the camera's 4-bit OSD plane has); colour GRAD + level */
#define GRAD 16
static int glevel(int col, int phase) {
    int d = (col + phase) % W, l = d < W / 2 ? d : W - d;
    return (l * 15 + W / 4) / (W / 2);
}
/* the title; its second year is the build's (A7_BUILT, "yyyy-mm-dd HH:MM:SS" UTC, from the Gradle build: settitle) */
#ifndef A7_BUILT
#define A7_BUILT "unknown"
#endif
static char title[] = "\xce\xb1" "7 hacks - Hardware monitor utility - Copyright \xc2\xa9 2026-2026 Peetz0r";
static void settitle(void) {
    static const char built[] = A7_BUILT;
    char *y = title; while (!same(y, "2026-", 5)) y++;
    y += 5;
    for (int i = 0; i < 4; i++) if (built[i] < '0' || built[i] > '9') return;     /* no build date: 2026 stays */
    for (int i = 0; i < 4; i++) y[i] = built[i];
}

static void toprow(int phase) {
    int tl = ulen(title), t0 = (W - tl) / 2;
    const char *s = title;
    for (int c = 0; c < W; c++) {
        int g = GRAD + glevel(c, phase);
        if (c >= t0 && c < t0 + tl) {            /* the title: white, on the gradient */
            gch[0][c] = (u32)u8next(&s); gfg[0][c] = WHITE; gbg[0][c] = (u8)g;
        }
        else put(0, c, "\xe2\x96\x88", g, g);    /* a full block in that blue */
    }
}

/* where a row's value starts: its right edge at column 48, but never closer than 2 to the label (a long IPv6
 * address then runs on towards the panel's edge) */
static int vcol(const char *label, const char *value) {
    int c = 49 - ulen(value), min = 3 + ulen(label) + 2;
    return c < min ? min : c;
}

/* the bottom line: the EV dial's bar (evbar's E) from the middle, yellow; nothing (all blue) at 0.0 EV. Left of
 * the middle a partial cell is a left block in blue on yellow (there are no right-aligned eighth blocks). As the
 * app's HwMonitor.evRow. */
static void evrow(int e) {
    for (int c = 0; c < W; c++) { gch[H - 1][c] = ' '; gfg[H - 1][c] = WHITE; gbg[H - 1][c] = BLUE; }
    int m = e < 0 ? -e : e, full = m / 8, part = m % 8;
    for (int i = 0; i < full && i < EVHALF; i++) put(H - 1, e < 0 ? EVHALF - 1 - i : EVHALF + i, "\xe2\x96\x88", YELLOW, BLUE);
    if (part && full < EVHALF) {
        int c = e < 0 ? EVHALF - 1 - full : EVHALF + full;
        gch[H - 1][c] = 0x2590u - (u32)(e < 0 ? 8 - part : part);     /* U+258F 1/8 .. U+2589 7/8, from the left */
        gfg[H - 1][c] = (u8)(e < 0 ? BLUE : YELLOW); gbg[H - 1][c] = (u8)(e < 0 ? YELLOW : BLUE);
    }
}

/* the frame, the rows from TOP (the selected one, SEL, on red; -1 none), the help panel with SEL's help (or HELP,
 * wrapped), the footer; the bottom line (the EV bar) is evrow's: as the app's screen (HwMonitor.draw) */
#define VISIBLE 20                                    /* rows 2 to 21 */
static void frame(int sel, int top, const char *help, const char *footer) {
    if (sel >= 0 && sel < nrows && rows[sel].label) help = rows[sel].help;
    for (int r = 1; r < H - 1; r++) for (int c = 0; c < W; c++) { gch[r][c] = ' '; gfg[r][c] = WHITE; gbg[r][c] = BLUE; }
    put(1, 0, "\xe2\x95\x94", WHITE, BLUE); hline(1, 1, 78, "\xe2\x95\x90"); put(1, 53, "\xe2\x95\xa4", WHITE, BLUE); put(1, 79, "\xe2\x95\x97", WHITE, BLUE);
    for (int r = 2; r <= 21; r++) { put(r, 0, "\xe2\x95\x91", WHITE, BLUE); put(r, 53, "\xe2\x94\x82", WHITE, BLUE); put(r, 79, "\xe2\x95\x91", WHITE, BLUE); }
    put(5, 53, "\xe2\x94\x9c", WHITE, BLUE); hline(5, 54, 78, "\xe2\x94\x80"); put(5, 79, "\xe2\x95\xa2", WHITE, BLUE);
    put(22, 0, "\xe2\x95\x9a", WHITE, BLUE); hline(22, 1, 78, "\xe2\x95\x90"); put(22, 53, "\xe2\x95\xa7", WHITE, BLUE); put(22, 79, "\xe2\x95\x9d", WHITE, BLUE);
    put(3, 54 + (25 - 9) / 2, "Help Item", WHITE, BLUE);
    put(23, (W - ulen(footer)) / 2, footer, WHITE, BLUE);
    for (int i = 0; i < VISIBLE && top + i < nrows; i++) {
        const struct row *rw = &rows[top + i];
        if (!rw->label) continue;
        int bg = top + i == sel ? RED : BLUE;
        if (bg == RED) for (int c = 2; c < 50; c++) gbg[2 + i][c] = RED;
        put(2 + i, 3, rw->label, WHITE, bg);
        int vc = vcol(rw->label, rw->value);
        put(2 + i, vc, rw->value, YELLOW, bg);
        for (int c = vc; c < W && bg == BLUE; c++) if (TRACKCELL(gch[2 + i][c])) gbg[2 + i][c] = TRACK;
    }
    if (top > 0) put(2, 50, "\xe2\x96\xb2", WHITE, BLUE);                    /* more above, more below */
    if (top + VISIBLE < nrows) put(1 + VISIBLE, 50, "\xe2\x96\xbc", WHITE, BLUE);
    /* the help text, word by word, 21 wide from column 56, rows 7 to 21; a newline starts a new line (two: an empty
     * one between), a word longer than a line is broken with a hyphen */
    int cp[512], n = 0, row = 7, col = 0;
    for (const char *p = help; n < 512 && (cp[n] = u8next(&p)); n++) {}
    for (int i = 0; i < n && row <= 21;) {
        while (i < n && cp[i] == ' ') i++;
        if (i < n && cp[i] == '\n') { row++; col = 0; i++; continue; }
        int j = i; while (j < n && cp[j] != ' ' && cp[j] != '\n') j++;
        int wl = j - i;
        if (!wl) break;
        if (col && col + 1 + wl > 21) { row++; col = 0; }
        else if (col) col++;
        while (row <= 21 && wl > 21 - col) {          /* too long for the line: a piece, a hyphen */
            int k = 21 - col - 1;
            for (int m = 0; m < k; m++) gch[row][56 + col + m] = (u32)cp[i + m];
            gch[row][56 + col + k] = '-';
            i += k; wl -= k; row++; col = 0;
        }
        if (row > 21) break;
        for (int m = 0; m < wl; m++) gch[row][56 + col + m] = (u32)cp[i + m];
        col += wl; i += wl;
    }
}

static char obuf[40000];
static int olen;
static void o(const char *s) { while (*s && olen < (int)sizeof obuf - 1) obuf[olen++] = *s++; }
static void flush(void) { sc(SYS_WRITE, 1, (long)obuf, olen, 0, 0); olen = 0; }
static void emit(int from, int to) {                /* rows FROM..TO to the terminal */
    /* every colour as 24-bit RGB: the terminal's own palette has its own idea of "blue" */
    static const u8 rgb[6][3] = {{0, 0, 0}, {0, 0, 0xaa}, {0xaa, 0, 0}, {0xff, 0xff, 0xff}, {0xff, 0xff, 0x55},
                                 {0, 0, 0x55}};                                         /* CGA's, as the app's */
    char b[16];
    for (int r = from; r <= to; r++) {
        snprintf(b, sizeof b, "\033[%d;1H", r + 1); o(b);
        int f = -1, g = -1;
        for (int c = 0; c < W; c++) {
            if (gfg[r][c] != f || gbg[r][c] != g) {   /* the gradient's blues as 24-bit colour */
                f = gfg[r][c]; g = gbg[r][c];
                char e[64];
                int fr = f >= GRAD ? 0 : rgb[f][0], fgr = f >= GRAD ? 0 : rgb[f][1], fb = f >= GRAD ? (f - GRAD) * 17 : rgb[f][2];
                int br = g >= GRAD ? 0 : rgb[g][0], bgr = g >= GRAD ? 0 : rgb[g][1], bb = g >= GRAD ? (g - GRAD) * 17 : rgb[g][2];
                snprintf(e, sizeof e, "\033[38;2;%d;%d;%d;48;2;%d;%d;%dm", fr, fgr, fb, br, bgr, bb);
                o(e);
            }
            u32 cp = gch[r][c] == 0xa0 ? ' ' : gch[r][c];
            char u[5] = {0};
            if (cp < 0x80) u[0] = (char)cp;
            else if (cp < 0x800) { u[0] = (char)(0xc0 | cp >> 6); u[1] = (char)(0x80 | (cp & 0x3f)); }
            else if (cp < 0x10000) { u[0] = (char)(0xe0 | cp >> 12); u[1] = (char)(0x80 | (cp >> 6 & 0x3f)); u[2] = (char)(0x80 | (cp & 0x3f)); }
            else { u[0] = (char)(0xf0 | cp >> 18); u[1] = (char)(0x80 | (cp >> 12 & 0x3f)); u[2] = (char)(0x80 | (cp >> 6 & 0x3f)); u[3] = (char)(0x80 | (cp & 0x3f)); }
            o(u);
        }
    }
    flush();
}

static void begin(int round) {
    if (!adc && round == 0) adcopen();
    if (!shotpage && round == 0) shotpage = physmap(SHOT_PA & ~0xfffu, 0x1000);
    if (round == 0) { darwin = uopen() == 0; dstep = 0x8000 | (usnow() & 0x3fff); hw.bv = hw.bt = -1; }
}

/* the next row with an item from FROM in direction DIR, or FROM if there is none */
static int nextrow(int from, int dir) {
    for (int i = from + dir; i >= 0 && i < nrows; i += dir) if (rows[i].label) return i;
    return from;
}
/* a key from the terminal within MS: 'u' up, 'd' down, 'q' quit, 0 none (or another key) */
static int key(int ms) {
    struct pollfd p = {0, POLLIN, 0};
    if (poll(&p, 1, ms) <= 0) return 0;
    char k[8];
    long n = read(0, k, sizeof k);
    if (n <= 0) return 0;
    if (k[0] == 'q' || k[0] == 'Q') return 'q';
    if (k[0] == 'k' || k[0] == 'K') return 'u';
    if (k[0] == 'j' || k[0] == 'J') return 'd';
    if (n >= 3 && k[0] == 27 && (k[1] == '[' || k[1] == 'O')) return k[2] == 'A' ? 'u' : k[2] == 'B' ? 'd' : 0;
    return 0;
}

int hwmonitor(void) {
    hold(1);                                          /* Ctrl+C (SIGINT) and SIGTERM: looked for every 100 ms */
    begin(0);
    settitle();
    /* keys: the terminal's raw mode, while we run (Ctrl+C still a signal, Ctrl+Z off: it would leave it raw) */
    struct termios was, raw;
    int keys = isatty(0) && tcgetattr(0, &was) == 0;
    if (keys) {
        raw = was;
        raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0; raw.c_cc[VSUSP] = 0;
        keys = tcsetattr(0, TCSANOW, &raw) == 0;
    }
    o("\033[?25l\033[2J"); flush();
    static const char help[] = "Temperatures, battery, CPU, memory and a few more, read once a second.";
    const char *footer = keys ? "UP/DOWN: scroll    Q: quit" : "Ctrl+C: quit";
    int sel = -1, top = 0, quit = 0;
    evrow(evbar());
    for (int round = 0; !stopping() && !quit; round++) {
        sample(round);
        build();
        if (keys && (sel < 0 || sel >= nrows || !rows[sel].label)) sel = nextrow(-1, 1);
        frame(sel, top, help, footer);
        for (int t = 0; t < 10 && !stopping() && !quit; t++) {
            u32 t0 = msclock(1);
            toprow((int)(msclock(1) / 100));
            evrow(evbar());
            emit(0, t == 0 ? H - 1 : 0);        /* the whole screen with new readings, else the top line... */
            if (t) emit(H - 1, H - 1);          /* ...and the EV bar */
            u32 spent;
            while ((spent = msclock(1) - t0) < 100 && !quit) {
                u32 left = 100 - spent < 50 ? 100 - spent : 50;     /* every 50 ms: evftick */
                int k = keys ? key((int)left) : (nap(left), 0);
                evftick();
                if (k == 'q') quit = 1;
                else if (k) {                       /* the selection moved: the rows in view, the screen again */
                    sel = nextrow(sel, k == 'u' ? -1 : 1);
                    if (sel < top) top = sel;
                    if (sel >= top + VISIBLE) top = sel - VISIBLE + 1;
                    frame(sel, top, help, footer);
                    emit(1, H - 2);
                }
            }
        }
    }
    o("\033[0m\033[25;1H\n\033[?25h"); flush();    /* the screen stays: the cursor below it, colours reset */
    if (keys) tcsetattr(0, TCSANOW, &was);
    return 0;
}

/* ---- the app's loop ---- */
static char fbuf[MAXROWS * 520];
/* the rows to HWSTATUS once a second; the EV bar (evbar, a number) to HWSTATUS.ev every 50 ms when it changed */
int hwloop(void) {
    hold(1);
    begin(0);
    int laste = 1 << 30;
    for (int round = 0; round < LOOP_ROUNDS && !stopping(); round++) {
        u32 t0 = msclock(1);
        sample(round);
        build();
        int k = 0;
        for (int i = 0; i < nrows; i++) {
            if (rows[i].label) {                  /* a newline in the help as the two characters \n (one line a row) */
                k += snprintf(fbuf + k, sizeof fbuf - k, "%s\t%s\t", rows[i].label, rows[i].value);
                for (const char *h = rows[i].help; *h && k < (int)sizeof fbuf - 3; h++) {
                    if (*h == '\n') { fbuf[k++] = '\\'; fbuf[k++] = 'n'; }
                    else fbuf[k++] = *h == '\t' ? ' ' : *h;
                }
            }
            if (k < (int)sizeof fbuf - 2 && i + 1 < nrows) fbuf[k++] = '\n';
        }
        fbuf[k] = 0;
        statusto(HWSTATUS, HWSTATUS ".t", fbuf);
        for (u32 t = 1; t <= 20 && !stopping(); t++) {
            evftick();
            int e = evbar();
            if (e != laste) { char b[12]; snprintf(b, sizeof b, "%d", e); statusto(HWSTATUS ".ev", HWSTATUS ".evt", b); laste = e; }
            u32 spent = msclock(1) - t0;
            if (spent < 50 * t) nap(50 * t - spent);
        }
    }
    return 0;
}
