#include "a7hacks.h"
/* a7hacks - the root side of Peetz0r's α7-hacks (ILCE-7M2 firmware 4.01 only). Shipped in the app as its "native
 * library" liba7hacks.so, so that Android installs it executable; the app runs it as root.
 *
 * Usage (as root): see usage[] below, or run it with --help.
 *
 * Manual lens EXIF info (--lens-write, --lens-read): the camera fills EXIF LensModel / FocalLength / FNumber /
 * MaxApertureValue from this block when no electronic lens is attached (it is what CameraEx.setExifInfo()
 * sets). It lives in av-cam's RAM, so a reboot clears it. Before touching anything the program checks that the
 * av-cam code around the block is exactly what it was written for, and that the block looks sane; otherwise it
 * writes nothing. id is a number the caller chooses. The answer is one line, printed and also written as
 * "id answer" to /android/dev/a7hacks.st (RAM), where the app picks it up:
 *   same | written ... | disabled | off | block ... | badsig | badblk ... | error ...
 *
 * Exposure focal length (--exposure-patcher): with ISO AUTO "Standard" the camera picks the slowest shutter
 * speed from the lens's focal length, which is 0 without an electronic lens (it then falls back to 1/60). The
 * exposure code fetches that focal length with one call at 0x234b96; the exposure patcher replaces that call
 * with a load from a 2-byte mailbox (unused alignment padding at 0x233ef6) holding the SteadyShot focal length,
 * read from the sampler's /android/dev/a7hacks.ss. Four times a second it checks the lens mount: as soon as an
 * electronic lens is attached (or the SteadyShot setting can't be read) it puts the original call back, so such
 * lenses always use their own focal length. Enabling writes the mailbox before the call site, disabling
 * restores the call site before the mailbox. Status lines (on N | lens | off | badsig | badsite | error ...) go
 * to /android/dev/a7hacks.ex when they change.
 *
 * Menu labels (--label-patcher): the English menu item for the SteadyShot focal length reads "SteadyS. Focal
 * Len.", and the peaking colour menu's third choice "Yellow" (its colour is ours: see codepatch.c, peaking). The
 * camera UI (im.elf, which runs libObj.so) reads its strings from /usr/share/app/string_english.uxc into its own
 * memory once per boot (with O_DIRECT, so there's no page-cache copy). The label patcher finds that copy and
 * writes "Manual Focal Length" and "Custom" over the texts: the same lengths, so nothing else moves. A string
 * record is a u32 id, the text and a NUL; we only touch a complete record (id 0x1e04f85a or 0x1e04e566 + the
 * exact old text). The UI's memory is reached via /proc/PID/pagemap (virtual -> physical) and /dev/mem; only
 * that process's pages are read, and only addresses in RAM. The UI only loads the menu strings when it needs
 * them (the first time the menu opens, say), so until both labels turn up the patcher looks every 10 s at just
 * the memory the UI has newly taken into use (pages that weren't there, or sat in another frame, at the previous
 * look), and through all of it after 10, 20, 40 ... s, then every 5 minutes. Once found, it checks the copies it
 * knows about every 2 s (and renames a fresh one again), and looks for other copies every 5 minutes. Status (on N | waiting MB | noui | error ...) goes to
 * /android/dev/a7hacks.ui. --label-find does the search once without writing and lists what it found;
 * "--label-find --all" looks in every process.
 *
 * UI font (--font-patcher): the camera UI draws Latin, Greek and Cyrillic text with Univers, embedded in
 * /usr/share/app/UniversOTS-SJ_wIcon.ltt, and reads the outlines of the characters from that file as it needs
 * them (through the kernel's file cache, 1 KB at a time). The font patcher maps the file and locks it in RAM, so
 * its cached pages can't be dropped and re-read from flash, finds where those pages are (/proc/self/pagemap)
 * and writes Comic Relief outlines over the Univers ones through /dev/mem (fontpatch.h, made by generate/gen.py fonts).
 * Every changed character keeps its place, its byte range and its width, so the UI can't tell, and any mix of
 * old and new data is still a valid font. Nothing reaches flash: the kernel treats the pages as unchanged and
 * /usr is read-only; a reboot gives Univers back, and so does --font-restore (after the patcher has been
 * stopped), which drops the file's pages from the file cache so they are read from flash again. Before writing
 * anything the patcher checks that every range holds the original bytes (by hash) or already the new ones. The
 * UI's font engine also keeps images of characters it has drawn, and the camera boots from a memory snapshot in
 * which that cache already holds Univers ones, so after writing the patcher marks the cached images stale and
 * the engine draws them again from the file (see "the UI's glyph cache" in uicache.c); --font-restore does the same
 * after putting Univers back. The icon font /usr/share/app/Sony_DI_Icons.ttf gets the same treatment: the
 * lettering inside its icons (AWB, MF, ISO ...) is redrawn in Comic Relief Bold, each icon keeping its own bytes
 * (generate/icons/); so does Android's own Univers (/android/system/fonts/UniversOTS-SJ.ttf, the same font: see AF),
 * put back from flash rather than dropped, after which the launcher and the soft keyboard are restarted (arestart);
 * so do the camera's pictures (pics.c), and the orange accent colour turns green (pictures and
 * color_cmn.uxc, style_cmn.uxc). Each by its switch (font, accentcolor, ...: see "the switches" in switches.c); the patcher
 * leaves a file alone that isn't exactly the one this was made for (status gets "noicons" / "noandroid" / "nopics"). Status (on N
 * [cM | nocache] [tK | nolabels] [pP[/T] | nopics] [qQ] [rR] [mM] [aA] [noicons] [noandroid] | partial N/M [pP/T] | off [pics] |
 * badfile | error ...; M = cached characters marked; P/T: pictures done of how many, while they are still being done; Q:
 * pictures left as another way did them (font or accentcolor switched since the camera started); R: pictures that
 * stay Sony's (no room in this colour); M: pictures with shades merged to fit (or only our lettering kept); hH: the time in 24
 * hours (codepatch.c, clock24) in H places; dD: DISP Level with the histogram, D places; iI: live view shows the focal
 * length I instead of F--; kYYCBCR: focus peaking's
 * "Custom" colour (Sony's Yellow) is ours, in Y, Cb, Cr (from /android/dev/a7hacks.pk); u: the NFC tag is our link
 * (codepatch.c, NFC); fF, sS: seconds from the
 * patcher's start until the font, and the pictures, were all in) goes to
 * /android/dev/a7hacks.ft. A stop (SIGTERM, the app's Restart) is held off while
 * the patcher writes, so nothing is left half written.
 *
 * File system: --fs-patcher runs forever as well, on its own and first (the app reads A7HACKS.INI after its first
 * pass): the SD card's file names are found in any case, long file names work, and files on an exFAT card get the
 * camera's offset from UTC in their times. Status in /android/dev/a7hacks.fs; --fs-restore puts the camera's own back (see "the file
 * system patches" in fs.c).
 *
 * Static, with musl; the app's Gradle build makes it (task buildHelper, into app/build/helper/armeabi) with
 *   zig cc -target arm-linux-musleabi -mcpu=cortex_a5-neon -Os -static -s -o liba7hacks.so *.c
 * musleabi does all floating point in software, so no VFP or NEON instructions (the CPU, a Cortex-A5, has VFPv4
 * with 16 double registers and no NEON; a test with VFP and NEON instructions reset the whole camera, 2026-12-17)
 * (named lib*.so so that Android installs it, executable, with the app's native libraries)
 */
/* When this helper was built: "yyyy-mm-dd HH:MM:SS", UTC (Gradle's buildHelper passes it). --version prints it; the
 * app runs that (as itself, no root needed) for its info dialog. */
#ifndef A7_BUILT
#define A7_BUILT "unknown"
#endif
static const char built[] = "a7hacks helper built " A7_BUILT;

/* --help (and the list of modes: the comment at the top points here) */
static const char usage[] =
    "Usage (as root):\n"
    "  liba7hacks.so --lens-write id 0               manual lens EXIF info off (the camera behaves as without us)\n"
    "  liba7hacks.so --lens-write id 1 fnum fden anum aden mnum mden [namehex]\n"
    "      focal length fnum/fden, F-number anum/aden, widest aperture as an APEX value (2 log2 N, EXIF\n"
    "      MaxApertureValue: the camera copies it as it is) mnum/mden,\n"
    "      lens name as hex bytes (at most 64). Numbers are decimal.\n"
    "  liba7hacks.so --lens-read id                  show the block\n"
    "  liba7hacks.so --exposure-patcher              run forever: exposure focal length (see the source)\n"
    "  liba7hacks.so --exposure-restore              exposure focal length: put the camera's own back\n"
    "  liba7hacks.so --label-patcher                 run forever: menu label (see the source)\n"
    "  liba7hacks.so --label-find [--all]            menu label, read only: show where the label is\n"
    "  liba7hacks.so --font-patcher                  run forever: UI font, icon and picture lettering, accent colour,\n"
    "                                                24 hour time, F--, DISP Level, peaking colour (each as switched)\n"
    "  liba7hacks.so --font-restore                  all of those: put the camera's own back (the pictures: at the\n"
    "                                                next start of the camera)\n"
    "  liba7hacks.so --android-font [--off]          test: Comic in Android's fonts only (Univers, Roboto Bold, the\n"
    "                                                icons), held until stopped (--off: Sony's back, from flash)\n"
    "  liba7hacks.so --fs-patcher                   run forever: SD card file names in any case, long file names,\n"
    "                                                files' UTC offset\n"
    "  liba7hacks.so --fs-restore                    those three: put the camera's own back\n"
    "  liba7hacks.so --set-clock                     Linux's clock: set it from the camera's own (see the source)\n"
    "  liba7hacks.so --version                       when this helper was built (UTC)\n"
    "  liba7hacks.so --help                          this text\n"
    "  liba7hacks.so --memory-dump path [--all]      copy the UI's own data to path (for study elsewhere;\n"
    "                                                --all: and the driver memory it has mapped, RAM pages only)\n"
    "  liba7hacks.so --memory-changes start len [ms]  which 64 KB blocks of physical memory change (read only)\n"
    "  liba7hacks.so --reg-read addr n               n 32-bit hardware registers from addr on (read only)\n"
    "  liba7hacks.so --mem-find hex start len        where a byte string is in physical RAM (read only)\n"
    "  liba7hacks.so --off-watch path seconds        log what changes around a switch-off (read only)\n"
    "  liba7hacks.so --off-timing path seconds       display vs power-off log line at a switch-off, ~1 ms (read only)\n"
    "  liba7hacks.so --gif-bench                     test: time per frame of the shutdown GIF (decode, scale, blend)\n"
    "  liba7hacks.so --mem-bench                     test: copy speeds into/out of the shown OSD buffer and RAM\n"
    "  liba7hacks.so --lv-timing ms                  when the live view buffers change and flip (read only)\n"
    "  liba7hacks.so --ram-watch path secs start:len ...\n"
    "                                                which words of physical RAM change, and when (read only)\n"
    "  liba7hacks.so --arm7-sram path                the ARM7 core's 16 KB SRAM to path (read only)\n"
    "  liba7hacks.so --osd-mark shown|hidden secs    test: a magenta square in the shown/hidden OSD buffer\n"
    "  liba7hacks.so --toast-test secs [repaint|cached] test: a translucent box in both OSD buffers; how Sony's redraws\n"
    "                                                treat it (printed), then Sony's pixels back where ours still are;\n"
    "                                                repaint: put it back every ~1 ms where Sony painted over it;\n"
    "                                                cached: the same, reading Sony's pixels through the cache\n"
    "  liba7hacks.so --osd-loop                      the loop for our own things on Sony's OSD (A7HACKS.INI osd): the\n"
    "                                                clock; and the shutdown screen (A7HACKS.INI shutdown); status in\n"
    "                                                " ODSTATUS "; SIGTERM: Sony's pixels and call back, end\n"
    "  liba7hacks.so --clock-test secs               test: the same for secs (at most 600), printing what it did\n"
    "  liba7hacks.so --osd-probe                     the live view's and OSD's flips for 1 s, and Sony's pixels where\n"
    "                                                the clock looks for a menu (read only)\n"
    "  liba7hacks.so --osd-trace secs                test: how Sony redraws its OSD pair (registers, box rows lost),\n"
    "                                                at ~0.1 ms, at most 5 s; Sony's pixels back at the end\n"
    "  liba7hacks.so --ui-find hex                   where a byte string is in the UI's own data (read only)\n"
    "  liba7hacks.so --screenshot [osd.png lv.png] both.png\n"
    "                                                Sony's own screen as a PNG: its OSD over the live view (LCD or\n"
    "                                                EVF, as shown); with three names also each on its own\n"
    "  liba7hacks.so --pic-census                    which of our pictures the UI has unpacked now (read only)\n"
    "  liba7hacks.so --pic-flash                     read every picture's original from flash and check it (changes nothing)\n"
    "  liba7hacks.so --pic-bench [HUE]               time the picture patcher on the camera, the switches' way, or with the\n"
    "                                                accent in HUE (-999 .. 999; changes nothing)\n"
    "  liba7hacks.so --glyph-cache [--mark-stale | --list] [--all]\n"
    "                                                UI font: show the UI's glyph cache (--mark-stale: and mark it\n"
    "                                                stale; --list: and list, with pictures, the glyphs drawn since;\n"
    "                                                --all: look in every process, not just the UI)\n"
    "\n"
    "The patchers do what /android/dev/a7hacks.on switches on (the app writes it from A7HACKS.INI; no file:\n"
    "all but font and accentcolor; see \"the switches\" in native/helper/switches.c).\n"
    "\n"
    "Each mode is described in native/helper/: a7hacks.c's comment at the top, and the one above its code. The answer\n"
    "is one line on stdout (the lens modes also write it to /android/dev/a7hacks.st); the patchers report to\n"
    "/android/dev/a7hacks.*.\n"
    "\n"
    "This help text was written by an LLM\n";
static int eqn(const char *a, const char *b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 0; return 1; }
int eq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int run(int argc, char **argv) {
    const char *o = argc >= 2 ? argv[1] : "";
    const char *o2 = argc >= 3 ? argv[2] : "";
    if (argc == 2 && (eq(o, "--help") || eq(o, "-h"))) { say(usage); return 0; }
    if (argc == 2 && eq(o, "--version")) { out(built); out(" UTC"); return 0; }
    if (argc == 2 && eq(o, "--exposure-patcher")) return exposure(1);
    if (argc == 2 && eq(o, "--exposure-restore")) return exposure(0);
    if (argc == 2 && eq(o, "--label-patcher")) return label();
    if (argc == 2 && eq(o, "--font-patcher")) return font(1);
    if (argc == 2 && eq(o, "--font-restore")) return font(0);
    if (argc == 2 && eq(o, "--android-font")) return afont(1);
    if (argc == 3 && eq(o, "--android-font") && eq(o2, "--off")) return afont(0);
    if (argc == 2 && eq(o, "--fs-patcher")) return fspatch(1);
    if (argc == 2 && eq(o, "--fs-restore")) return fspatch(0);
    if (argc == 2 && eq(o, "--set-clock")) return setclock();
    if (eq(o, "--screenshot") && (argc == 3 || argc == 5)) return screenshot(argc, argv);
    if (argc == 2 && eq(o, "--pic-census")) return census();
    if (argc == 2 && eq(o, "--pic-bench")) return bench(999);
    if (argc == 2 && eq(o, "--pic-flash")) return picflash();
    if (argc == 3 && eq(o, "--pic-bench")) {
        const char *a = argv[2]; int neg = *a == '-', h = 0, any = 0;
        for (a += neg; *a >= '0' && *a <= '9' && h < 1000; a++, any = 1) h = h * 10 + *a - '0';
        if (!any || *a) { out("--pic-bench: a hue, -999 .. 999"); return 1; }
        return bench(neg ? -h : h);
    }
    if (eq(o, "--memory-dump") && (argc == 3 || (argc == 4 && eq(argv[3], "--all")))) return memdump(argv[2], argc == 4);
    if (eq(o, "--memory-changes") && (argc == 4 || argc == 5)) return memchanges(argv[2], argv[3], argc == 5 ? argv[4] : 0);
    if (argc == 4 && eq(o, "--reg-read")) return regread(argv[2], argv[3]);
    if (argc == 4 && eq(o, "--off-watch")) return offwatch(argv[2], argv[3]);
    if (argc == 4 && eq(o, "--off-timing")) return offtiming(argv[2], argv[3]);
    if (argc == 2 && eq(o, "--gif-bench")) return gifbench();
    if (argc == 2 && eq(o, "--mem-bench")) return membench();
    if (argc == 3 && eq(o, "--lv-timing")) return lvtiming(argv[2]);
    if (argc >= 5 && eq(o, "--ram-watch")) return ramwatch(argc, argv);
    if (argc == 3 && eq(o, "--arm7-sram")) return arm7sram(argv[2]);
    if (argc == 4 && eq(o, "--osd-mark")) return osdmark(argv[2], argv[3]);
    if (argc == 3 && eq(o, "--osd-trace")) return osdtrace(argv[2]);
    if (argc == 3 && eq(o, "--clock-test")) return clocktest(argv[2]);
    if (argc == 2 && eq(o, "--osd-loop")) return osdrun(0, 1);
    if (argc == 2 && eq(o, "--osd-probe")) return osdprobe();
    if ((argc == 3 || argc == 4) && eq(o, "--toast-test")) return toasttest(argv[2], argc == 4 ? argv[3] : 0);
    if (argc == 3 && eq(o, "--ui-find")) return uifind(argv[2]);
    if (argc == 5 && eq(o, "--mem-find")) return memfind(argv[2], argv[3], argv[4]);
    if (eq(o, "--glyph-cache")) {
        int mode = 0;
        for (int i = 2; i < argc; i++) {
            if (eq(argv[i], "--mark-stale")) mode = 1;
            else if (eq(argv[i], "--list")) mode = 2;
            else if (eq(argv[i], "--all")) cacheall = 1;
            else { out("error usage"); return 1; }
        }
        return cacheshow(mode);
    }
    if (eq(o, "--label-find") && (argc == 2 || (argc == 3 && eq(o2, "--all")))) return labshow(argc == 3);
    char m = eq(o, "--lens-write") ? 'L' : eq(o, "--lens-read") ? 'R' : 0;
    if (!m || argc < 3) { out("error usage"); return 1; }
    return lens(argc, argv, m);
}

/* prints the answer and leaves "id answer" in STATUS (written to a temporary name, then renamed) */
static int finish(int argc, char **argv, int code) {
    if (mlen == 11 && eqn(msg, "error usage", 11)) out(" (see --help)");
    if (argc == 2 && (eq(argv[1], "--help") || eq(argv[1], "-h"))) return code;     /* the help is all */
    msg[mlen++] = '\n';
    sc(SYS_WRITE, 1, (long)msg, mlen, 0, 0);
    if (argc == 2 && eq(argv[1], "--set-clock")) { msg[mlen - 1] = 0; statusto(CKSTATUS, CKSTATUS ".t", msg); msg[mlen - 1] = '\n'; }
    if (argc >= 3 && (eq(argv[1], "--lens-write") || eq(argv[1], "--lens-read"))) {
        int f = sc(SYS_OPEN, (long)STATUS ".t", 01 | 0100 | 01000, 0644, 0, 0);   /* O_WRONLY|O_CREAT|O_TRUNC */
        if (f >= 0) {
            int n = 0; while (argv[2][n] && n < 12) n++;
            sc(SYS_WRITE, f, (long)argv[2], n, 0, 0);
            sc(SYS_WRITE, f, (long)" ", 1, 0, 0);
            sc(SYS_WRITE, f, (long)msg, mlen, 0, 0);
            sc(SYS_CLOSE, f, 0, 0, 0, 0);
            sc(SYS_RENAME, (long)STATUS ".t", (long)STATUS, 0, 0, 0);
        }
    }
    return code;
}

int main(int argc, char **argv) { return finish(argc, argv, run(argc, argv)); }
