/* switches.c: the switches: which groups of changes A7HACKS.INI wants (/android/dev/a7hacks.on), and the NFC tag's link. */
#include "a7hacks.h"

/* ---- the switches ----
 * Which groups of changes are wanted: A7HACKS.INI's [config] (font, accentcolor, time24, manuallens, displevel, peaking,
 * filesystem, nfc; the app reads it), as the names of the groups that are on in /android/dev/a7hacks.on (RAM), written
 * by the app, e.g. "font accentcolor=75 time24 manuallens displevel peaking filesystem nfc=https://example.org/ osd
 * shutdown=2.5" (accentcolor with its hue, nfc with its link, shutdown with its seconds). No file: the defaults, all on but font, accentcolor, nfc and osd
 * (SW_DEFAULT, as the app's
 * Switches.DEFAULT_OFF; so before the app has read A7HACKS.INI, and when a loop is started by hand). Each loop
 * reads it when it starts and puts the camera's own back for a group that is off; the app starts a loop again when
 * its switches change, or runs its restore when all of them are off. Not the font loop: it keeps running, to put
 * Sony's pictures back (from flash, pics.c picorig) and to hold any of ours that couldn't be (see patcher.c).
 *   font        the UI font, the icons' lettering, the lettering in the pictures (and their warning signs)
 *   accentcolor Sony's orange in another hue: the pictures (the warnings and the level by rules of their own,
 *               picbuild.c) and the text colours
 *   time24      the time in 24 hours with Y-M-D dates (codepatch.c cpapply, H24)
 *   manuallens  the focal length where live view says F-- (IRIS_*), ISO AUTO's focal length (--exposure-patcher),
 *               the menu label "Manual Focal Length" (--label-patcher); the app: the lens info for the EXIF
 *   displevel   DISP's Level with the histogram (LAY)
 *   peaking     focus peaking's Custom colour (PKC, PKL, the label "Custom")
 *   filesystem  SD card file names in any case, long file names, the files' offset from UTC (--fs-patcher)
 *   nfc         the NFC tag: a link (nfc=URL, nfcbuild) instead of the Wi-Fi details for Sony's PlayMemories
 *               app (codepatch.c cpapply, NFC, NFCD; NFC only works while airplane mode is off)
 *   osd         our own things on Sony's OSD, the clock (--osd-loop; the app starts it while osd or shutdown is on)
 *   shutdown    a picture at a switch-off (shutdown=seconds, 0.5 .. 60, e.g. 2.75; plain "shutdown" is 3; see "the shutdown
 *               screen" in shutdown.c; the OSD loop does it, when the app has made the picture)
 *   charge      charging while on (charge=CHARGER,COMPUTER: the current in mA for a source without a computer, and for a
 *               computer, each 0, 500, 900 or 1400; plain "charge" is 1400,500; see charge.c; from A7HACKS.INI's
 *               [charge_while_on], the app starts --charge-loop while it is on) */
#define SW_ALL 2047u
#define SW_DEFAULT (SW_ALL & ~(SW_FONT | SW_ACCENT | SW_NFC | SW_OSD))
static const char *const swnames[] = {"font", "accentcolor", "time24", "manuallens", "displevel", "peaking", "filesystem", "nfc", "osd", "shutdown", "charge"};
u32 sw = SW_DEFAULT;
int swhue;                         /* accentcolor's hue */
u32 swms = 3000;                   /* shutdown's time, ms */
u32 swcharger = 1400, swcomputer = 500;   /* charge's currents, mA */
/* The NFC tag's link as the bytes our code in libInfraNfc.so's page starts with (codepatch.c, NFCD; at 0x4eb0, one
 * word a place): the code (Thumb: push {r4, lr}; adr r1, rec; movs r2, #N; blx memcpy@plt; movs r0, #N;
 * pop {r4, pc}; nop), then the NDEF record it copies, N bytes: one URI record (MB ME SR, type U), the link's
 * prefix as its NFC Forum code (04 for https:// ...; 0: none), the rest of the link; zeros up to the end.
 * N at most 255 (create_ndef_data's limit), so the rest at most 250 characters, printable ASCII without spaces. */
u8 nfcw[NFCW];
static int nfcbuild(const char *u, int n) {
    static const char *const pre[] = {"https://www.", "http://www.", "https://", "http://", "tel:", "mailto:"};
    static const u8 code[] = {2, 1, 4, 3, 5, 6};
    if (n < 1 || n > 250) return 0;
    for (int i = 0; i < n; i++) if (u[i] <= ' ' || u[i] > '~') return 0;
    int c = 0, skip = 0;
    for (unsigned k = 0; k < sizeof pre / sizeof pre[0] && !c; k++) {
        int m = 0; while (pre[k][m] && m < n && u[m] == pre[k][m]) m++;
        if (!pre[k][m] && m < n) { c = code[k]; skip = m; }
    }
    int pl = 1 + n - skip, len = 4 + pl;
    static const u8 op[16] = {0x10, 0xb5, 0x03, 0xa1, 0, 0x22, 0xfd, 0xf7, 0xb4, 0xee, 0, 0x20, 0x10, 0xbd, 0x00, 0xbf};
    for (int i = 0; i < NFCW; i++) nfcw[i] = i < 16 ? op[i] : 0;
    nfcw[4] = nfcw[10] = (u8)len;
    nfcw[16] = 0xd1; nfcw[17] = 0x01; nfcw[18] = (u8)pl; nfcw[19] = 'U'; nfcw[20] = (u8)c;
    for (int i = skip; i < n; i++) nfcw[21 + i - skip] = (u8)u[i];
    return 1;
}
void swread(void) {
    char t[512];
    int f = sc(SYS_OPEN, (long)SWFILE, 0, 0, 0, 0);
    if (f < 0) { sw = SW_DEFAULT; return; }
    int n = sc(SYS_READ, f, (long)t, sizeof t - 1, 0, 0);
    sc(SYS_CLOSE, f, 0, 0, 0, 0);
    if (n < 0) { sw = SW_DEFAULT; return; }
    u32 v = 0; swhue = 0; swms = 3000; swcharger = 1400; swcomputer = 500;
    for (int i = 0; i < n; ) {
        while (i < n && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) i++;
        int j = i; while (j < n && t[j] != ' ' && t[j] != '\n' && t[j] != '\r' && t[j] != '\t') j++;
        for (unsigned g = 0; g < sizeof swnames / sizeof swnames[0]; g++) {
            int k = 0; while (swnames[g][k] && i + k < j && t[i + k] == swnames[g][k]) k++;
            if (swnames[g][k]) continue;
            if (i + k == j) { if ((1u << g) != SW_ACCENT && (1u << g) != SW_NFC) v |= 1u << g; }   /* (accentcolor needs its hue, nfc its link) */
            else if ((1u << g) == SW_ACCENT && t[i + k] == '=') {      /* accentcolor=hue: -999 .. 999 */
                int m = i + k + 1, neg = m < j && t[m] == '-', h = 0, any = 0;
                for (m += neg; m < j && t[m] >= '0' && t[m] <= '9' && h < 1000; m++, any = 1) h = h * 10 + t[m] - '0';
                if (any && m == j) { swhue = neg ? -h : h; if (swhue % 360) v |= SW_ACCENT; }
            }
            else if ((1u << g) == SW_NFC && t[i + k] == '=') {         /* nfc=URL */
                if (nfcbuild(t + i + k + 1, j - (i + k + 1))) v |= SW_NFC;
            }
            else if ((1u << g) == SW_SHUTDOWN && t[i + k] == '=') {    /* shutdown=seconds: 0.5 .. 60, "2.75" */
                u32 ms = 0, scale = 1000; int m = i + k + 1, any = 0;
                for (; m < j && t[m] >= '0' && t[m] <= '9' && ms < 100000; m++, any = 1) ms = ms * 10 + (u32)(t[m] - '0') * 1000;
                if (m < j && t[m] == '.') for (m++; m < j && t[m] >= '0' && t[m] <= '9' && scale > 1; m++) { scale /= 10; ms += (u32)(t[m] - '0') * scale; }
                if (any && m == j && ms >= 500 && ms <= 60000) { swms = ms; v |= SW_SHUTDOWN; }
            }
            else if ((1u << g) == SW_CHARGE && t[i + k] == '=') {      /* charge=CHARGER,COMPUTER: 0|500|900|1400 each */
                u32 c[2] = {0, 0}; int m = i + k + 1, ok = 1;
                for (int q = 0; q < 2 && ok; q++) {
                    int any = 0;
                    for (; m < j && t[m] >= '0' && t[m] <= '9' && c[q] < 10000; m++, any = 1) c[q] = c[q] * 10 + (u32)(t[m] - '0');
                    ok = any && (c[q] == 0 || c[q] == 500 || c[q] == 900 || c[q] == 1400) && (q ? m == j : m < j && t[m++] == ',');
                }
                if (ok) { swcharger = c[0]; swcomputer = c[1]; v |= SW_CHARGE; }
            }
        }
        i = j;
    }
    sw = v;
}
