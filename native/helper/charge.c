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
 *    On a plug-in the loop sends 0 then 1, and the UI starts USB mode as usual; a computer then answers within a
 *    second (the USB controller's interrupt, 227 in /proc/interrupts, counts hundreds; a charger or power bank
 *    none, at most 1 or 2 for a suspend or disconnect). After 2 s with fewer than 10: no computer, so "0" again,
 *    which takes the UI out of USB mode (and its error screen), and the camera stays usable. On an unplug: "0".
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
 * UsbControl also changes jack 1 without a cable moving: the service mode (pmca's USB shell) sets every jack to 0
 * when it takes USB over, and back when it ends. So a change of jack 1 only counts as a plug-in or unplug when the VBUS
 * interrupt (232) has counted since the last one; any other change is passed on to the UI as it is, while a computer
 * is in (or a cable that was in at the start), as UsbControl would have, and changes nothing else.
 * Once a second it reads the switches file again: new currents (the settings' Apply) take effect at once, also for a
 * cable that is in. Every 10 s while plugged in it reads Darwin's register cache back (peek 0x20002838) and sends the setting again if
 * Darwin has changed it (a switch-on in between does: the loop notices the suspend by CLOCK_BOOTTIME running ahead of
 * CLOCK_MONOTONIC, and sends it at once). A cable already in when the loop starts is left as it is (its USB mode may
 * be a computer's, which a "0" would end) until it is unplugged.
 *
 * All of it in im.elf's memory through /proc/PID/mem (a write there gives im.elf a copy of its own of the code page)
 * and in Darwin's RAM; a reboot undoes it. Before writing, the loop checks libUsbControl.so's size, the patched
 * function's bytes (Sony's or ours, by hash), the object's vtable and its jack key table. A stop (SIGTERM, the app)
 * puts Sony's code back and opens the gate; the charger keeps its setting until the next unplug or switch-on.
 * Status (/android/dev/a7hacks.cw): "on idle" | "on probing" | "on computer MA" | "on charger MA" | "on wait" (a cable
 * that was in at the start) | "off" | "error ..." (nothing changed then, or what was, put back).
 */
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
#define DQ 0x002804beu            /* Darwin's adjust requests (adjstctl's block 0x0d20) */
#define DSENDER 0x00dc0000u
#define IRQ_UDC "227:"            /* the USB controller (f_usb20hdc_udc; the name goes while unplugged) */
#define IRQ_VBUS "232:"           /* VBUS changes (fusb_usb_vbus): one per real plug-in or unplug */
#define HOSTIRQ 10                /* this many controller interrupts in PROBEMS: a computer */
#define PROBEMS 2000u
#define CHECKMS 10000u            /* Darwin's charger setting read back this often while plugged in */

static void cwstatus(const char *s) { statusto(CWSTATUS, CWSTATUS ".t", s); }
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

/* ---- Sony's OSAL queues, through /dev/uipc (see the comment at the top) ---- */
static int ufd = -1;
static u32 umap, ulen;
static long uio(u32 cmd, void *a) {             /* libosal_uipc retries while the driver says -1021 */
    long r = -1021;
    for (int i = 0; i < 100 && (r = sc(SYS_IOCTL, ufd, (long)cmd, (long)a, 0, 0)) == -1021; i++) {}
    return r;
}
static int uopen(void) {
    ufd = sc(SYS_OPEN, (long)"/dev/uipc", 2, 0, 0, 0);
    if (ufd < 0) return -1;
    u32 info[4] = {0, 0, 0, 0}, a[2] = {0, (u32)info};
    if (uio(0x80000010u, a) || !info[0] || info[0] > 0x4000000u) return -1;
    long m = sc6(SYS_MMAP2, 0, info[0], 3, 1, ufd, 0);
    if ((unsigned long)m >= 0xfffff000ul) return -1;
    umap = (u32)m; ulen = info[0];
    return 0;
}
/* a message of N bytes on queue Q (also its pool), with SENDER in the word before it; 0 if none */
static u8 *ualloc(u32 q, u32 sender, u32 n) {
    u8 *msg = 0; u32 va[3] = {(u32)&msg, n, 0}, vb[2] = {q, (u32)va};
    if (uio(0x8000000au, vb) || !msg) return 0;
    if ((u32)msg < umap + 16 || (u32)msg + n > umap + ulen) return 0;       /* not where it should be: not touched */
    *(volatile u32 *)(msg - 4) = sender;
    for (u32 i = 0; i < n; i++) msg[i] = 0;
    return msg;
}
static void ufree(u32 q, u8 *msg) { u32 fb[2] = {q, (u32)msg}; uio(0x8000000bu, fb); }
/* jack 1 = STATUS to the input service, as UsbControl's sendJackStatusToInput */
static int ujack(u32 status) {
    u8 *m = ualloc(INQ, INSENDER, 16);
    if (!m) return -1;
    wr32(m, 0x07000001u); wr32(m + 8, status);
    u32 fb[2] = {INQ, (u32)m};
    if (uio(0x80000004u, fb)) { ufree(INQ, m); return -1; }
    return 0;
}
/* one adjust request to Darwin: CODE with N data bytes; the reply's data (8 bytes) to OUT; its res (1 = done), or -1 */
static u32 step;
static int udarwin(u32 code, const u8 *d, int n, u8 *outb) {
    u8 *m = ualloc(DQ, DSENDER, 0x140);
    if (!m) return -1;
    if (++step == 0xffff) step = 1;                 /* (0xffff: Darwin's "none yet") */
    m[0] = m[1] = 1; m[2] = (u8)step; m[3] = (u8)(step >> 8); wr32(m + 4, (u32)n + 4);
    m[8] = 0x40; m[0x18] = 0x20; m[0x19] = 0x0d; m[0x1a] = (u8)code; m[0x1b] = (u8)(code >> 8);
    for (int i = 0; i < n; i++) m[0x1c + i] = d[i];
    u32 sy[3] = {(u32)m, 0, 0}, sa[2] = {DQ, (u32)sy};
    long r = uio(0x80000005u, sa);                  /* synchronous: the answer is in the same buffer */
    int res = r ? -1 : m[1];
    if (!r && outb) for (int i = 0; i < 8; i++) outb[i] = m[0x10 + i];
    ufree(DQ, m);
    return res;
}
/* Darwin's charger as MA wants it (0: input off); 1 if done */
static const u8 *chgbytes(u32 ma) {
    static const u8 off[3] = {3, 0x82, 0}, i1[3] = {1, 0x8a, 0}, i2[3] = {2, 0x8a, 0}, i3[3] = {3, 0x8a, 0};
    return ma >= 1400 ? i3 : ma >= 900 ? i2 : ma >= 500 ? i1 : off;
}
static int chgset(u32 ma) { return udarwin(0x40a0, chgbytes(ma), 3, 0) == 1; }
/* Darwin's register cache (0x20002839: reg 4, 5) already as MA wants it */
static int chgis(u32 ma) {
    static const u8 peek[4] = {0x38, 0x28, 0x00, 0x20};
    u8 r[8];
    if (udarwin(0x00ce, peek, 4, r) != 1) return 0;
    const u8 *w = chgbytes(ma);
    return (r[1] & 7) == w[0] && (r[2] & 0x0f) == (w[1] & 0x0f);
}

/* interrupt NAME's ("227:") count, from /proc/interrupts (0 while it can't be read) */
static u32 irqcount(const char *name) {
    static char t[16384];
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
        return v;
    }
    return 0;
}
/* CLOCK_BOOTTIME minus CLOCK_MONOTONIC, ms: grows by the time spent suspended */
static u32 slept(void) { return msclock(7) - msclock(1); }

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
    step = (usnow() & 0x7fff) | 1;
    if (ucput(1)) { ucput(0); cwstatus("error patch"); return 2; }
    enum { IDLE, WAIT, PROBE, HOST, CHARGER } st;
    u32 j = 0; pm32(obj + O_JACK1, &j);
    st = j ? WAIT : IDLE;
    cwstatus(st == WAIT ? "on wait" : "on idle");
    u32 i0 = 0, t0 = 0, tchk = 0, tsw = msclock(1), ma = 0, z = slept(), vb = irqcount(IRQ_VBUS);
    char b[40];
    while (!stopping()) {
        nap(100);
        u32 now = msclock(1), was = j;
        if (pm32(obj + O_JACK1, &j)) {                /* im.elf gone (a restart of the UI): find the new one */
            e = ucfind();
            if (e || ucput(1)) { cwstatus(e ? e : "error patch"); return 2; }
            pm32(obj + O_JACK1, &j); st = j ? WAIT : IDLE; was = j; vb = irqcount(IRQ_VBUS);
            cwstatus(st == WAIT ? "on wait" : "on idle");
            continue;
        }
        if (j != was) {
            u32 v = irqcount(IRQ_VBUS);
            int real = v != vb;
            vb = v;
            if (!real) {                              /* no cable moved: the service mode, say; to the UI as it is */
                if (st == HOST || st == WAIT) { ujack(0); if (j) ujack(1); }
                continue;
            }
        }
        if (j && !was) {                              /* plugged in: tell the UI, then see whether a computer answers */
            ujack(0); ujack(1);
            i0 = irqcount(IRQ_UDC); t0 = now; st = PROBE;
            cwstatus("on probing");
        } else if (!j && was) {                       /* unplugged */
            ujack(0); st = IDLE;
            cwstatus("on idle");
        } else if (st == PROBE && now - t0 >= PROBEMS) {
            int host = irqcount(IRQ_UDC) - i0 >= HOSTIRQ;
            if (!host) ujack(0);                      /* no computer: the UI out of USB mode again */
            st = host ? HOST : CHARGER; ma = host ? swcomputer : swcharger;
            chgset(ma); tchk = now;
            int k = scat(b, 0, host ? "on computer " : "on charger "); scatn(b, k, ma);
            cwstatus(b);
        }
        if (now - tsw >= 1000) {                      /* new currents from the app: now, not at the next plug-in */
            tsw = now;
            swread();
            u32 want = st == HOST ? swcomputer : swcharger;
            if ((sw & SW_CHARGE) && (st == HOST || st == CHARGER) && want != ma) {
                ma = want; chgset(ma); tchk = now;
                int k = scat(b, 0, st == HOST ? "on computer " : "on charger "); scatn(b, k, ma);
                cwstatus(b);
            }
        }
        u32 s = slept();
        if ((st == HOST || st == CHARGER) && (s - z > 1000 || now - tchk >= CHECKMS)) {
            if (!chgis(ma)) chgset(ma);               /* switched on in between, or Darwin changed it */
            tchk = now;
        }
        z = s;
        u8 g = 0;                                     /* still ours (an old loop's stop may come late, say) */
        if ((ucstate() != 1 || pmio(obj + O_GATE, &g, 1, 0) || g != 1) && ucput(1)) { cwstatus("error patch gone"); return 2; }
    }
    ucput(0);                                         /* stopped: Sony's code back, the gate open */
    cwstatus("off");
    return 0;
}
