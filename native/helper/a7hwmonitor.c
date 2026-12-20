/* a7hwmonitor - the hardware monitor in a terminal: liba7hwmonitor.so, a binary of its own from native/helper (every
 * .c but a7hacks.c and research.c, the other two binaries' mains), so that it is one short command in an SSH session
 * (/etc/bin/a7hwmonitor). The screen and the readings are monitor.c's, shared with the helper's --hw-loop for the
 * app's screen. Needs root (the ADC through /dev/mem, Darwin through /dev/uipc); without, those rows show "--". */
#include "a7hacks.h"

static const char usage[] =
    "Usage: a7hwmonitor (liba7hwmonitor.so)\n"
    "  The hardware monitor in this terminal (80x25, UTF-8, 24-bit colours): temperatures, battery, CPU,\n"
    "  memory, SD card, USB power and Wi-Fi, read once a second. Up and down (arrows, or k and j) move the\n"
    "  highlight, the panel at the right shows that row's help; Q or Ctrl+C ends it. The same screen as\n"
    "  the app's hardware monitor (native/helper/monitor.c).\n"
    "  a7hwmonitor --help    this text\n"
    "\n"
    "This help text was written by an LLM\n";

int main(int argc, char **argv) {
    if (argc >= 2) {
        say(usage);
        return argc == 2 && (eq(argv[1], "--help") || eq(argv[1], "-h")) ? 0 : 1;
    }
    return hwmonitor();
}
