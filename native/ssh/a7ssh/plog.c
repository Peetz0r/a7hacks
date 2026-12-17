/* plog.c: the UI's power-off reason, from Sony's debug print buffer (see a7ssh.c).
 *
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
 * it wasn't seen at all.) SIGUSR1 does the same teardown as a test and logs how long it took. */
#include "a7ssh.h"

/* ---- the UI's power-off reason in Sony's debug print buffer (see the top of this file) ---- */
struct plogbuf plog = {-1};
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
void ploginit(void) {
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
int offsoon(void) {
    static int n;
    int off = 0;
    if (plog.fd >= 0) { double t = plogscan(&off); if (t > plog.last) plog.last = t; }
    return off || (n++ % 2 == 0 && suspending() == 1);
}
