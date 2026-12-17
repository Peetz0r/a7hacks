/* codepatch.c: small patches in Sony's libraries, written into their file pages (cpapply does them all, for the UI patcher
 * and the file system patcher): the time in 24 hours, the focal length for F--, DISP Level with the histogram, the NFC
 * tag's link, the peaking colour, the files' offset from UTC, long file names. */
#include "a7hacks.h"

/* The time in 24 hours (ISO 8601 with the Y-M-D date). Sony shows the time in 24 hours only with the date format
 * D-M-Y, in 12 (AM/PM) with the others; each place that shows a time decides that for itself:
 *  - playback, the line under the picture (viewUnified2.so, the ACT_ widget after ACT_IconNdFilterAct: time
 *    as "${v1:2}:${v2:02}${v3}", v3 AM/PM or, for D-M-Y, empty with the hour as it is): "cmp r3, #3" (the
 *    date format) becomes "cmp r3, r3", so always the D-M-Y way, Thumb at 0x2e489a;
 *  - playback's index (the grid; PAS_Index::reqScroll, viewUnified2.so): the chosen picture's date and time,
 *    per date format (a jump table, object +0xa88); each format's time part starts "add.w r5, r5, #0x718;
 *    ldr r1, =template": in Y-M-D, M-D-Y and M(Eng)-D-Y the ldr becomes "b" to D-M-Y's ldr (0x316cd4), which
 *    goes on the same way with the hour as it is (Thumb at 0x316a3e, 0x316b1a, 0x316c02);
 *  - ViewGpsInfo in viewUnified8.so (a picture's date, and its time as hour, minutes and AM/PM): after giving the date its order (setFormatType) it takes the 24 hour way only for format 3:
 *    "cmp r5, #3 ... beq" becomes "movs r5, #3 ... b" (r5 is used further on as for D-M-Y), Thumb at 0x26142
 *    and 0x26148;
 *  - ACT_IconLabelPbDatacode in viewUnified2.so (a time with seconds): a table in the read-only data, one byte
 *    per date format, 1 = 24 hours (Sony's 0, 0, 0, 1): Y-M-D's becomes 1.
 * Not the time's look but the files' times (kind TZC, TZL; see tzw below): on an exFAT card every file's times
 * get the camera's offset from UTC (exFAT keeps one per time stamp; Sony's always says "unknown", which
 * Linux takes as UTC, so photos look an hour or two late on a PC). Those are the file system loop's
 * (--fs-patcher, h24fsgrp 1); each loop touches only its own places and the files that have them.
 * Into the camera's in-memory copy of each library, like the colours (its page kept there while the font
 * patcher runs), only if the whole page is exactly the one we know (its hash with Sony's bytes in our places)
 * and each place holds Sony's bytes or ours. Written a byte at a time, in order (backwards when putting Sony's
 * back), chosen so that the UI, should it run that code just then, finds no half written instruction it could
 * trip over (at worst a wrong number or text for a moment); code is followed by an instruction cache flush. on: ours, off: Sony's.
 * Returns how many places are ours, or <0. */
static struct h24f h24fs[] = {
    {"/usr/lib/viewUnified8.so", 232804u, 0x26000u, 0xa6f67cb8u, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x40a000u, 0x6a85a2efu, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x2e4000u, 0xa6ae5667u, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x316000u, 0x95a0481du, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x30b000u, 0x4f4caeabu, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x48c000u, 0x39165da7u, 0},
    {PICDIR "viewStlrec.uxc", 19504u, 0x1000u, 0x7061d7feu, 0},
    {PICDIR "viewStlrec.uxc", 19504u, 0x3000u, 0xaf949fccu, 0},
    {"/usr/lib/viewUnified2.so", 5317568u, 0x11f000u, 0x5a8e6b1eu, 0},
    {"/usr/lib/libObj.so", 16454084u, 0x3e9000u, 0xdd39ba51u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x26000u, 0x92fb909au, 0},
    {"/usr/lib/libInfraNfc.so", 22816u, 0x4000u, 0xab609b35u, 0},
    {"/usr/lib/libInfraNfc.so", 22816u, 0x3000u, 0x04906d38u, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x3000u, 0x2a423543u, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x6000u, 0xafa5a9ebu, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x2000u, 0xb47e51d8u, 0},
    {PICDIR "master_camera.uxc", 100052u, 0x13000u, 0xe078888eu, 0},
    {PICDIR "master_camera.uxc", 100052u, 0xd000u, 0xcf4dd2abu, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x4000u, 0xb3412a81u, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x5000u, 0xaff99ab7u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x19000u, 0x821c76e3u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x50000u, 0xbaaffd86u, 0},
    {"/usr/lib/libInfraFsys.so", 374316u, 0x59000u, 0xfdb5ed99u, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x3000u, 0xebcef20au, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x6000u, 0x2cf0e24du, 0},
    {"/usr/lib/libInfraFuFsys.so", 32044u, 0x7000u, 0x0b11fa97u, 0},   /* past the end: zeros */
};
/* kind: H24 the time in 24 hours (always); IRIS_T, IRIS_W the focal length where live view says F-- (manuallens on,
 * with any lens: see irisfl below), IRIS_W a word written at once; IRIS_S always Sony's (it was
 * ours: the number written into "--"; any number there is taken back) */
#define H24 0
#define IRIS_T 1
#define IRIS_S 2
#define IRIS_W 3
#define LAY 4
#define PKC 5
#define PKL 6
#define TZC 7
#define TZL 8
#define NFC 9
#define NFCD 10
#define FUC 11
#define FUL 12
#define LFN 13
struct h24p { int f; u32 off; u8 n, kind, old[4], nw[4]; };
static const struct h24p h24ps[] = {
    {0, 0x26142u, 2, H24, {0x03, 0x2d}, {0x03, 0x25}},     /* cmp r5, #3  ->  movs r5, #3 */
    {0, 0x26148u, 2, H24, {0x2d, 0xd0}, {0x2d, 0xe0}},     /* beq (24 hours)  ->  b */
    {1, 0x40a314u, 1, H24, {0x00}, {0x01}},                /* Y-M-D: 12 hours  ->  24 */
    {2, 0x2e489au, 2, H24, {0x03, 0x2b}, {0x9b, 0x42}},    /* cmp r3, #3  ->  cmp r3, r3 */
    {3, 0x316a3eu, 2, H24, {0xbb, 0x49}, {0x49, 0xe1}},    /* ldr r1, =template  ->  b 0x316cd4 (half: ldr r1, other) */
    {3, 0x316b1au, 2, H24, {0x84, 0x49}, {0xdb, 0xe0}},
    {3, 0x316c02u, 2, H24, {0x4a, 0x49}, {0x67, 0xe0}},
    {1, 0x40a978u, 4, IRIS_S, {'-', '-', 0, 0}, {0}},      /* "--" (was: the focal length, "135", 1..4 digits) */
    /* The text comes out right at every draw, whatever template the widget was built with (it takes it, its size
     * and its place only when built, and a lens change doesn't build it anew): the template is ${v1} (below),
     * the aperture's own formats get the F ("F%01d.%01d", "F%d", ours), and with no aperture our code puts
     * "135mm" into v1. Our code (in the zeros after the library's code): mm = Bkup_Read(0x010713ca), into the
     * aperture's unused slot, then Sony's own snprintf with our "%dmm" and room for 8 (the buffer at r7+0x48 has
     * 8 bytes before the "--" one, unused now); r6 = 0, as for "--". No room left to check the read. */
    {5, 0x48cfe0u, 4, IRIS_T, {0}, {0x05, 0x48, 0x07, 0xf1}},  /* ldr r0, =0x010713ca; add.w r1, r7, #0x5c */
    {5, 0x48cfe4u, 4, IRIS_T, {0}, {0x5c, 0x01, 0x5d, 0xf4}},
    {5, 0x48cfe8u, 4, IRIS_T, {0}, {0xc2, 0xef, 0x00, 0x26}},  /* blx Bkup_Read (0xeaf6c); movs r6, #0 */
    {5, 0x48cfecu, 4, IRIS_T, {0}, {0xb7, 0xf8, 0x5c, 0x00}},  /* ldrh.w r0, [r7, #0x5c] */
    {5, 0x48cff0u, 4, IRIS_T, {0}, {0x02, 0x4a, 0x08, 0x21}},  /* ldr r2, ="%dmm" (from 0x30b650); movs r1, #8 */
    {5, 0x48cff4u, 4, IRIS_T, {0}, {0x7e, 0xf6, 0x2a, 0xbb}},  /* b.w 0x30b64c (add r2, pc; snprintf(buf, 8, r2, r0)) */
    {5, 0x48cff8u, 4, IRIS_T, {0}, {0xca, 0x13, 0x07, 0x01}},  /* 0x010713ca: the SteadyShot focal length (mm) */
    {5, 0x48cffcu, 4, IRIS_T, {0}, {0x78, 0xff, 0xff, 0xff}},  /* "%dmm" - 0x30b650 */
    {4, 0x30b5c4u, 4, IRIS_W, {0xdf, 0xf5, 0x1a, 0xe8}, {0x81, 0xf1, 0x0c, 0xfd}},   /* "--": blx memcpy  ->  bl 0x48cfe0 */
    /* our formats, in Sony's code for "--" after that call (0x30b5c8..0x30b60f, nothing else jumps in), now never
     * run: written after the call is ours, a word at a time (Sony's bytes hold no '%', so a format read from them
     * half way is plain text) */
    {4, 0x30b5c8u, 4, IRIS_W, {0x07, 0xf1, 0x30, 0x00}, {0x25, 0x64, 0x6d, 0x6d}},  /* "%dmm" (0x30b5c8) */
    {4, 0x30b5ccu, 4, IRIS_W, {0x00, 0x23, 0x87, 0xf8}, {0x00, 0x46, 0x25, 0x30}},  /* "F%01d.%01d" (0x30b5cd) */
    {4, 0x30b5d0u, 4, IRIS_W, {0x54, 0x30, 0xe0, 0xf5}, {0x31, 0x64, 0x2e, 0x25}},
    {4, 0x30b5d4u, 4, IRIS_W, {0x94, 0xee, 0x57, 0x49}, {0x30, 0x31, 0x64, 0x00}},  /* "F%d" (0x30b5d8) */
    {4, 0x30b5d8u, 4, IRIS_W, {0x07, 0xf1, 0x30, 0x00}, {0x46, 0x25, 0x64, 0x00}},
    /* the aperture's formats (its literal pool, pc relative; Sony's strings are shared, left alone): ours */
    {4, 0x30b738u, 4, IRIS_W, {0x11, 0x57, 0x0d, 0x00}, {0x99, 0xff, 0xff, 0xff}},   /* "%01d.%01d"  ->  "F%01d.%01d" */
    {4, 0x30b73cu, 4, IRIS_W, {0xbc, 0xf1, 0x0b, 0x00}, {0x88, 0xff, 0xff, 0xff}},   /* "%d"  ->  "F%d" (F10 and up) */
    /* the label's box, a third wider so "135mm" keeps the font's size (its setup, 0x30b768: width per mode,
     * movs r2, #w; the same size for the widget and its label) */
    {4, 0x30b784u, 1, IRIS_T, {0x54}, {0x70}},              /* mode 0 (LCD): 84  ->  112 */
    {4, 0x30b78au, 1, IRIS_T, {0x38}, {0x4b}},              /* mode 2 (viewfinder): 56  ->  75 */
    {4, 0x30b790u, 1, IRIS_T, {0x79}, {0xe1}},              /* mode 1 ("For viewfinder"): 121  ->  225 (see below) */
    /* and the places (master_camera.uxc, two layouts; x in 16.16): its text is left aligned, and would else
     * reach the exposure compensation's icon (x 326). The shutter speed (also left aligned) goes left to just
     * after the empty slot at x 2..46, and the iris widget (0xe24cd0e9) to the middle of what is left between
     * 1/8000 (to x 150) and that icon */
    {13, 0x31a5u, 1, IRIS_T, {0x4c}, {0x30}},               /* shutter speed: x 76  ->  48 */
    {14, 0x6e8bu, 1, IRIS_T, {0x4c}, {0x30}},
    {13, 0x31e9u, 1, IRIS_T, {0xe0}, {0xba}},               /* iris: x 224  ->  186 */
    {14, 0x6ecfu, 1, IRIS_T, {0xe0}, {0xba}},
    /* the viewfinder's (mode 2, two layouts): the shutter speed and the iris widget (0x970d4194) spread evenly
     * between the AF confirmation dot (x 48..74; it isn't drawn where its layout records say: moving those,
     * here and in viewIroiroCon.uxc, didn't move it) and M mode's light meter bar (from x 236) */
    {15, 0x2283u, 1, IRIS_T, {0x52}, {0x58}},               /* shutter speed: x 82  ->  88 */
    {16, 0x137c7u, 1, IRIS_T, {0x52}, {0x58}},
    {15, 0x22c7u, 1, IRIS_T, {0xaa}, {0xa2}},               /* iris: x 170  ->  162 */
    {16, 0x1380bu, 1, IRIS_T, {0xaa}, {0xa2}},
    /* the "For viewfinder" info screen's (mode 1, one layout; its text is RIGHT aligned, so the wider box alone ran
     * over the icon columns' divider at x 458, "F1.8" too): the iris widget to x 225, so with 225 it ends at 450
     * and "1000mm" fits at full size; the shutter speed (centred in 208) 60 px left, close to sharing the space
     * between M and "1/8000" evenly with "1000mm" (half of it would have been x 43; Peter chose 48, 2026-12-13) */
    {17, 0xd26du, 1, IRIS_T, {0x6c}, {0x30}},               /* shutter speed: x 108  ->  48 */
    {17, 0xd2b1u, 2, IRIS_T, {0x3e, 0x01}, {0xe1, 0x00}},   /* iris: x 318  ->  225 */
    {4, 0x30b844u, 4, IRIS_T, {0xf4, 0xe7, 0x04, 0x02}, {0xf6, 0xe7, 0x04, 0x02}},   /* F${v1:2}  ->  ${v1} (one byte) */
    {4, 0x30b754u, 2, IRIS_T, {0x02, 0xd9}, {0x02, 0xe0}},  /* its event filter: bls (events 0, 1)  ->  b (every event) */
    /* DISP's "Level" gets the histogram too. Each display mode of the shooting screen is a layout in viewStlrec.uxc
     * (the UI reads it when it builds that screen, no copy kept): slots, each naming one of master_camera's
     * sub-layouts by the hash of its class (LG_master_camera::Layout...). In the Level layouts (LCD: record 41,
     * EVF: record 55) a slot they don't need (water depth; the EVF has its own zoom bar besides the common one)
     * gets Sony's histogram, as in the Histogram layouts. (Not in another mode: the level widget is found by name
     * through a lookup compiled into each layout's class, and only the Level and For viewfinder ones know it;
     * the histogram is fed by its model, wherever it is.) */
    {6, 0x1f39u, 4, LAY, {0x5d, 0xa5, 0xb4, 0x55}, {0x19, 0xea, 0xb9, 0x70}},  /* WATERDEPTH1 -> HISTOGRAM_LL */
    {7, 0x36feu, 4, LAY, {0x3d, 0x60, 0xec, 0xaa}, {0x7d, 0xbd, 0xa4, 0xae}},  /* CNM_REC_ZOOMBAR -> EVF_HISTOGRAM_LR */
    /* and their dial guide is the Histogram layouts' one, which keeps the ISO dial above the histogram (the same
     * widgets, so the Level classes' lookups still find them, with the same per-slot setting) */
    {6, 0x1ec1u, 4, LAY, {0xc6, 0x82, 0x37, 0x4d}, {0x2c, 0x54, 0x8b, 0xed}},  /* DIALGUIDE1 -> DIALGUIDE_GRAPHIC1 */
    {7, 0x36c2u, 4, LAY, {0xf3, 0x5b, 0x5c, 0x5f}, {0x34, 0x5e, 0xe8, 0x86}},  /* EVF_DIALGUIDE1 -> EVF_DIALGUIDE_GRAPHIC1 */
    /* and the stlrec view switches the histogram's data on for the Level mode (4; 5 histogram, 6 for
     * viewfinder) too: its test of the layout mode (UserGetLayoutMode) becomes a bit test, (mask >> mode) & 1,
     * in the same bytes. Each goes in from its end, so until its first instruction is ours Sony's test still
     * decides (at worst the histogram goes on or off once). */
    {8, 0x11f19cu, 2, LAY, {0x01, 0x21}, {0x00, 0xbf}},                          /* LCD: 5, 6 -> 4, 5, 6 */
    {8, 0x11f198u, 4, LAY, {0x8c, 0xbf, 0x00, 0x21}, {0xc9, 0x07, 0xc9, 0x0f}},  /*   r1 = (0x70 >> mode) & 1: movs r1, #0x70; */
    {8, 0x11f194u, 4, LAY, {0x41, 0x1f, 0x01, 0x29}, {0x70, 0x21, 0xc1, 0x40}},  /*   lsrs r1, r0; lsls r1, #31; lsrs r1, #31; nop */
    {8, 0x11f1bau, 4, LAY, {0x41, 0xeb, 0x0c, 0x01}, {0x00, 0xbf, 0x00, 0xbf}},  /* EVF: 5 -> 4, 5 */
    {8, 0x11f1b6u, 4, LAY, {0xdc, 0xf1, 0x00, 0x01}, {0xc9, 0x07, 0xc9, 0x0f}},  /*   r1 = (0x30 >> mode) & 1, as above */
    {8, 0x11f1b2u, 4, LAY, {0xa0, 0xf1, 0x05, 0x0c}, {0x30, 0x21, 0xc1, 0x40}},
    /* Focus peaking's third colour ("Yellow", the menu says "Custom": the label patcher) is ours. libObj's
     * peaking colour lookup (0x3e96a4, every caller goes through it) takes each menu colour's Y, Cb, Cr from the
     * camera's backup settings (Bkup_Read: White 0x01070418, Red 0x01070367, Yellow 0x01070368, a word Y << 16 |
     * Cb << 8 | Cr), and the renderer sends them on to av-cam's display hardware. For Yellow ours: the word comes
     * from that lookup's literal pool, where Yellow's backup id was (PKL, pkw: the colour asked for), and goes on
     * through Sony's own stores as if the backup had said so. Our code is where an impossible colour (not 0..2)
     * was logged; such a colour still fails, unlogged. Ours in order (the code, the word, the branch to it), Sony's
     * back the other way round, so the word is only taken for a colour while the branch is ours (until then
     * Yellow would read a backup id that isn't there: no colour change, at worst for a moment). */
    {9, 0x3e96d6u, 2, PKC, {0x1e, 0x49}, {0x00, 0x24}},     /* movs r4, #0 (an impossible colour: fails) */
    {9, 0x3e96d8u, 2, PKC, {0x38, 0x1d}, {0x19, 0xe0}},     /*   b 0x3e970e (Sony's "colour failed") */
    {9, 0x3e96dau, 2, PKC, {0x79, 0x44}, {0x1b, 0x4b}},     /* Yellow: ldr r3, =colour (0x3e9748) */
    {9, 0x3e96dcu, 2, PKC, {0x4a, 0xf0}, {0xfb, 0x60}},     /*   str r3, [r7, #0xc] (where Bkup_Read puts it) */
    {9, 0x3e96deu, 2, PKC, {0x77, 0xfa}, {0x01, 0x24}},     /*   movs r4, #1 */
    {9, 0x3e96e0u, 2, PKC, {0x00, 0x20}, {0x0a, 0xe0}},     /*   b 0x3e96f8 (Sony's stores of Y, Cb, Cr) */
    {9, 0x3e9748u, 4, PKL, {0x68, 0x03, 0x07, 0x01}, {0}},  /* Yellow's backup id 0x01070368  ->  the colour */
    {9, 0x3e96c8u, 2, PKC, {0x0d, 0xd0}, {0x07, 0xd0}},     /* cmp r5, #2: beq 0x3e96e6 (Bkup_Read)  ->  beq 0x3e96da */
    /* The files' offset from UTC. PrFILE2 (the camera's file system, libInfraFsys.so) asks Sony's
     * fsysDepMCmn_CreateTimeStamp (0x25fd8) for the time of every change: it gives the date and time and
     * zeros for the 10 ms, "offset valid" and offset fields (+6, +8, +0xa of the time it fills), and
     * PFENT_EXFAT_CalcUtcOffset makes those "not valid" in the exFAT entry. Ours: its last stores take the
     * offset word (TZL, tzw: 1 in the low half for "valid", the minutes east of UTC in the high half) and
     * store it as both fields at once; the room for the word comes from the clamp of years after 2107, which
     * goes (such a year would wrap to 1980 on: month, day and time stay right; Sony's menu stops at 2037).
     * A word at a time, in order: each step leaves code that writes sensible times (Sony's zeros until the
     * last step), and Sony's back the other way round. */
    {10, 0x26044u, 4, TZC, {0x23, 0x80, 0xdd, 0xd9}, {0x23, 0x80, 0xdd, 0xe7}},  /* bls 0x26004  ->  b 0x26004 */
    {10, 0x2604cu, 4, TZL, {0x83, 0x42, 0x88, 0xbf}, {0}},  /* the year clamp's cmp, it  ->  the offset word */
    {10, 0x26040u, 4, TZC, {0x68, 0x81, 0x98, 0xbf}, {0xa8, 0x60, 0x98, 0xbf}},  /* strh r0, [r5, #0xa]  ->  str r0, [r5, #8] */
    {10, 0x2603cu, 4, TZC, {0xe8, 0x80, 0x28, 0x81}, {0xe8, 0x80, 0x03, 0x48}},  /* strh r0, [r5, #8]  ->  ldr r0, =word */
    /* And reading them back (kinds FUC, FUL; the same switch and offset): FuFsys (libInfraFuFsys.so, the card's
     * FUSE layer in im.elf) turns a file's FAT date and time into Linux's seconds with libc's mktime, and back
     * with localtime when Linux sets a file's times (utime: touch, cp -p, scp -p), both in im.elf's time zone,
     * which is none: UTC. So through Linux (SFTP, the shell, Android) every file looked an hour or two late, and
     * times set from Linux went onto the card as UTC (they read back right, two errors cancelling out). Ours, in
     * the room of a debug console command nothing else calls (IFUFSYS_Getattr, 0x5e6c, 56 bytes: now a no-op
     * that says "handled"): after mktime (0x4598: it eq; moveq r0, #0  ->  bl) the offset off, Sony's -1 -> 0
     * kept; before localtime (0x4a90: cmp r3, #0; bge.w ...  ->  bl) the offset onto the utimbuf's two times
     * (those given), returning to Sony's 0x4934 or 0x4922 as its test would have. FUL: the offset in seconds
     * east of UTC (fuw), as the write patch's. Each call site a word written at once (both are word aligned),
     * after all of the room; Sony's back the other way round. The camera's offset now, not the one a file was
     * written with (exFAT keeps that, but FuFsys only hands over the date and time words): a summer photo
     * looks an hour off in winter. */
    {19, 0x5e6cu, 4, FUC, {0x02, 0x28, 0x98, 0xb5}, {0x01, 0x20, 0x70, 0x47}},
    {19, 0x5e70u, 4, FUC, {0x0c, 0x46, 0x00, 0xaf}, {0xa8, 0x42, 0x02, 0xd0}},
    {19, 0x5e74u, 4, FUC, {0x0f, 0xd1, 0x48, 0x68}, {0x0a, 0x49, 0x40, 0x1a}},
    {19, 0x5e78u, 4, FUC, {0x08, 0x49, 0x79, 0x44}, {0x70, 0x47, 0x00, 0x20}},
    {19, 0x5e7cu, 4, FUC, {0xfd, 0xf7, 0xe4, 0xea}, {0x70, 0x47, 0x08, 0x4a}},
    {19, 0x5e80u, 4, FUC, {0x08, 0xb9, 0x01, 0x30}, {0x2b, 0x68, 0x00, 0x2b}},
    {19, 0x5e84u, 4, FUC, {0x05, 0xe0, 0x06, 0x49}, {0x01, 0xdb, 0x9b, 0x18}},
    {19, 0x5e88u, 4, FUC, {0x60, 0x68, 0x79, 0x44}, {0x2b, 0x60, 0x6b, 0x68}},
    {19, 0x5e8cu, 4, FUC, {0xfd, 0xf7, 0xdc, 0xea}, {0x00, 0x2b, 0x04, 0xdb}},
    {19, 0x5e90u, 4, FUC, {0x08, 0xb9, 0xfd, 0xf7}, {0x9b, 0x18, 0x6b, 0x60}},
    {19, 0x5e94u, 4, FUC, {0x44, 0xeb, 0x01, 0x20}, {0xae, 0xf2, 0x60, 0x1e}},
    {19, 0x5e98u, 4, FUC, {0x98, 0xbd, 0x00, 0xbf}, {0x70, 0x47, 0xae, 0xf2}},
    {19, 0x5e9cu, 4, FUC, {0xec, 0x0b, 0x00, 0x00}, {0x72, 0x1e, 0x70, 0x47}},
    {19, 0x5ea0u, 4, FUL, {0xdf, 0x0b, 0x00, 0x00}, {0}},
    {18, 0x4598u, 4, FUC, {0x08, 0xbf, 0x00, 0x20}, {0x01, 0xf0, 0x6a, 0xfc}},
    {18, 0x4a90u, 4, FUC, {0x00, 0x2b, 0xbf, 0xf6}, {0x01, 0xf0, 0xf5, 0xf9}},
    /* Long file names on the SD card (kind LFN; switch filesystem, any card). The card's names went through
     * two 8.3 parsers, FuFsys's (the FUSE layer: every operation converts the path, 0x3e70 -> 0x6074) and Sony
     * Fsys's (fsys_CreatePathInfo, 0x19250, under every Fsys_Open, Stat, FindFirst ...), both driven by the same
     * two tables: a class per character and what may come at each position (8 name characters, '.', 3 more);
     * FuFsys's getattr then looked a name up in a list of the directory's names, 13 bytes each. So a PC's
     * long_name.txt was listed (readdir hands over the card's own names) but "not there". Ours:
     *  - Fsys: a name character, a '.' or a separator may come at any position (position table), and space
     *    + , ; = [ ] are name characters (class table); past the 12th character the position stays at 12, the
     *    copy stops (path not valid) at PathInfo + 0x50 (every caller has 0x54; Sony's restarted the component
     *    there with no bound at all, which only the table kept from happening), also after a '.', and a name
     *    may start with '.' (".Trash-1000"). Code in longnames-fsys.S, at 0x59198: past the end of the code in
     *    the last code page, a copy of the start of the data segment that nothing reads there (the data
     *    mapping's own copy of that page is written by the relocations: checked on the camera, 2026-12-16).
     *  - FuFsys: the same tables; the converter gives -36 for a path over 65 characters at once (Sony's set
     *    -36 but parsed on, into 66-byte buffers: deep paths of short names overflowed); getattr looks a name
     *    over 12 characters up on its own (Fsys_FindFirst with the whole path, into find data of its own: not
     *    the list's, which it goes on reading later) and makes the stat from that with Sony's own code; the list
     *    takes a long name as "" instead of writing a stray zero up to ~255 bytes past its 13-byte field (Sony's,
     *    with long names on the card); rename takes a long new name, and a new path in another directory gets
     *    EXDEV (mv then copies and deletes; Sony's renamed the file in its own directory under the new name);
     *    mkdir says a path over Fsys_Mkdir's 60 characters is too long (Sony's: "no such file").
     *    Code in longnames-fufsys.S, in the zeros past the end of the file in its last code page (0x7d2c).
     * Creating, renaming and removing long names works as well (PrFILE2 underneath knows them). Our code first,
     * then the calls to it, then the tables (the bound before what it bounds); Sony's back the other way round.
     * Each word written at once, and each step leaves code that runs (Sony's 0x3e80 "ite hi" becomes "it hi"
     * before the branch after it goes in). Words: native/longnames-*.S linked at the libraries' addresses,
     * against the 4.01 files. */
    /* Fsys: the cave (0x59198) */
    {22, 0x59198u, 4, LFN, {0x81, 0x12, 0x01, 0x00}, {0x0c, 0x2b, 0x88, 0xbf}},
    {22, 0x5919cu, 4, LFN, {0x41, 0x12, 0x01, 0x00}, {0x0c, 0x23, 0xa6, 0xeb}},
    {22, 0x591a0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0b, 0x0a, 0xba, 0xf1}},
    {22, 0x591a4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x50, 0x0f, 0x00, 0xf6}},
    {22, 0x591a8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x3c, 0xa9, 0xc0, 0xf7}},
    {22, 0x591acu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xa7, 0xb8, 0x09, 0x23}},
    {22, 0x591b0u, 4, LFN, {0xb5, 0x97, 0x01, 0x00}, {0xa6, 0xeb, 0x0b, 0x0a}},
    {22, 0x591b4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0xba, 0xf1, 0x50, 0x0f}},
    {22, 0x591b8u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x00, 0xf6, 0x33, 0xa9}},
    {22, 0x591bcu, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x29, 0x78, 0xc0, 0xf7}},
    {22, 0x591c0u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x9e, 0xb8, 0x10, 0xf0}},
    {22, 0x591c4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x01, 0x0f, 0x04, 0xd0}},
    {22, 0x591c8u, 4, LFN, {0xe1, 0x94, 0x01, 0x00}, {0x01, 0x22, 0x06, 0xf8}},
    {22, 0x591ccu, 4, LFN, {0x29, 0x96, 0x01, 0x00}, {0x01, 0x3b, 0xc0, 0xf7}},
    {22, 0x591d0u, 4, LFN, {0xb5, 0x97, 0x01, 0x00}, {0xcf, 0xb8, 0x10, 0xf0}},
    {22, 0x591d4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x30, 0x0f, 0x0a, 0xd0}},
    {22, 0x591d8u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x15, 0xf8, 0x02, 0x1c}},
    {22, 0x591dcu, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x2e, 0x29, 0x06, 0xd0}},
    {22, 0x591e0u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x2e, 0x21, 0x06, 0xf8}},
    {22, 0x591e4u, 4, LFN, {0x11, 0x99, 0x01, 0x00}, {0x01, 0x1b, 0x01, 0x23}},
    {22, 0x591e8u, 4, LFN, {0x78, 0x30, 0x05, 0x00}, {0x02, 0x20, 0xc0, 0xf7}},
    {22, 0x591ecu, 4, LFN, {0x10, 0x00, 0x00, 0x00}, {0x87, 0xb8, 0x00, 0x22}},
    {22, 0x591f0u, 4, LFN, {0x80, 0x30, 0x05, 0x00}, {0xc0, 0xf7, 0xc9, 0xb8}},
    /* Fsys: 192f8 */
    {20, 0x192f8u, 4, LFN, {0x0c, 0x2b, 0x27, 0xd8}, {0x3f, 0xf0, 0x4e, 0xbf}},
    /* Fsys: 1932c */
    {20, 0x1932cu, 4, LFN, {0x09, 0x23, 0x29, 0x78}, {0x3f, 0xf0, 0x3f, 0xbf}},
    /* Fsys: 19414 */
    {20, 0x19414u, 4, LFN, {0x10, 0xf0, 0x01, 0x02}, {0x3f, 0xf0, 0xd5, 0xbe}},
    /* Fsys: positions, classes */
    {21, 0x5071cu, 4, LFN, {0x7f, 0x7f, 0x7f, 0x1f}, {0x7f, 0x7f, 0x7f, 0x7f}},
    {21, 0x50720u, 4, LFN, {0x0b, 0x7d, 0x7d, 0x1d}, {0x7f, 0x7f, 0x7f, 0x7f}},
    {21, 0x50724u, 4, LFN, {0x09, 0x00, 0x00, 0x00}, {0x7f, 0x00, 0x00, 0x00}},
    {21, 0x50748u, 4, LFN, {0x00, 0x10, 0x00, 0x10}, {0x10, 0x10, 0x00, 0x10}},
    {21, 0x50750u, 4, LFN, {0x10, 0x10, 0x04, 0x00}, {0x10, 0x10, 0x04, 0x10}},
    {21, 0x50754u, 4, LFN, {0x00, 0x10, 0x02, 0x08}, {0x10, 0x10, 0x02, 0x08}},
    {21, 0x50760u, 4, LFN, {0x10, 0x10, 0x00, 0x00}, {0x10, 0x10, 0x00, 0x10}},
    {21, 0x50764u, 4, LFN, {0x00, 0x00, 0x00, 0x04}, {0x00, 0x10, 0x00, 0x04}},
    {21, 0x50780u, 4, LFN, {0x50, 0x50, 0x50, 0x40}, {0x50, 0x50, 0x50, 0x50}},
    {21, 0x50784u, 4, LFN, {0x48, 0x40, 0x50, 0x50}, {0x48, 0x50, 0x50, 0x50}},
    /* FuFsys: the cave (0x7d2c) */
    {25, 0x7d2cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb5, 0xfc, 0xf7}},
    {25, 0x7d30u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x78, 0xf9, 0x30, 0xb1}},
    {25, 0x7d34u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xf1, 0x24, 0x04}},
    {25, 0x7d38u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x04, 0xd0, 0x6f, 0xf0}},
    {25, 0x7d3cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x05, 0xfd, 0xf7}},
    {25, 0x7d40u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x7f, 0xbc, 0x10, 0xbd}},
    {25, 0x7d44u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xad, 0xf5, 0x03, 0x6d}},
    {25, 0x7d48u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0x0c, 0x00}},
    {25, 0x7d4cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x80, 0x21, 0x6a, 0x46}},
    {25, 0x7d50u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfb, 0xf7, 0x10, 0xec}},
    {25, 0x7d54u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfc, 0xf7, 0x50, 0xf8}},
    {25, 0x7d58u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb1, 0x05, 0x46}},
    {25, 0x7d5cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfd, 0xf7, 0x70, 0xbc}},
    {25, 0x7d60u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x3b, 0x4c, 0x7c, 0x44}},
    {25, 0x7d64u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x08, 0x22, 0x1d, 0xf8}},
    {25, 0x7d68u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x02, 0x00, 0xa0, 0x54}},
    {25, 0x7d6cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x32, 0x27, 0x2a}},
    {25, 0x7d70u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xf9, 0xd1, 0x54, 0x46}},
    {25, 0x7d74u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x25, 0xfd, 0xf7}},
    {25, 0x7d78u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xd2, 0xbb, 0x10, 0xb5}},
    {25, 0x7d7cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0c, 0x46, 0xfb, 0xf7}},
    {25, 0x7d80u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x7a, 0xea, 0x20, 0x46}},
    {25, 0x7d84u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfb, 0xf7, 0x80, 0xeb}},
    {25, 0x7d88u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0c, 0x28, 0x88, 0xbf}},
    {25, 0x7d8cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x20, 0xbd, 0xe8}},
    {25, 0x7d90u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0x40, 0x1e, 0xf1}},
    {25, 0x7d94u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x06, 0x0e, 0x70, 0x47}},
    {25, 0x7d98u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb5, 0xfb, 0xf7}},
    {25, 0x7d9cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x76, 0xeb, 0x0c, 0x28}},
    {25, 0x7da0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x88, 0xbf, 0x00, 0x20}},
    {25, 0x7da4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xbd, 0x70, 0xb5}},
    {25, 0x7da8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfc, 0xf7, 0x3b, 0xf9}},
    {25, 0x7dacu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xf1, 0x24, 0x04}},
    {25, 0x7db0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x08, 0xbf, 0x00, 0x20}},
    {25, 0x7db4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xd0, 0xb9, 0x07, 0xf1}},
    {25, 0x7db8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x98, 0x00, 0x00, 0xf0}},
    {25, 0x7dbcu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x18, 0xf8, 0x05, 0x46}},
    {25, 0x7dc0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x00}},
    {25, 0x7dc4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0xf0, 0x13, 0xf8}},
    {25, 0x7dc8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xa8, 0x42, 0x0b, 0xd1}},
    {25, 0x7dccu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0x98, 0x01}},
    {25, 0x7dd0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x02}},
    {25, 0x7dd4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x4d, 0xb1, 0x11, 0xf8}},
    {25, 0x7dd8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x3b, 0x12, 0xf8}},
    {25, 0x7ddcu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x6b, 0x01, 0x3d}},
    {25, 0x7de0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xb3, 0x42, 0xf7, 0xd0}},
    {25, 0x7de4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x6f, 0xf0, 0x11, 0x00}},
    {25, 0x7de8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x70, 0xbd, 0x00, 0x20}},
    {25, 0x7decu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x70, 0xbd, 0x02, 0x46}},
    {25, 0x7df0u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x46, 0x12, 0xf8}},
    {25, 0x7df4u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x3b, 0x33, 0xb1}},
    {25, 0x7df8u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x5c, 0x2b, 0x08, 0xbf}},
    {25, 0x7dfcu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x11, 0x46, 0x2f, 0x2b}},
    {25, 0x7e00u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x08, 0xbf, 0x11, 0x46}},
    {25, 0x7e04u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xf5, 0xe7, 0x08, 0x1a}},
    {25, 0x7e08u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x70, 0x47, 0x01, 0xb5}},
    {25, 0x7e0cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x00}},
    {25, 0x7e10u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xff, 0xf7, 0xed, 0xff}},
    {25, 0x7e14u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0xdc, 0x01}},
    {25, 0x7e18u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x01, 0x44, 0x01, 0xbd}},
    {25, 0x7e1cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xb5, 0xfb, 0xf7}},
    {25, 0x7e20u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xec, 0xeb, 0x40, 0xf2}},
    {25, 0x7e24u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x41, 0x01, 0xc8, 0xf2}},
    {25, 0x7e28u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x01, 0x88, 0x42}},
    {25, 0x7e2cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x0e, 0xd1, 0x04, 0x46}},
    {25, 0x7e30u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x07, 0xf1, 0x4c, 0x00}},
    {25, 0x7e34u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xfb, 0xf7, 0x28, 0xeb}},
    {25, 0x7e38u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x3c, 0x28, 0x20, 0x46}},
    {25, 0x7e3cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x06, 0xd9, 0x6f, 0xf0}},
    {25, 0x7e40u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x23, 0x00, 0xbd, 0xe8}},
    {25, 0x7e44u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0x40, 0x1e, 0xf1}},
    {25, 0x7e48u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x04, 0x0e, 0x70, 0x47}},
    {25, 0x7e4cu, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x10, 0xbd, 0x00, 0xbf}},
    {25, 0x7e50u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0xb2, 0x32, 0x01, 0x00}},
    /* FuFsys: the converter bound */
    {23, 0x3e80u, 4, LFN, {0x41, 0x28, 0x8c, 0xbf}, {0x41, 0x28, 0x88, 0xbf}},
    {23, 0x3e84u, 4, LFN, {0x6f, 0xf0, 0x23, 0x05}, {0x00, 0xf0, 0xf9, 0xb8}},
    /* FuFsys: positions, classes */
    {24, 0x6be4u, 4, LFN, {0x00, 0x00, 0x00, 0x10}, {0x00, 0x00, 0x10, 0x10}},
    {24, 0x6bf0u, 4, LFN, {0x04, 0x00, 0x00, 0x10}, {0x04, 0x10, 0x10, 0x10}},
    {24, 0x6c00u, 4, LFN, {0x00, 0x00, 0x00, 0x00}, {0x00, 0x10, 0x00, 0x10}},
    {24, 0x6c20u, 4, LFN, {0x50, 0x40, 0x48, 0x40}, {0x50, 0x50, 0x48, 0x50}},
    {24, 0x6cc4u, 4, LFN, {0x00, 0x00, 0x75, 0x7f}, {0x00, 0x00, 0x7f, 0x7f}},
    {24, 0x6cccu, 4, LFN, {0x7f, 0x1f, 0x0b, 0x7d}, {0x7f, 0x7f, 0x7f, 0x7f}},
    {24, 0x6cd0u, 4, LFN, {0x7d, 0x1d, 0x09, 0x00}, {0x7f, 0x7f, 0x7f, 0x00}},
    /* FuFsys: 5190 */
    {19, 0x5190u, 4, LFN, {0xfe, 0xf7, 0x70, 0xe8}, {0x02, 0xf0, 0xf3, 0xfd}},
    /* FuFsys: 52c0 */
    {19, 0x52c0u, 4, LFN, {0xfe, 0xf7, 0xe2, 0xe8}, {0x02, 0xf0, 0x6a, 0xfd}},
    /* FuFsys: 546c */
    {19, 0x546cu, 4, LFN, {0xfd, 0xf7, 0x02, 0xef}, {0x02, 0xf0, 0x85, 0xfc}},
    /* FuFsys: 4cb8 */
    {18, 0x4cb8u, 4, LFN, {0xff, 0xf7, 0xb3, 0xf9}, {0x03, 0xf0, 0x75, 0xf8}},
    /* FuFsys: 4d20 */
    {18, 0x4d20u, 4, LFN, {0x07, 0xf5, 0xa0, 0x71}, {0x03, 0xf0, 0x73, 0xf8}},
    /* FuFsys: 4ebc */
    {18, 0x4ebcu, 4, LFN, {0xfe, 0xf7, 0x9c, 0xeb}, {0x02, 0xf0, 0xae, 0xff}},
    /* FuFsys: 504c */
    {19, 0x504cu, 4, LFN, {0xfe, 0xf7, 0xe9, 0xff}, {0x02, 0xf0, 0x6e, 0xfe}},
    /* The NFC tag: a link (A7HACKS.INI's nfc = URL). The camera's NFC chip (Sony's NFC Dynamic Tag, "FeliCa
     * Plug", kernel side nfc.ko) acts as an NFC Forum Type 3 Tag whose blocks im.elf's libInfraNfc.so hands out:
     * on every read of block 0 create_ndef_data builds them anew from get_wifi_configuration (a record of type
     * application/x-sony-pmm with the Wi-Fi Direct SSID and passphrase) and get_aar (an Android app record for
     * PlayMemories), and once a phone has read them all, action_notify_handover starts the Wi-Fi handover.
     * Ours: get_wifi_configuration branches to our code in the zeros at the end of the code page (past the last
     * section, 0x4eac; 0x4eb0..0x4fc0 used), which copies one URI record and returns its length (NFCD: the words
     * switches.c's nfcbuild makes from the link, zeros past it); get_aar adds nothing; the call to
     * action_notify_handover goes; guard_airplane_setting says airplane mode is off (Sony's: NFC only then;
     * its state machine asks it at start and on each airplane mode change, so with airplane mode on already,
     * ours counts from the next of those). Each a word written at once, our code before the branch to it,
     * Sony's back the other way round. A new link while
     * ours is in: the words change in place (a phone reading at that moment may get a mixed record once). */
#define NFCD1(o) {11, 0x4eb0u + 4 * (o), 4, NFCD, {0}, {0}}
#define NFCD4(o) NFCD1(o), NFCD1(o + 1), NFCD1(o + 2), NFCD1(o + 3)
#define NFCD16(o) NFCD4(o), NFCD4(o + 4), NFCD4(o + 8), NFCD4(o + 12)
    NFCD16(0), NFCD16(16), NFCD16(32), NFCD16(48), NFCD4(64),       /* NFCW / 4 words */
    {11, 0x4104u, 4, NFC, {0x0b, 0x49, 0x54, 0x23}, {0x00, 0x20, 0x70, 0x47}},  /* get_aar: movs r0, #0; bx lr */
    {11, 0x40bcu, 4, NFC, {0x10, 0x49, 0x92, 0x23}, {0x00, 0xf0, 0xf8, 0xbe}},  /* get_wifi_configuration: b.w 0x4eb0 */
    {11, 0x4458u, 4, NFC, {0xfe, 0xf7, 0xbc, 0xea}, {0xaf, 0xf3, 0x00, 0x80}},  /* blx action_notify_handover  ->  nop.w */
    {12, 0x37ccu, 4, NFC, {0x1e, 0x4b, 0xf0, 0xb5}, {0x01, 0x20, 0x70, 0x47}},  /* guard_airplane_setting: movs r0, #1; bx lr */
};
#define NH24F ((int)(sizeof h24fs / sizeof h24fs[0]))
#define NH24P ((int)(sizeof h24ps / sizeof h24ps[0]))
/* the peaking colour asked for, as the literal's bytes (Cr, Cb, Y, 0); pkon: one is asked for (a7hacks.pk) */
u8 pkw[4];
int pkon;
/* the offset word as its bytes (1, 0, minutes low, high), when the camera knows its offset (cp.tzon: cptz);
 * fuw: the same offset in seconds (signed, little endian), for FuFsys (FUL) */
static u8 tzw[4];
static u8 fuw[4];
/* which places cpapply looks after: 0 the font loop's (all but FSKIND), 1 the file system loop's (TZC, TZL, FUC, FUL, LFN) */
static int cpfs;
#define FSKIND(k) ((k) == TZC || (k) == TZL || (k) == FUC || (k) == FUL || (k) == LFN)
/* is q (n bytes) ours for place P: its new bytes, for PKL any colour word (top byte 0: Sony's is a backup id,
 * 0x01......), for TZL any offset word (low half 1), for FUL any word but Sony's, or for IRIS_S 1..4 digits
 * padded with NULs */
/* the feature a kind belongs to (its places go in together, see cpapply) */
static int h24grp(int k) {
    return k == H24 ? 0 : k == LAY ? 1 : (k == IRIS_T || k == IRIS_S || k == IRIS_W) ? 2 : (k == PKC || k == PKL) ? 3
         : (k == TZC || k == TZL) ? 4 : (k == NFC || k == NFCD) ? 5 : (k == FUC || k == FUL) ? 6 : 7;
}
static int h24ours(const struct h24p *P, const u8 *q) {
    if (P->kind == PKL) return q[3] == 0;
    if (P->kind == TZL) return q[0] == 1 && q[1] == 0;
    if (P->kind == FUL) { for (int j = 0; j < 4; j++) if (q[j] != P->old[j]) return 1; return 0; }   /* any offset */
    if (P->kind == NFCD) return 1;           /* any link (ours alone use these zeros) */
    if (P->kind != IRIS_S) { for (int j = 0; j < P->n; j++) if (q[j] != P->nw[j]) return 0; return 1; }
    int d = 0; while (d < P->n && q[d] >= '0' && q[d] <= '9') d++;
    if (!d) return 0;
    for (int j = d; j < P->n; j++) if (q[j]) return 0;
    return 1;
}
/* The live view's aperture (ACT_IconIris in viewUnified2.so) with a lens that tells none (a manual one) reads
 * "F--": the label's template F${v1:2} with v1 copied (memcpy) from a 4 byte string "--". Ours (manuallens on,
 * with any lens, as the widget takes its template, size and place only when it's built, and a lens change
 * doesn't build it anew): the template ${v1} (0x1e04e7f6, the same in every language), the aperture's formats
 * with the F, and with no aperture the focal length set for SteadyShot, which the widget reads itself (our code
 * above): "F1.8", "135mm". The label, sized for "F5.6", shrinks text wider than itself, so its box is wider and
 * the bottom row moves. The widget is built anew on a change of screen and when a menu (C4) closes, and takes its
 * values then and on its events (event id 0, 1 or 0x18000000, GetEventId at 0x30b74e; other events it ignores);
 * ours lets every event through. irisfl: the manual lens's focal length (the helper's own reading, for the
 * status), 0 with any other. */
static u32 irisfl;
static int irison;               /* the iris places ours, with any lens (manuallens on, MOUNT readable) */
struct cpst cp;                  /* what is in (cpapply): the status line's part, see a7hacks.h */
u32 pkold;                       /* the peaking colour cpapply just took out (Sony's back), 0x1YYCBCR */
int cpapply(int on) {
    static u8 b[4096];
    int ok[NH24F];
    for (int f = 0; f < NH24F; f++) {
        struct h24f *F = &h24fs[f]; ok[f] = 0;
        int mine = 0;                                   /* a place of this loop's in this page? */
        for (int k = 0; k < NH24P; k++) if (h24ps[k].f == f && FSKIND(h24ps[k].kind) == cpfs) mine = 1;
        if (!mine) continue;
        if (!F->map) {
            int h = sc(SYS_OPEN, (long)F->path, 0, 0, 0, 0);
            if (h < 0) continue;
            unsigned long long end = 0;
            if (sc(SYS_LLSEEK, h, 0, 0, (long)&end, 2) < 0 || end != F->size) { sc(SYS_CLOSE, h, 0, 0, 0, 0); continue; }
            long a = sc6(SYS_MMAP2, 0, 4096, 1 /* PROT_READ */, 1 /* MAP_SHARED */, h, (long)(F->page >> 12));
            sc(SYS_CLOSE, h, 0, 0, 0, 0);
            if ((unsigned long)a >= (unsigned long)-4095L) continue;
            sc(SYS_MLOCK, a, 4096, 0, 0, 0);
            F->map = (const u8 *)a;
        }
        /* the page as Sony made it, with ours put back: is it the one we know? */
        for (u32 i = 0; i < 4096; i++) b[i] = F->map[i];
        int good = 1;
        for (int k = 0; k < NH24P; k++) {
            const struct h24p *P = &h24ps[k];
            if (P->f != f) continue;
            const u8 *q = F->map + (P->off - F->page);
            int isold = 1;
            for (int j = 0; j < P->n; j++) if (q[j] != P->old[j]) isold = 0;
            if (!isold && !h24ours(P, q)) good = 0;
            for (int j = 0; j < P->n; j++) b[P->off - F->page + j] = P->old[j];
        }
        ok[f] = good && fnv(b, 4096) == F->hash;
    }
    /* A feature's words go in only if every page it touches is one we know: a call in one page may lead to code in
     * another (a cave), and a page left alone (bytes we don't know: an older build's code, say) must not leave a
     * call to code that isn't there (2026-12-16: the mkdir call went in while the cave page was refused). Else
     * all of that feature's words are Sony's (where their page is one we know). */
    int gok[8];
    for (int g = 0; g < 8; g++) gok[g] = 1;
    for (int k = 0; k < NH24P; k++)
        if (FSKIND(h24ps[k].kind) == cpfs && !ok[h24ps[k].f]) gok[h24grp(h24ps[k].kind)] = 0;
    /* what each place should hold */
    int n = 0, bad = 0; u32 h24c = 0, layc = 0;
    /* Sony's back first, last place first (the template before its string); then ours, in order (the string
     * before the template), so a half done change is still a sensible text */
    for (int pass = 0; pass < 2; pass++)
        for (int x = 0; x < NH24P; x++) {
            int k = pass ? x : NH24P - 1 - x;
            const struct h24p *P = &h24ps[k];
            struct h24f *F = &h24fs[P->f];
            if (FSKIND(P->kind) != cpfs) continue;    /* the other loop's */
            /* each by its switch (switches.c): off, Sony's */
            int mine = P->kind == H24 ? (on && (sw & SW_TIME24)) : P->kind == LAY ? (on && (sw & SW_DISP))
                     : P->kind == IRIS_S ? 0
                     : (P->kind == PKC || P->kind == PKL) ? (on && pkon && (sw & SW_PEAKING))
                     : P->kind == LFN ? (on && (sw & SW_FS))
                     : FSKIND(P->kind) ? (on && cp.tzon && (sw & SW_FS))
                     : (P->kind == NFC || P->kind == NFCD) ? (on && (sw & SW_NFC))
                     : (on && (sw & SW_LENS) && irison);
            if (mine && !gok[h24grp(P->kind)]) { mine = 0; bad = -2; }   /* a page of its feature isn't one we know */
            if (mine != pass) continue;
            if (!ok[P->f]) { bad = -2; continue; }        /* not the library we know: leave it */
            const u8 *want = !mine ? P->old : P->kind == PKL ? pkw : P->kind == TZL ? tzw : P->kind == FUL ? fuw
                          : P->kind == NFCD ? nfcw + (P->off - 0x4eb0u) : P->nw;
            u8 *q = (u8 *)F->map + (P->off - F->page);
            int same = 1;
            for (int j = 0; j < P->n; j++) if (q[j] != want[j]) same = 0;
            if (!same) {
                int r = 1;
                if (P->kind == PKL && !mine && h24ours(P, q))        /* our colour goes: which one it was */
                    pkold = 0x1000000u | (u32)q[2] << 16 | (u32)q[1] << 8 | q[0];
                hold(1);
                if (P->kind == IRIS_W || P->kind == PKL || FSKIND(P->kind) || P->kind == NFC || P->kind == NFCD)
                    r = vrw(mypid, (u32)(unsigned long)q, (u8 *)want, P->n, 1);   /* one aligned word */
                else for (int j = 0; j < P->n && r > 0; j++) {  /* a byte at a time: low first, Sony's back high first */
                    int bb = mine ? j : P->n - 1 - j;
                    if (q[bb] != want[bb]) r = vrw(mypid, (u32)(unsigned long)(q + bb), (u8 *)want + bb, 1, 1);
                }
                sc(0xf0002 /* ARM cacheflush */, (long)q, (long)(q + P->n), 0, 0, 0);
                hold(0);
                if (r <= 0) { bad = -3; continue; }
                /* the call to our code is Sony's again: a moment before our code goes, should the UI be in it */
                if (P->kind == IRIS_W && !mine) { long ts[2] = {0, 200000000}; sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0); }
            }
            if ((P->kind == H24 || P->kind == LAY) && mine) { n++; if (P->kind == H24) h24c++; else layc++; }
        }
    if (!cpfs) { cp.h24 = h24c; cp.lay = layc; }
    cp.iris = 0;                                  /* every iris place ours: the label says so */
    { int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
          if (P->kind != IRIS_T && P->kind != IRIS_W) continue;
          all++; if (h24fs[P->f].map && h24ours(P, h24fs[P->f].map + (P->off - h24fs[P->f].page))) t++; }
      if (t == all && on) cp.iris = irisfl; }
    cp.pk = 0;                                    /* every peaking place ours: the colour (status kYYCBCR) */
    { int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
          if (P->kind != PKC && P->kind != PKL) continue;
          all++; if (h24fs[P->f].map && h24ours(P, h24fs[P->f].map + (P->off - h24fs[P->f].page))) t++; }
      if (t == all && on && pkon) cp.pk = 0x1000000u | (u32)pkw[2] << 16 | (u32)pkw[1] << 8 | pkw[0]; }
    cp.tzin = 0;                                  /* every offset place ours: the offset the files get (status z) */
    { int t = 0, all = 0; const u8 *w = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
          if (!FSKIND(P->kind) || P->kind == LFN) continue;
          const u8 *q = h24fs[P->f].map ? h24fs[P->f].map + (P->off - h24fs[P->f].page) : 0;
          all++; if (q && h24ours(P, q)) { t++; if (P->kind == TZL) w = q; } }
      if (t == all && on && cp.tzon && w) { cp.tzin = 1; cp.tz = (short)(w[2] | w[3] << 8); } }
    if (cpfs) {                              /* every long name place ours (status n) */
        int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
            if (P->kind != LFN) continue;
            all++; if (h24fs[P->f].map && h24ours(P, h24fs[P->f].map + (P->off - h24fs[P->f].page))) t++; }
        cp.lfn = t == all && on && (sw & SW_FS);
    }
    if (!cpfs) {                             /* every NFC place ours, with this link: the tag is it (status u) */
        int t = 0, all = 0; for (int k = 0; k < NH24P; k++) { const struct h24p *P = &h24ps[k];
            if (P->kind != NFC && P->kind != NFCD) continue;
            const u8 *q = h24fs[P->f].map ? h24fs[P->f].map + (P->off - h24fs[P->f].page) : 0;
            const u8 *w = P->kind == NFCD ? nfcw + (P->off - 0x4eb0u) : P->nw;
            all++; if (q) { int same = 1; for (int j = 0; j < P->n; j++) if (q[j] != w[j]) same = 0; t += same; } }
        cp.nfc = t == all && on && (sw & SW_NFC);
    }
    if (!on) for (int f = 0; f < NH24F; f++) if (h24fs[f].map) { sc(SYS_MUNMAP, (long)h24fs[f].map, 4096, 0, 0, 0); h24fs[f].map = 0; }
    return n ? n : bad;
}
/* the focal length set for SteadyShot while the lens mount says no electronic lens (MOUNT: only once checksigs
 * found the camera's code the one we know), else 0 */
static u32 manualfl(void) {
    u8 mnt[4];
    u32 mm = steadyshot();
    return (pread_(MOUNT, mnt, 4) == 0 && rd32(mnt) == 0 && mm > 0 && mm < 10000) ? mm : 0;
}

/* ---- the code patches' part of the UI patcher (patcher.c) ----
 * The focal length for F-- (manuallens), the peaking colour (peaking.c), and through cpapply the 24 hour time, the
 * DISP layouts, the NFC link, each by its switch. */
static int mountok, cplens, cppeak;   /* manuallens, peaking switched on */
void cpstart(void) {
    mountok = checksigs() > 0;        /* the camera's code is the one we know: MOUNT (the lens mount) can be read */
    cplens = (sw & SW_LENS) != 0; cppeak = (sw & SW_PEAKING) != 0;
    pkinit(mountok);                  /* and the peaking colour copies in av-cam */
}
void cpstep(void) {
    irisfl = cplens && mountok ? manualfl() : 0;    /* a lens that tells no aperture: its focal length (status) */
    irison = cplens && mountok;                     /* the iris places: with any lens */
    if (cppeak) pkupdate();                 /* the peaking colour for Custom (and Sony's copies of it) */
    cpapply(1);                           /* and the time in 24 hours, the DISP layouts, ... (each its switch) */
    if (!cppeak) pkgone();                  /* peaking switched off: Sony's Yellow on screen too */
}
/* The 10 s between the patcher's passes, a second at a time (a quarter: the colour, while the app's picker moves):
 * a new focal length (the SteadyShot setting, read every second) gets to the label at once, so it's there when
 * the camera next draws it, and a new peaking colour to the camera; REPORT on a change. 0: nothing to watch (the
 * caller sleeps) */
int cpidle(void (*report)(void)) {
    if (!cplens && !cppeak) return 0;
    for (int w = 0; w < 40; w++) {
        long q[2] = {0, 250000000};
        sc(SYS_NANOSLEEP, (long)q, 0, 0, 0, 0);
        u32 nf = cplens && mountok && (w & 3) == 3 ? manualfl() : irisfl, pk = cp.pk;
        int ch = nf != irisfl;
        if (ch) { irisfl = nf; cpapply(1); }
        if (cppeak) pkupdate();
        if (ch || pk != cp.pk) report();
    }
    return 1;
}
/* the file system patcher's (fs.c): only its own places, and the offset word for the files' times from udate: the
 * camera's minutes east of UTC, when it knows them (its time is set), else none (Sony's "not valid" stays) */
void cpfsloop(void) { cpfs = 1; }
void cptz(void) {
    long t; int off;
    cp.tzon = udread(&t, &off) == 1;
    if (!cp.tzon) return;
    tzw[0] = 1; tzw[1] = 0; tzw[2] = (u8)off; tzw[3] = (u8)((u32)off >> 8);
    u32 secs = (u32)(off * 60);
    fuw[0] = (u8)secs; fuw[1] = (u8)(secs >> 8); fuw[2] = (u8)(secs >> 16); fuw[3] = (u8)(secs >> 24);
}
