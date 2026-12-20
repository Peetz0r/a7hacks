/* a7hacks - the root side of Peetz0r's α7-hacks (ILCE-7M2 firmware 4.01 only). Shipped in the app as its "native
 * library" liba7hacks.so, so that Android installs it executable; the app runs it as root.
 *
 * Usage (as root): see usage[] below, or run it with --help. The research and test modes (--screenshot,
 * --label-find, --glyph-cache, --android-font, --pic-bench, the memory, register and OSD tests ...) are a binary of
 * their own, liba7research.so: research.c, built from this directory's files but this one (and this one without
 * research.c). The app uses none of them. Both map their data, the arrays of picpatch.h and fontpatch.h, from a
 * third file next to them, liba7data.so (see data.c).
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
 * The UI patcher (--font-patcher; patcher.c): one process, running as long as the camera does, that holds every
 * page of Sony's files we change (a page stays ours only while locked in RAM) and runs each part in turn: the font
 * (font.c), the pictures and text colours (pics.c), the code patches (codepatch.c, peaking.c). Its parts:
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
 * [cM | nocache] [tK | nolabels] [pP[/T] | nopics] [qQ] [rR] [mM] [aA] [noicons] [noandroid] [xX] | partial N/M [pP/T] | off [pics] |
 * badfile | error ...; M = cached characters marked; P/T: pictures done of how many, while they are still being done; Q:
 * pictures left as another way did them (font or accentcolor switched since the camera started); R: pictures that
 * stay Sony's (no room in this colour); M: pictures with shades merged to fit (or only our lettering kept); hH: the time in 24
 * hours (codepatch.c, cpapply) in H places; dD: DISP Level with the histogram, D places; iI: live view shows the focal
 * length I instead of F--; kYYCBCR: focus peaking's
 * "Custom" colour (Sony's Yellow) is ours, in Y, Cb, Cr (from /android/dev/a7hacks.pk); u: the NFC tag is our link
 * (codepatch.c, NFC); xX: X font ranges were half ours at the start (pages read from flash again while no patcher
 * held them: put back to Sony's first, then ours as usual; see fhalf in font.c); fF, sS: seconds from the
 * patcher's start until the font, and the pictures, were all in) goes to
 * /android/dev/a7hacks.ft. A stop (SIGTERM, the app's Restart) is held off while
 * the patcher writes, so nothing is left half written.
 *
 * File system: --fs-patcher runs forever as well, on its own and first (the app reads A7HACKS.INI after its first
 * pass): the SD card's file names are found in any case, long file names work, and files on an exFAT card get the
 * camera's offset from UTC in their times. Status in /android/dev/a7hacks.fs; --fs-restore puts the camera's own back (see "the file
 * system patches" in fs.c).
 *
 * Charging while on: --charge-loop runs forever while A7HACKS.INI's [charge_while_on] is on: the UI no longer
 * opens its USB screens for a charger or power bank, a computer still gets USB mode, and Darwin's charger is set to
 * the current wanted for each (see charge.c). Status in /android/dev/a7hacks.cw.
 *
 * Hardware monitor: --hw-monitor shows temperatures, battery, CPU, memory and more as an old BIOS-style screen in a
 * terminal (an SSH session), until Ctrl+C; --hw-loop writes the same rows for the app's screen to
 * /android/dev/a7hacks.hw once a second, for 10 minutes or until stopped. Only reads (see monitor.c).
 *
 * Static, with musl; the app's Gradle build makes both (task buildHelper, into app/build/helper/armeabi) with
 *   zig cc -target arm-linux-musleabi -mcpu=cortex_a5-neon -Os -static -s -ffunction-sections -fdata-sections \
 *          -Wl,--gc-sections -o liba7hacks.so  (every .c but research.c)
 * and the same for liba7research.so (every .c but a7hacks.c); --gc-sections leaves out what a binary doesn't use.
 * musleabi does all floating point in software, so no VFP or NEON instructions (the CPU, a Cortex-A5, has VFPv4
 * with 16 double registers and no NEON; a test with VFP and NEON instructions reset the whole camera, 2026-12-17)
 * (named lib*.so so that Android installs it, executable, with the app's native libraries)
 */
#include "a7hacks.h"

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
    "  liba7hacks.so --font-patcher                  run forever: UI font, icon and picture lettering, accent colour,\n"
    "                                                24 hour time, F--, DISP Level, peaking colour (each as switched)\n"
    "  liba7hacks.so --font-restore                  all of those: put the camera's own back (the pictures: at the\n"
    "                                                next start of the camera)\n"
    "  liba7hacks.so --fs-patcher                   run forever: SD card file names in any case, long file names,\n"
    "                                                files' UTC offset\n"
    "  liba7hacks.so --fs-restore                    those three: put the camera's own back\n"
    "  liba7hacks.so --set-clock                     Linux's clock: set it from the camera's own (see the source)\n"
    "  liba7hacks.so --version                       when this helper was built (UTC)\n"
    "  liba7hacks.so --help                          this text\n"
    "  liba7hacks.so --osd-loop                      the loop for our own things on Sony's OSD (A7HACKS.INI osd): the\n"
    "                                                clock; and the shutdown screen (A7HACKS.INI shutdown); status in\n"
    "                                                " ODSTATUS "; SIGTERM: Sony's pixels and call back, end\n"
    "  liba7hacks.so --charge-loop                   run forever: charging while on (A7HACKS.INI [charge_while_on];\n"
    "                                                see native/helper/charge.c); status in " CWSTATUS "\n"
    "  liba7hacks.so --hw-monitor                    the hardware monitor in this terminal (80x25, UTF-8, colours):\n"
    "                                                temperatures, battery, CPU, memory...; Ctrl+C ends it\n"
    "  liba7hacks.so --hw-loop                       10 minutes: the hardware monitor's rows once a second to\n"
    "                                                " HWSTATUS ", for the app (see native/helper/monitor.c)\n"
    "\n"
    "The patchers do what /android/dev/a7hacks.on switches on (the app writes it from A7HACKS.INI; no file:\n"
    "all but font and accentcolor; see \"the switches\" in native/helper/switches.c).\n"
    "\n"
    "Each mode is described in native/helper/: a7hacks.c's comment at the top, and the one above its code. The answer\n"
    "is one line on stdout (the lens modes also write it to /android/dev/a7hacks.st); the patchers report to\n"
    "/android/dev/a7hacks.*.\n"
    "\n"
    "The research and test modes (--screenshot, --glyph-cache, --memory-dump ...) are in liba7research.so: see its\n"
    "--help.\n"
    "\n"
    "This help text was written by an LLM\n";
static int run(int argc, char **argv) {
    const char *o = argc >= 2 ? argv[1] : "";
    if (argc == 2 && (eq(o, "--help") || eq(o, "-h"))) { say(usage); return 0; }
    if (argc == 2 && eq(o, "--version")) { out(built); out(" UTC"); return 0; }
    if (argc == 2 && eq(o, "--exposure-patcher")) return exposure(1);
    if (argc == 2 && eq(o, "--exposure-restore")) return exposure(0);
    if (argc == 2 && eq(o, "--label-patcher")) return label();
    if (argc == 2 && eq(o, "--font-patcher")) return patcher(1);
    if (argc == 2 && eq(o, "--font-restore")) return patcher(0);
    if (argc == 2 && eq(o, "--fs-patcher")) return fspatch(1);
    if (argc == 2 && eq(o, "--fs-restore")) return fspatch(0);
    if (argc == 2 && eq(o, "--set-clock")) return setclock();
    if (argc == 2 && eq(o, "--osd-loop")) return osdrun(0, 1);
    if (argc == 2 && eq(o, "--charge-loop")) return chargeloop();
    if (argc == 2 && eq(o, "--hw-monitor")) return hwmonitor();
    if (argc == 2 && eq(o, "--hw-loop")) return hwloop();
    char m = eq(o, "--lens-write") ? 'L' : eq(o, "--lens-read") ? 'R' : 0;
    if (!m || argc < 3) { out("error usage"); return 1; }
    return lens(argc, argv, m);
}

/* prints the answer and leaves "id answer" in STATUS (written to a temporary name, then renamed) */
static int finish(int argc, char **argv, int code) {
    if (mlen == 11 && same(msg, "error usage", 11)) out(" (see --help)");
    if (argc == 2 && (eq(argv[1], "--help") || eq(argv[1], "-h"))) return code;     /* the help is all */
    if (argc == 2 && eq(argv[1], "--hw-monitor")) return code;                      /* the screen is all */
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

int main(int argc, char **argv) { dataopen(); return finish(argc, argv, run(argc, argv)); }
