/* charge.c: charging while the camera is on (--charge-loop; A7HACKS.INI [charge_while_on], switch "charge").
 *
 * The camera charges its battery from USB only while it is off: switching on stops the charger (Darwin, the power
 * microcontroller, owns it), and any USB cable plugged in while on starts the UI's USB mode, which with a charger or
 * a power bank ends in "Check the connected device." and a camera that can't be used. This loop does three things:
 *
 * 1. Keeps the UI from hearing about the cable on its own. The UI learns of it from UsbControl (libUsbControl.so, in
 *    im.elf): sendJackStatusToInput sends the input service a key-like event per jack (key code 0x0700000N, status),
 *    and needToSendStatusToInput lets it through unless jack 2 and UsbControl's gate byte (object +0xe4, Sony's
 *    STOP/START_CID_NOTIFICATION messages) is set. Its "bne" for "not jack 2" (0x1286c) becomes a nop, so the gate
 *    holds back every jack, and the gate is set. UsbControl itself still keeps each jack's state: jack 1 (+0xd0) is
 *    USB power, 0 or 1, the same for a charger and a computer.
 * 2. Tells the UI itself, when it should: the same message UsbControl would send (16 bytes {key code, 0, status, 0}
 *    to the input service's queue 0x007a0020, sender word 0x00ca8192), through /dev/uipc (Sony's OSAL queues, the
 *    kernel side of libosal_uipc.so). The input service only acts on a change, so "1" always goes after a "0".
 *    On a plug-in the loop sends 0 then 1, and the UI starts USB mode as usual: its USB gadget comes up 1 to 1.6 s
 *    later (measured 2026-12-20; the USB controller's line in /proc/interrupts, 227, has its name f_usb20hdc_udc
 *    only while the gadget is up), and a computer starts talking at once (the line counts hundreds; a charger or
 *    power bank none). So the probe waits for the gadget (GADGETMS at most), then counts for PROBEMS: fewer than
 *    HOSTIRQ is no computer, so "0" again, which takes the UI out of USB mode (and its error screen), and the camera
 *    stays usable. (Counting from the "1" instead took a slow UI for a charger, and its "0" in the middle of
 *    starting USB mode seemed to leave the UI ignoring the next plug-in.) No gadget at all: the UI didn't start USB
 *    mode; then nothing is known, and the computer's current is the safe one ("on unknown MA"). On an unplug: "0".
 * 3. Sets Darwin's charger: its adjust command 0xa0 (USB_CHG_IC_SET, 3 bytes for the charger chip's registers 4, 5
 *    and 6, ORed onto its cache & f8 / 30 / f8) with Sony's own settings for charging while off from a charger:
 *    {I, 0x8a, 0}, I the input current limit: 1 500 mA, 2 900 mA, 3 1.5 A (measured 450, 860, 1400 mA); 4 is no
 *    2 A but sticks the chip at ~450 mA until a real unplug, so never; "off" is {3, 0x82, 0}: input off. Sent as
 *    adjstctl.elf would (block 0x0d20), without it: 0x140 bytes {01 01 step16 len32 0040 .. block16@0x18
 *    code16@0x1a data@0x1c} to Darwin's queue 0x002804be (sender 0x00dc0000), synchronously; the reply comes back in
 *    the same buffer {mode, res, ..}. Darwin runs a command only when its step differs from the one before (reset at
 *    every switch-on), so each gets the next number. Darwin only detects the kind of port (charger or computer)
 *    while off, so all the loop knows is "a computer answered" or not: [charge_while_on] current_computer and
 *    current_charger (off, 500, 900, 1400 mA; the switches file's "charge=CHARGER,COMPUTER").
 *
 * Every change of jack 1 goes to the UI, as UsbControl would have sent it. (An earlier version ignored a change
 * without a VBUS count unless a computer was in: after a switch-on that left the UI, which waits to hear about a cable
 * that is in, hung (no OSD, im.elf's grm_gpe thread busy) until the cable was pulled; seen twice on 2026-12-20.)
 * - With a VBUS count (a cable moved): 0 -> 1 as "0" then "1" and a probe as above, 1 -> 0 as "0".
 * - Without one, the cable is the same: UsbControl changed it itself (Sony's service mode, pmca's USB shell and camsh,
 *   sets every jack to 0 while it has USB and puts them back at its end; a switch-off does the same). 1 -> 0 from a
 *   computer is the service mode starting ("on service"); 0 -> 1 is the port from before again: a computer (or not
 *   known) gets "0" then "1" and no probe (after the service mode the UI may take longer than the probe to start USB
 *   mode: a probe then saw no computer and its "0" ended USB mode, 2026-12-20), a charger stays one, unheard.
 * The VBUS count goes to the event log.
 * Once a second it reads the switches file again: new currents (the settings' Apply) take effect at once, also for a
 * cable that is in. Every 10 s while plugged in it reads Darwin's register cache back (peek 0x20002838) and sends the
 * setting again if Darwin has changed it (a peek Darwin doesn't answer, busy with another request such as the
 * hardware monitor's, says nothing: tried again a second later). A cable already in when the loop starts is left as it is (its USB mode may
 * be a computer's, which a "0" would end) until it changes.
 *
 * Just as often, while charging, it looks at Darwin's "battery empty" bit (unlatch). Darwin measures the battery once a
 * second, and after 11 readings in a row under its limit (748, about 7.2 V) it reports 0% instead of what the
 * battery's own chip says, until the next switch-on (or an AC adapter): Sony's camera never charges while on. So a
 * battery that got that low stayed at 0% however full it was charged, and apps couldn't be installed (that takes more
 * than 10%). The loop clears the bit once the voltage is EMPTYUP over the limit; under it again, Darwin sets it again.
 *
 * Switching off and on (a suspend): the loop, frozen meanwhile, may see both, one or neither of UsbControl's changes
 * around it, so after a switch-on it tells the UI afresh from jack 1 as it is: "0", "1" and a probe (a computer then
 * gets USB mode again, as without us; Darwin, which forgets the charger setting at a switch-on, gets it at the probe's
 * end), or just "0". The clocks don't show a suspend here: CLOCK_MONOTONIC, CLOCK_BOOTTIME and /proc/uptime all count
 * the time switched off (measured 2026-12-20). But av-cam's kernel threads are made anew at every switch-on and at no
 * other time (the same in playback, the menu and movie mode): the loop keeps the pid of "liro-kliro_1" and looks at its
 * /proc/PID/comm every round; when it has gone, it looks for the new one (twice a second) and, found, that is a
 * switch-on.
 *
 * Sony's service mode leaves jack 1 at 0 while it has USB, so the loop then sees no cable. But the computer keeps the
 * USB controller busy (an idle camsh session: 2 interrupts every 2 s; a charger or no cable: none): controller
 * interrupts in two 2 s windows in a row, with jack 1 at 0 and no VBUS change, is "on service MA" (charging at the
 * computer's current); a VBUS change meanwhile is an unplug, and its end (jack 1 back to 1) a plug-in as above.
 *
 * Events (jack changes with the VBUS count, what the UI is told, switch-offs and -ons, Darwin's charger, the status)
 * go to /android/dev/a7hacks.cw.log with the time (CLOCK_MONOTONIC s.ms); over 64 KB it becomes .log.1 and a new one
 * starts. RAM (tmpfs), so it survives switching off, not a reboot.
 *
 * All of it in im.elf's memory through /proc/PID/mem (a write there gives im.elf a copy of its own of the code page)
 * and in Darwin's RAM; a reboot undoes it. Before writing, the loop checks libUsbControl.so's size, the patched
 * function's bytes (Sony's or ours, by hash), the object's vtable and its jack key table. A stop (SIGTERM, the app)
 * puts Sony's code back and opens the gate; the charger keeps its setting until the next unplug or switch-on.
 * Status (/android/dev/a7hacks.cw): "on idle" | "on probing" | "on computer MA" | "on charger MA" | "on service MA" (a
 * computer in Sony's service mode) | "on unknown MA" (the UI didn't start USB mode: see the probe) | "on wait" (a cable that was in at the start) | "off" | "error ..." (nothing
 * changed then, or what was, put back).
 */
#include <stdarg.h>
#include <stdio.h>
#include "a7hacks.h"

#define UC_LIB "/usr/lib/libUsbControl.so"
#define UC_SIZE 94212u
#define UC_INST 0x1eaa8u          /* UsbControl::GetInstance's object pointer (data) */
#define UC_VTBL 0x1e100u          /* the object's vtable */
#define UC_FN 0x12862u            /* needToSendStatusToInput, 0x32 bytes */
#define UC_FNLEN 0x32
#define UC_BNE 0x1286cu           /* its "bne" for jack != 2: 0c d1, ours 00 bf (nop) */
#define UC_HSONY 0x0f6dfd88u      /* fnv of the function, Sony's and ours */
#define UC_HOURS 0x4aef015eu
#define O_KEYS 0xb8               /* the object: jack -> key code table {jack, code} x count */
#define O_NKEYS 0xbc
#define O_JACK1 0xd0              /* jack 1's state: 1 = USB power */
#define O_GATE 0xe4
#define INQ 0x007a0020u           /* the input service's queue (and pool), UsbControl's sender word */
#define INSENDER 0x00ca8192u
#define IRQ_UDC "227:"            /* the USB controller (f_usb20hdc_udc; the name goes while unplugged) */
#define IRQ_VBUS "232:"           /* VBUS changes (fusb_usb_vbus): one per real plug-in or unplug */
#define HOSTIRQ 10                /* this many controller interrupts in PROBEMS: a computer */
#define PROBEMS 2000u             /* counted from the gadget coming up */
#define GADGETMS 10000u           /* the longest wait for it */
#define UDCNAME "f_usb20hdc_udc"  /* the controller's line has its name while the gadget is up */
#define CHECKMS 10000u            /* Darwin's charger setting read back this often while plugged in */
#define DBATT 0x20003c90u         /* Darwin's battery state: +3 the battery in use (low 4 bits), +0x1a the "empty" limit,
                                   * +0x1c and +0x1e the last two readings (10-bit ADC, the load made up for), +0x26 the
                                   * "empty" bits (bit 0 battery 1), +0x24 and +0x27 other values in the same word */
#define EMPTYBIT 0x00010000u      /* battery 1's, in the word at +0x24 */
#define EMPTYUP 20                /* readings this far over the limit (about 0.2 V): not empty (any more) */

#define CWLOG CWSTATUS ".log"

/* one line to the event log, with the time */
__attribute__((format(printf, 1, 2))) static void cwlog(const char *fmt, ...) {
    char t[160];
    u32 ms = msclock(1);
    int k = snprintf(t, sizeof t, "%u.%03u ", ms / 1000, ms % 1000);
    va_list ap;
    va_start(ap, fmt);
    k += vsnprintf(t + k, sizeof t - k, fmt, ap);
    va_end(ap);
    if (k > (int)sizeof t - 2) k = (int)sizeof t - 2;
    t[k++] = '\n';
    int f = sc(SYS_OPEN, (long)CWLOG, 01 | 0100 | 02000 /* O_WRONLY|O_CREAT|O_APPEND */, 0644, 0, 0);
    if (f < 0) return;
    long long end = 0;
    if (sc(SYS_LLSEEK, f, 0, 0, (long)&end, 2) == 0 && end > 65536) {      /* full: the old one aside, a new one */
        sc(SYS_CLOSE, f, 0, 0, 0, 0);
        sc(SYS_RENAME, (long)CWLOG, (long)CWLOG ".1", 0, 0, 0);
        f = sc(SYS_OPEN, (long)CWLOG, 01 | 0100 | 02000, 0644, 0, 0);
        if (f < 0) return;
    }
    sc(SYS_WRITE, f, (long)t, k, 0, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
}
static void cwstatus(const char *s) {
    statusto(CWSTATUS, CWSTATUS ".t", s);
    cwlog("status %s", s);
}
static int stopping(void) {
    u32 set[2] = {0, 0};
    return sc(SYS_RT_SIGPENDING, (long)set, 8, 0, 0, 0) == 0 && (set[0] & (1u << (15 - 1) | 1u << (2 - 1)));
}
static void nap(u32 ms) { long ts[2] = {(long)(ms / 1000), (long)(ms % 1000) * 1000000L}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }

/* ---- im.elf's memory, through /proc/PID/mem ---- */
static int pmf = -1;
static int pmio(u32 va, u8 *b, int n, int wr) {
    long long at = 0;
    if (pmf < 0 || sc(SYS_LLSEEK, pmf, 0, (long)va, (long)&at, 0) != 0) return -1;
    return sc(wr ? SYS_WRITE : SYS_READ, pmf, (long)b, n, 0, 0) == n ? 0 : -1;
}
static int pm32(u32 va, u32 *v) { u8 b[4]; if (pmio(va, b, 4, 0)) return -1; *v = rd32(b); return 0; }
static u32 ucbase;
static void ucline(const struct mapline *m) {
    if (!ucbase && m->off == 0 && m->x == 'x' && m->n >= 16 && starts(m->path + m->n - 16, 16, "libUsbControl.so")) ucbase = m->s;
}

/* ---- the input service, through /dev/uipc (uipc.c) ---- */
/* jack 1 = STATUS to the input service, as UsbControl's sendJackStatusToInput */
static int ujack(u32 status) {
    cwlog("to the UI: jack 1 = %u", status);
    u8 *m = ualloc(INQ, INSENDER, 16);
    if (!m) { cwlog("  (no message buffer)"); return -1; }
    wr32(m, 0x07000001u); wr32(m + 8, status);
    u32 fb[2] = {INQ, (u32)m};
    if (uio(0x80000004u, fb)) { ufree(INQ, m); return -1; }
    return 0;
}
/* Darwin's charger as MA wants it (0: input off); 1 if done */
static const u8 *chgbytes(u32 ma) {
    static const u8 off[3] = {3, 0x82, 0}, i1[3] = {1, 0x8a, 0}, i2[3] = {2, 0x8a, 0}, i3[3] = {3, 0x8a, 0};
    return ma >= 1400 ? i3 : ma >= 900 ? i2 : ma >= 500 ? i1 : off;
}
static int chgset(u32 ma) {
    int r = udarwin(0x40a0, chgbytes(ma), 3, 0);
    cwlog("charger %u mA: Darwin res %d", ma, r);
    return r == 1;
}
/* Darwin's register cache (0x20002839: reg 4, 5) already as MA wants it */
/* 1 yes, 0 no; Darwin's res (busy: 0x88, another request in flight, the monitor's say) as a negative number when the
 * peek didn't get an answer: then nothing is known */
static int chgis(u32 ma) {
    static const u8 peek[4] = {0x38, 0x28, 0x00, 0x20};
    u8 r[8];
    int res = udarwin(0x00ce, peek, 4, r);
    if (res != 1) return res < 0 ? -1000 : -res;
    const u8 *w = chgbytes(ma);
    return (r[1] & 7) == w[0] && (r[2] & 0x0f) == (w[1] & 0x0f);
}

/* Darwin's word at A, twice the same: a peek at the same moment as another process's (the hardware monitor's) can get
 * the other one's answer. 1 if done */
static int dsame(u32 a, u32 *v) {
    u32 w = 0;
    int have = 0;
    for (int i = 0; i < 6; i++) {
        if (i) nap(20);
        if (!dpeek(a, v)) { have = 0; continue; }
        if (have && *v == w) return 1;
        w = *v; have = 1;
    }
    return 0;
}
static int emptyword(u32 *w) {                        /* the word with the "empty" bits, if it looks like it */
    return dsame(DBATT + 0x24, w) && (*w & 0xffff) < 0x400 && (*w >> 16 & 0xff) < 8 && *w >> 24 < 8;
}
/* Darwin's "battery empty" bit cleared, when the voltage says otherwise (see the top) */
static void unlatch(void) {
    static int waiting;                               /* said that it is set but the voltage still low */
    u32 w, use, lim, v;
    if (!emptyword(&w)) return;                       /* not known: next time */
    if (!(w & EMPTYBIT)) { waiting = 0; return; }
    if (!dsame(DBATT, &use) || (use >> 24 & 15) != 1) return;       /* the readings are battery 1's */
    if (!dsame(DBATT + 0x18, &lim) || !dsame(DBATT + 0x1c, &v)) return;
    u32 l = lim >> 16, v0 = v & 0xffff, v1 = v >> 16;
    if (l < 600 || l > 900 || v0 > 0x3ff || v1 > 0x3ff) return;
    if (v0 < l + EMPTYUP || v1 < l + EMPTYUP) {
        if (!waiting) cwlog("Darwin says battery empty: %u, limit %u, left", v0, l);
        waiting = 1;
        return;
    }
    if (!emptyword(&w) || !(w & EMPTYBIT)) return;    /* as it is now, for the other values in it */
    u8 p[8];
    wr32(p, DBATT + 0x24); wr32(p + 4, w & ~EMPTYBIT);
    int r = udarwin(0x00cf, p, 8, 0);
    int ok = emptyword(&w) && !(w & EMPTYBIT);
    cwlog("Darwin's battery empty bit cleared (%u, limit %u): res %d, %s", v0, l, r, ok ? "done" : "not seen: again later");
    waiting = 0;
}

/* interrupt NAME's ("227:") count, from /proc/interrupts (0 while it can't be read) */
static int named;                 /* whether the last line irqcount found had UDCNAME on it */
static u32 irqcount(const char *name) {
    static char t[16384];
    named = 0;
    int f = sc(SYS_OPEN, (long)"/proc/interrupts", 0, 0, 0, 0);
    if (f < 0) return 0;
    int n = 0, r;
    while (n < (int)sizeof t - 1 && (r = sc(SYS_READ, f, (long)(t + n), (long)sizeof t - 1 - n, 0, 0)) > 0) n += r;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        if (i && t[i - 1] != '\n') continue;
        int j = i; while (j < n && t[j] == ' ') j++;
        if (j + 4 > n || !same(t + j, name, 4)) continue;
        j += 4; while (j < n && t[j] == ' ') j++;
        u32 v = 0; while (j < n && t[j] >= '0' && t[j] <= '9') v = v * 10 + (u32)(t[j++] - '0');
        int k = 0; while (UDCNAME[k]) k++;
        for (int e = j; e + k <= n && t[e] != '\n'; e++) if (same(t + e, UDCNAME, k)) { named = 1; break; }
        return v;
    }
    return 0;
}

/* the patch: 1 ours, 0 Sony's, -1 neither (left alone) */
static u32 obj;
static int ucstate(void) {
    u8 b[UC_FNLEN];
    if (pmio(ucbase + UC_FN, b, UC_FNLEN, 0)) return -1;
    u32 h = fnv(b, UC_FNLEN);
    return h == UC_HOURS ? 1 : h == UC_HSONY ? 0 : -1;
}
static int ucput(int ours) {                         /* gate first on, last off: never ours without it */
    static const u8 nop[2] = {0x00, 0xbf}, bne[2] = {0x0c, 0xd1};
    u8 g = (u8)ours;
    if (ours && pmio(obj + O_GATE, &g, 1, 1)) return -1;
    if (pmio(ucbase + UC_BNE, (u8 *)(ours ? nop : bne), 2, 1)) return -1;
    if (!ours && pmio(obj + O_GATE, &g, 1, 1)) return -1;
    return ucstate() == ours ? 0 : -1;
}
/* finds im.elf's UsbControl and checks it; 0 if all is as expected */
static int pid_;
static const char *ucfind(void) {
    findprocs(0);
    if (!npids) return "error noui";
    pid_ = pids[0];
    ucbase = 0; eachmap(pid_, ucline);
    if (!ucbase) return "error no libUsbControl";
    char path[40]; procpath(path, pid_, "mem");
    if (pmf >= 0) sc(SYS_CLOSE, pmf, 0, 0, 0, 0);
    pmf = sc(SYS_OPEN, (long)path, 2, 0, 0, 0);
    if (pmf < 0) return "error open mem";
    long st[16];
    int f = sc(SYS_OPEN, (long)UC_LIB, 0, 0, 0, 0);
    if (f < 0) return "error open libUsbControl";
    long size = sc(SYS_LLSEEK, f, 0, 0, (long)st, 2) == 0 ? (long)*(long long *)st : -1;
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if ((u32)size != UC_SIZE) return "error libUsbControl size";
    u32 v, keys, nkeys, k0, c0;
    if (pm32(ucbase + UC_INST, &obj) || !obj) return "error no UsbControl";
    if (pm32(obj, &v) || v != ucbase + UC_VTBL) return "error vtable";
    if (pm32(obj + O_KEYS, &keys) || pm32(obj + O_NKEYS, &nkeys) || nkeys != 4 || pm32(keys, &k0) || pm32(keys + 4, &c0)
        || k0 != 1 || c0 != 0x07000001u) return "error key table";
    if (ucstate() < 0) return "error code";
    return 0;
}

int chargeloop(void) {
    hold(1);                                          /* for good: a stop is looked for every round */
    swread();
    if (!(sw & SW_CHARGE)) { cwstatus("off"); return 0; }
    const char *e = ucfind();
    if (e) { cwstatus(e); return 1; }
    if (uopen()) { cwstatus("error uipc"); return 2; }
    dstep = (usnow() & 0x7fff) | 1;                /* the monitor's are 0x8000 up (monitor.c) */
    if (ucput(1)) { ucput(0); cwstatus("error patch"); return 2; }
    enum { IDLE, WAIT, PROBE, HOST, CHARGER, SERVICE, UNKNOWN } st;
    u32 j = 0; pm32(obj + O_JACK1, &j);
    st = j ? WAIT : IDLE;
    cwlog("start: jack 1 = %u, VBUS count %u", j, irqcount(IRQ_VBUS));
    cwstatus(st == WAIT ? "on wait" : "on idle");
    u32 i0 = 0, t0 = 0, t1 = 0, tchk = 0, tbat = 0, tsw = msclock(1), ma = 0, vb = irqcount(IRQ_VBUS), tav = msclock(1);
    int hits = 0;                                     /* windows with controller interrupts, while idle */
    int keep = 0;                                     /* the port before UsbControl's own 1 -> 0 (HOST, CHARGER; 0 unknown) */
    int av = avfind(), seen = av != 0;                /* av-cam's thread now, and whether there has been one */
    cwlog("av-cam's %s: pid %d", AVTHREAD, av);
    u32 tw = msclock(1), uw = irqcount(IRQ_UDC);
    char b[40];
    while (!stopping()) {
        nap(100);
        u32 now = msclock(1), was = j;
        if (pm32(obj + O_JACK1, &j)) {                /* im.elf gone (a restart of the UI): find the new one */
            cwlog("UsbControl gone: looking again");
            e = ucfind();
            if (e || ucput(1)) { cwstatus(e ? e : "error patch"); return 2; }
            pm32(obj + O_JACK1, &j); st = j ? WAIT : IDLE; was = j; vb = irqcount(IRQ_VBUS);
            cwstatus(st == WAIT ? "on wait" : "on idle");
            continue;
        }
        int fresh = 0;                                /* switched on: tell the UI afresh from jack 1 as it is */
        if (av && !isav(av)) { cwlog("av-cam's thread %d gone: switching off", av); av = 0; tav = now - 1000; }
        if (!av && now - tav >= 500) {
            tav = now;
            if ((av = avfind())) {
                cwlog("av-cam's thread back (pid %d): switched on, jack 1 = %u", av, j);
                fresh = seen;
                seen = 1;
                if (fresh && !j && st != IDLE)        /* the port before the switch-off, for when jack 1 comes back */
                    keep = st == CHARGER ? CHARGER : st == HOST || st == SERVICE ? HOST : keep;
                if (j) vb = irqcount(IRQ_VBUS);   /* (no cable yet: one that comes is seen as a cable) */
            }
        }
        int moved = 1;
        if (!fresh && j != was) {
            u32 v = irqcount(IRQ_VBUS);
            moved = v != vb;
            cwlog("jack 1: %u -> %u, VBUS count %u (%s)", was, j, v, moved ? "moved: a cable" : "the same: the same port");
            vb = v;
        }
        if (fresh || j != was) { hits = 0; uw = irqcount(IRQ_UDC); tw = now; }
        if (!fresh && j != was && !moved) {           /* UsbControl's own change: the service mode, a switch-off */
            if (!j) {                                 /* from a computer: its service mode starting */
                ujack(0);
                keep = st == CHARGER ? CHARGER : st == HOST || st == SERVICE ? HOST : 0;
                st = keep == HOST ? SERVICE : IDLE;
                if (st == SERVICE) { int k = scat(b, 0, "on service "); scatn(b, k, ma); cwstatus(b); }
                else cwstatus("on idle");
            } else if (keep == CHARGER) {             /* the charger again: the UI hears nothing, as at its probe's end */
                st = CHARGER; ma = swcharger; tchk = now - CHECKMS;  /* (its setting checked now) */
                int k = scat(b, 0, "on charger "); scatn(b, k, ma); cwstatus(b);
            } else {                                  /* the computer again (or not known: no cable moved, so the service
                                                       * mode's end): USB mode as usual, no probe (the UI may take
                                                       * longer than one to start it: then the "0" would end it) */
                ujack(0); ujack(1);
                st = HOST; ma = swcomputer; tchk = now - CHECKMS;
                int k = scat(b, 0, "on computer "); scatn(b, k, ma); cwstatus(b);
            }
        } else if ((fresh && j) || (!fresh && j && !was)) {  /* plugged in: tell the UI, then see whether a computer answers */
            ujack(0); ujack(1);
            i0 = irqcount(IRQ_UDC); t0 = now; t1 = 0; st = PROBE;
            cwstatus("on probing");
        } else if ((fresh && !j) || (!fresh && !j && was)) {   /* unplugged */
            ujack(0); st = IDLE;
            if (!fresh) keep = 0;                     /* (a switch-on keeps it: the cable may come back unmoved) */
            cwstatus("on idle");
        } else if (st == PROBE && !t1) {              /* waiting for the UI's USB gadget */
            u32 c = irqcount(IRQ_UDC);
            if (named || c != i0) {                   /* up (or a computer already talking): counted since the "1" */
                t1 = now ? now : 1;
                cwlog("USB gadget up after %u ms", now - t0);
            } else if (now - t0 >= GADGETMS) {        /* the UI didn't start USB mode */
                cwlog("no USB gadget in %u ms: not known what is plugged in", now - t0);
                ujack(0);
                st = UNKNOWN; ma = swcomputer;
                chgset(ma); tchk = now;
                int k = scat(b, 0, "on unknown "); scatn(b, k, ma);
                cwstatus(b);
            }
        } else if (st == PROBE && now - t1 >= PROBEMS) {
            u32 n = irqcount(IRQ_UDC) - i0;
            int host = n >= HOSTIRQ;
            cwlog("probe: %u USB controller interrupts", n);
            if (!host) ujack(0);                      /* no computer: the UI out of USB mode again */
            st = host ? HOST : CHARGER; ma = host ? swcomputer : swcharger;
            chgset(ma); tchk = now;
            int k = scat(b, 0, host ? "on computer " : "on charger "); scatn(b, k, ma);
            cwstatus(b);
        } else if ((st == IDLE || st == SERVICE) && !j && now - tw >= PROBEMS) {   /* the service mode? see the top */
            u32 u = irqcount(IRQ_UDC), v = irqcount(IRQ_VBUS);
            int vmoved = v != vb;
            vb = v;
            if (st == SERVICE && vmoved) {             /* unplugged (or replugged: then jack 1 comes) */
                cwlog("VBUS count %u in the service mode: unplugged", v);
                st = IDLE; hits = 0; keep = 0;
                cwstatus("on idle");
            } else if (st == IDLE) {
                hits = u != uw && !vmoved ? hits + 1 : 0;
                if (hits >= 2) {
                    cwlog("USB controller busy with jack 1 at 0 (%u interrupts in %u ms): the service mode", u - uw, now - tw);
                    st = SERVICE; ma = swcomputer;
                    chgset(ma); tchk = now;
                    int k = scat(b, 0, "on service "); scatn(b, k, ma);
                    cwstatus(b);
                }
            }
            uw = u; tw = now;
        }
        if (now - tsw >= 1000) {                      /* new currents from the app: now, not at the next plug-in */
            tsw = now;
            swread();
            u32 want = st == CHARGER ? swcharger : swcomputer;
            if ((sw & SW_CHARGE) && (st == HOST || st == CHARGER || st == SERVICE || st == UNKNOWN) && want != ma) {
                ma = want; chgset(ma); tchk = now;
                int k = scat(b, 0, st == HOST ? "on computer " : st == SERVICE ? "on service " : st == UNKNOWN ?
                             "on unknown " : "on charger "); scatn(b, k, ma);
                cwstatus(b);
            }
        }
        if ((st == HOST || st == CHARGER || st == SERVICE || st == UNKNOWN) && now - tchk >= CHECKMS) {
            int is = chgis(ma);
            tchk = now;
            if (!is) { cwlog("Darwin's charger setting changed: again"); chgset(ma); }
            else if (is < 0) {                        /* no answer (busy): nothing known, again in a second */
                cwlog("Darwin's charger setting not read (res %d): again in 1 s", -is);
                tchk = now - CHECKMS + 1000;
            }
        }
        if ((st == HOST || st == CHARGER || st == SERVICE || st == UNKNOWN) && ma && now - tbat >= CHECKMS) {
            tbat = now;
            unlatch();
        }
        u8 g = 0;                                     /* still ours (an old loop's stop may come late, say) */
        if ((ucstate() != 1 || pmio(obj + O_GATE, &g, 1, 0) || g != 1) && ucput(1)) { cwstatus("error patch gone"); return 2; }
    }
    ucput(0);                                         /* stopped: Sony's code back, the gate open */
    cwstatus("off");
    return 0;
}
