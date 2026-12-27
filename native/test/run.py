#!/usr/bin/python3
"""Before/after tests for the root helper (native/helper/): runs two builds of it on the same fake camera and
says where they do something different. See --help."""
import argparse
import concurrent.futures
import functools
import re
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
PROJECT = os.path.dirname(REPO)

HELP = """\
Runs two test builds of the helper (-DA7TEST: native/test/shim.c in front of its syscalls, sys.c) in the same fake camera
and compares everything each one does: exit status, stdout, stderr, the files it leaves, every physical memory page
it changes (the fake /dev/mem), and the shim's log of memory writes (in order), kills, ioctls and clock settings.
The reference is a commit (--ref, default HEAD), the other build is the working tree (or --new COMMIT); "-" for
either means the working tree.

The fake camera (made once per capture under build/test/, then copied per run with reflinks) is a chroot, entered
with unshare (user, mount and PID namespaces: no root, and nothing reaches the host's processes or clock), and the
ARM helper runs in it through qemu-user (Fedora: qemu-user, qemu-user-binfmt). Inside:
  - from the capture (native/test/capture.c, made on the camera; --capture): every process's /proc/PID files, the
    UI's pagemap, its RAM pages and the other physical ranges, in /dev/mem (a sparse file; /dev/stream is the
    same file), /proc/mounts and /proc/udm/udate;
  - from the unpacked firmware (--firmware, fwtool's nflasha folder): /usr/share/app, the libraries the helper
    patches, Android's fonts. Each file's page cache is a fixed place in /dev/mem, filled with the file, except the
    pages the UI has mapped, which keep its physical addresses (the shim does the mapping);
  - the flash: the partitions' ext2 images (the firmware's nflashaN_unpacked) at their devices' paths from
    /proc/mounts, and each firmware file's blocks in them (debugfs), for the shim's FIBMAP; drop_caches gives the
    file pages nobody has mapped their files' bytes again (as the kernel reads them from flash anew);
  - the time: a fake clock (the shim), and each case's stop time, after which the helper gets SIGTERM.
A case can be several steps in the same fake camera (first --font-patcher, then --font-restore); the files and the
memory are compared after every step. The shim is the tests' own: both builds get the working tree's
native/test/shim.c.
Captures and firmware hold Sony's data: they stay outside the repo (default: ../testdata, ../firmware/nflasha).

Builds: commits with the old entry point (_start_c) with clang -nostdlib (a7hacks.clang in local.properties, else
clang); later ones with zig cc and musl (a7hacks.zig, ZIG, else zig), as app/build.gradle does. Since research.c
has a main of its own, each side is two binaries, the helper and liba7research.so; the research cases (RESEARCH)
run the second (before that, one binary did both). Since native/data, both map the data file liba7data.so, which
runs put next to them (/test).

Usage: run.py [--ref COMMIT] [--new COMMIT] [--case NAME ...] [-j N] [--list] [--keep] [--capture FILE] [--firmware DIR]
  --list      the cases, with what each runs
  --keep      leave each run's fake camera in build/test/runs/ for a look
  --show      print what each build did (stdout, log size, pages), not only the differences
  -j N        runs at a time (default: the number of CPUs); each has its own fake camera, the results print
              in case order all the same
Exit status: 0 both builds did the same in every case, 1 some case differs, 2 couldn't run.

This help text was written by an LLM"""

# ---- the cases ----
# name, arguments, files to put in the fake camera first ("shim": more lines for /test/shim.conf, e.g. lvflip: a
# running live view), stop time (fake seconds)
SS50 = "32,00,\n"                       # SteadyShot focal length 50 mm (a7hacks.ss, as the sampler writes it)
ALL = "font accentcolor=120 time24 manuallens displevel peaking filesystem nfc=https://example.org/a7 osd shutdown=2.5\n"


# ---- the shutdown screen's test pictures (made here: nothing of anyone's) ----
def lzw(data, mcs=8):
    """GIF's LZW of the colour indexes DATA, codes from mcs + 1 bits up to 12, a clear code when the table is full"""
    clear, end = 1 << mcs, (1 << mcs) + 1
    out, acc, nb = bytearray(), 0, 0
    def emit(c, size):
        nonlocal acc, nb
        acc |= c << nb
        nb += size
        while nb >= 8:
            out.append(acc & 255)
            acc >>= 8
            nb -= 8
    size, table, nxt = mcs + 1, {bytes([i]): i for i in range(1 << mcs)}, end + 1
    emit(clear, size)
    w = b""
    for c in data:
        wc = w + bytes([c])
        if wc in table:
            w = wc
            continue
        emit(table[w], size)
        if nxt < 4096:
            table[wc] = nxt
            nxt += 1
            if nxt > (1 << size) and size < 12:
                size += 1
        else:
            emit(clear, size)
            size, table, nxt = mcs + 1, {bytes([i]): i for i in range(1 << mcs)}, end + 1
        w = bytes([c])
    if w:
        emit(table[w], size)
    emit(end, size)
    if nb:
        out.append(acc & 255)
    return bytes(out)


def gif(w, h, palette, frames):
    """a GIF: w x h, the global colour table PALETTE (256 RGB), looping; FRAMES: (x, y, fw, fh, indexes, delay in
    1/100 s, disposal, transparent index or None)"""
    b = bytearray(b"GIF89a" + struct.pack("<HHBBB", w, h, 0xf7, 0, 0) + bytes(c for rgb in palette for c in rgb))
    b += b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00"
    for x, y, fw, fh, px, delay, disposal, tr in frames:
        b += b"\x21\xf9\x04" + bytes([disposal << 2 | (tr is not None)]) + struct.pack("<HB", delay, tr or 0) + b"\x00"
        b += b"\x2c" + struct.pack("<HHHHB", x, y, fw, fh, 0) + b"\x08"
        d = lzw(bytes(px))
        for i in range(0, len(d), 255):
            b += bytes([len(d[i:i + 255])]) + d[i:i + 255]
        b += b"\x00"
    return bytes(b + b"\x3b")


@functools.lru_cache(maxsize=None)
def sdpicture(kind):
    """SDPIC as the app makes it (ShutdownPicture): "A7SD" + a 640 x 480 RGBA4444 frame (SHUTDOWN.PNG), its top half
    opaque, its bottom half half transparent (over Sony's OSD); or "A7SG" + a GIF: "gif" 320 x 240 (scaled), four
    frames with each disposal and transparency; "gif640" 640 x 480 (no scaling), two frames"""
    if kind == "png":
        return b"A7SD" + b"".join(struct.pack("<H", (x // 40 % 16) << 12 | (y // 30 % 16) << 8 | 0x50 | (15 if y < 240 else 8))
                                  for y in range(480) for x in range(640))
    pal = [((i * 37) & 255, (i * 91) & 255, (i * 53 + 40) & 255) for i in range(256)]
    if kind == "gif640":
        f = lambda k: [(x // 32 + y // 24 + k * 7) % 255 + 1 for y in range(480) for x in range(640)]
        return b"A7SG" + gif(640, 480, pal, [(0, 0, 640, 480, f(0), 30, 1, None), (0, 0, 640, 480, f(1), 50, 1, None)])
    full = lambda k: [(x // 16 * 3 + y // 12 * 5 + k) % 255 + 1 for y in range(240) for x in range(320)]
    part = lambda fw, fh, k: [0 if (x + y) % 7 == 0 else (x * y + k) % 255 + 1 for y in range(fh) for x in range(fw)]
    return b"A7SG" + gif(320, 240, pal, [(0, 0, 320, 240, full(0), 10, 1, None),
                                         (50, 40, 100, 80, part(100, 80, 3), 20, 2, 0),
                                         (150, 100, 120, 60, part(120, 60, 9), 30, 3, 0),
                                         (0, 0, 320, 240, [0 if x < 40 else v for x, v in zip([i % 320 for i in range(320 * 240)], full(5))], 40, 0, 0)])


SDPIC = "/android/mnt/wv_cache/a7hacks-shutdown.bin"
SDOFF = "lvflip\npoke 3 {ui} 0700000000000000\n"      # at 3 s: OFF_BY_KEY (7), not answered yet (0)
APPS = {"/proc/%d/oom_adj" % p: "%d\n" % adj for p, adj in ((30001, 0), (30002, 7), (30003, 0))}
APPS.update({"/test/uid-%d" % p: "%d\n" % u for p, u in ((30001, 10013), (30002, 10012), (30003, 1000))})


def uidata(root):
    """the capture's camera UI (the process running libObj.so): its pid, and the shutdown screen's two words there
    (libObj's code mapping + 0xff33c0, shutdown.c's SD_DATA)"""
    for p in sorted(os.listdir(rpath(root, "/proc"))):
        if p.isdigit() and os.path.exists(rpath(root, "/proc/%s/maps" % p)):
            for line in open(rpath(root, "/proc/%s/maps" % p)):
                if line.rstrip().endswith("/libObj.so") and line.split()[1][2] == "x":
                    return int(p), int(line.split("-")[0], 16) + 0xff33c0
    die("no camera UI in the capture")
# charging while on (--charge-loop, charge.c): UsbControl's jack 1 word in the UI (its object at 0x08100b80 in every
# capture so far, + 0xd0; 0 in them all: made in the service mode), the VBUS (232) and USB controller (227)
# interrupt counts, switch-offs (suspend). A computer answers a "jack 1 = 1" with hundreds of controller interrupts
# (scripted here a second after the plug-in or the resume; the loop looks 2 s on), a charger with none.
JACK1 = 0x08100c50
def jack(at, v):
    return "poke %d {uipid} %x %02x000000\n" % (at, JACK1, v)
def irq(at, num, add=1):
    return "irq %d %d %d\n" % (at, num, add)
def suspend(at, dur, k=1):
    """a switch-off of DUR s at AT; av-cam's thread (the capture's, {kliro}) gets a new pid, the K-th"""
    return "suspend %d %d {kliro} {kliro%d}\n" % (at, dur, k)
def cw(shim):
    return {"/android/dev/a7hacks.on": "charge=1400,500\n", "shim": shim}
def battery(flags, v, use=1):
    """Darwin's battery state (as read on the camera 2026-12-22: limit 748), the word with the "empty" bits FLAGS"""
    return "".join("darwinmem %x %x\n" % w for w in ((0x20003c90, 0x60000300 | use << 24), (0x20003ca8, 748 << 16 | 732),
                                                      (0x20003cac, v << 16 | v), (0x20003cb4, flags)))
PLUG_COMPUTER = jack(2, 1) + irq(2, 232) + irq(3, 227, 300)        # in the computer state from ~4 s
PLUG_CHARGER = jack(2, 1) + irq(2, 232)                             # in the charger state from ~4 s
SERVICE_BUSY = "".join(irq(t, 227, 2) for t in range(1, 9))         # an idle camsh session: 2 interrupts every 2 s
# (a suspend moves every clock: what comes after a switch-off of 5 s at 6 s happens from 11 s on)
CHARGE = [
    ("charge-computer", ["--charge-loop"], cw(PLUG_COMPUTER), 8),
    ("charge-charger", ["--charge-loop"], cw(PLUG_CHARGER), 8),
    ("charge-unplug", ["--charge-loop"], cw(PLUG_CHARGER + jack(6, 0) + irq(6, 232)), 10),
    # switched off and on with a computer, the loop sees nothing of it: jack 1 back at 1 before it runs again
    ("charge-resume-same", ["--charge-loop"], cw(PLUG_COMPUTER + jack(6, 0) + jack(6, 1) + suspend(6, 5)
                                                  + irq(12, 227, 300)), 17),
    # as seen 2026-12-20 (first): at the switch-off jack 1 goes 0 with a VBUS count (the port powering down), the
    # loop sees it; after the switch-on jack 1 is 1 again without one
    ("charge-resume-vbus", ["--charge-loop"], cw(PLUG_COMPUTER + jack(6, 0) + irq(6, 232) + suspend(7, 5)
                                                  + jack(12, 1) + irq(13, 227, 300)), 18),
    # jack 1 still 0 when the loop runs again, 1 a second later (UsbControl's switch-on after ours)
    ("charge-resume-late", ["--charge-loop"], cw(PLUG_COMPUTER + jack(6, 0) + suspend(6, 5) + jack(12, 1)
                                                  + irq(13, 227, 300)), 18),
    # a charger: Darwin forgets the setting at the switch-on
    ("charge-resume-charger", ["--charge-loop"], cw(PLUG_CHARGER + suspend(6, 5)), 17),
    # unplugged while switched off
    ("charge-resume-unplugged", ["--charge-loop"], cw(PLUG_CHARGER + jack(6, 0) + irq(6, 232) + suspend(6, 5)), 17),
    # started under Sony's service mode (camsh): jack 1 at 0, but the computer keeps the USB controller ticking; the
    # session's end puts jack 1 back without a VBUS count
    ("charge-service", ["--charge-loop"], cw(SERVICE_BUSY + jack(9, 1) + irq(10, 227, 300)), 13),
    ("charge-service-unplug", ["--charge-loop"], cw(SERVICE_BUSY + irq(9, 232)), 12),
    # as seen 2026-12-20 (second): started under the service mode, then switched off and on: the session ends, jack
    # 1 is 1 again after the switch-on without a VBUS count, the computer answers the UI's USB mode
    ("charge-service-resume", ["--charge-loop"], cw(SERVICE_BUSY + suspend(9, 5) + jack(14, 1) + irq(15, 227, 300)),
     20),
    # as seen 2026-12-20 (third): a computer, camsh's service mode starts (jack 1 to 0, no VBUS count) and ends (back
    # to 1), and the UI only starts USB mode 3 s later (through playback): the computer answers after the 2 s a probe
    # waits
    ("charge-service-end-slow", ["--charge-loop"], cw(PLUG_COMPUTER + jack(5, 0) + jack(9, 1) + irq(12, 227, 300)), 15),
    # the loop started under the service mode, and camsh idle (no controller interrupts): its end as above
    ("charge-service-end-unknown", ["--charge-loop"], cw(jack(6, 1) + irq(9, 227, 300)), 12),
    # a charger, and jack 1 to 0 and back without a VBUS count (UsbControl's own): still the charger, the UI hears
    # nothing of it
    ("charge-charger-same", ["--charge-loop"], cw(PLUG_CHARGER + jack(6, 0) + jack(8, 1)), 12),
    # a charger, switched off and on: jack 1 at 0 when the loop runs again, back a second later without a VBUS count:
    # still the charger
    ("charge-resume-charger-late", ["--charge-loop"], cw(PLUG_CHARGER + jack(6, 0) + suspend(6, 5) + jack(12, 1)), 17),
    # as measured 2026-12-20: the UI's USB gadget comes up 1 to 1.6 s after the "1" (line 227 gets its name), a
    # computer talks at once, a power bank never; here a slow UI (3 s), and a UI that starts no USB mode at all
    ("charge-computer-slow", ["--charge-loop"], cw("udc 0 0\n" + jack(2, 1) + irq(2, 232) + "udc 5 1\n"
                                                    + irq(5, 227, 300)), 10),
    ("charge-charger-gadget", ["--charge-loop"], cw("udc 0 0\n" + jack(2, 1) + irq(2, 232) + "udc 3 1\n"), 8),
    ("charge-no-gadget", ["--charge-loop"], cw("udc 0 0\n" + jack(2, 1) + irq(2, 232)), 15),
    # Darwin busy (the monitor's peek in flight) when the loop checks the charger setting: nothing sent, again 1 s later
    ("charge-darwin-busy", ["--charge-loop"], cw(PLUG_CHARGER + "darwinbusy 13\n"), 17),
    # Darwin's "battery empty" bit: cleared when the voltage is well over the limit (also when a peek gets another
    # one's answer), left when it isn't, when battery 2 is in use, and when it isn't set
    ("charge-empty", ["--charge-loop"], cw(PLUG_CHARGER + battery(0x278 | 1 << 16, 800)), 17),
    ("charge-empty-crossed", ["--charge-loop"], cw(PLUG_CHARGER + battery(0x278 | 1 << 16, 800) + "darwincross 1\n"), 17),
    ("charge-empty-low", ["--charge-loop"], cw(PLUG_CHARGER + battery(0x278 | 1 << 16, 767)), 17),
    ("charge-empty-battery2", ["--charge-loop"], cw(PLUG_CHARGER + battery(0x278 | 1 << 16, 800, 2)), 17),
    ("charge-not-empty", ["--charge-loop"], cw(PLUG_CHARGER + battery(0x278, 800)), 17),
]

def avthread(root):
    """the pid of av-cam's kernel thread liro-kliro_1 in the capture (the charge loop's sign of a switch-on)"""
    for p in os.listdir(rpath(root, "/proc")):
        try:
            if p.isdigit() and open(rpath(root, "/proc/%s/comm" % p)).read() == "liro-kliro_1\n":
                return int(p)
        except OSError:
            pass
    die("no liro-kliro_1 in the capture")


def lensblock(at, state, name=None, nums=()):
    """the manual lens block (avcam.c's BLOCK) changed at AT s: its state word, or all of it (name, six numbers)"""
    poke = lambda off, b: "poke %d 0 %x %s\n" % (at, 0x83f22c10 + off, b.hex())
    s = ""
    if name:
        b = struct.pack("<6I", *nums)
        s = poke(4, name.encode() + b"\0") + poke(0x48, b[:16]) + poke(0x58, b[16:])
    return s + poke(0, struct.pack("<I", state))
LENS_ON = lensblock(2, 1, "Test 135mm", (135, 1, 0, 10, 297, 100))
LENS_EMPTIED = lambda at: lensblock(at, 0, "----", (0, 1, 0, 1, 0, 1))        # as the camera does when it wakes up


# the cases that take long (all the pictures, 15-40 s each): started first when runs go side by side (-j)
LASTMODE = "/android/data/data/com.sony.scalar.dlsys.scalaralauncher/files/last_mode"
SLOW = {"font-half", "font-fontonly", "font-accentonly", "font-then-restore"}
CASES = [
    ("help", ["--help"], {}, 10),
    ("version", ["--version"], {}, 10),
    ("usage-error", ["--bogus"], {}, 10),
    ("lens-read", ["--lens-read", "7"], {}, 10),
    ("lens-write-on", ["--lens-write", "7", "1", "50", "1", "28", "10", "30", "10", "546573746c656e73203530"], {}, 10),
    ("lens-write-off", ["--lens-write", "7", "0"], {}, 10),
    ("lens-write-bad", ["--lens-write", "7", "1", "50"], {}, 10),
    ("exposure", ["--exposure-patcher"], {"/android/dev/a7hacks.ss": SS50}, 20),
    ("exposure-nofl", ["--exposure-patcher"], {}, 20),
    ("exposure-restore", ["--exposure-restore"], {}, 10),
    # the lens block emptied by the camera twice: put back; switched off by the app, then emptied: stays off
    ("exposure-emptied", ["--exposure-patcher"], {"/android/dev/a7hacks.ss": SS50, "shim": LENS_ON + LENS_EMPTIED(5) + LENS_EMPTIED(8)}, 12),
    ("exposure-lensoff", ["--exposure-patcher"], {"/android/dev/a7hacks.ss": SS50, "shim": LENS_ON + lensblock(5, 0) + LENS_EMPTIED(8)}, 12),
    ("label-find", ["--label-find"], {}, 30),
    ("label-find-all", ["--label-find", "--all"], {}, 30),
    ("label-patcher", ["--label-patcher"], {}, 120),
    ("font-default", ["--font-patcher"], {}, 120),
    ("font-fontonly", ["--font-patcher"], {"/android/dev/a7hacks.on": "font\n"}, 120),
    ("font-accentonly", ["--font-patcher"], {"/android/dev/a7hacks.on": "accentcolor=240\n"}, 300),
    ("font-none", ["--font-patcher"], {"/android/dev/a7hacks.on": "\n"}, 60),
    # a restart that found the UI font half ours: page 0x1f of it read from flash again between the two patchers
    # (range 14, 0x1ff74.., goes on into page 0x20): the second one puts it back to Sony's, then ours in
    ("font-half", [["--font-patcher"], ["--font-patcher"]], {"/android/dev/a7hacks.on": "font\n",
                   "shim": "droppage /usr/share/app/UniversOTS-SJ_wIcon.ltt 1f\n"}, 120),
    ("font-restore", ["--font-restore"], {}, 60),
    # Sony's launcher on screen when Android's font is in: it's only restarted once it's hidden
    ("font-launcher-open", ["--font-patcher"], {"/android/dev/a7hacks.on": "font\n", LASTMODE: "APP_LIST"}, 60),
    ("font-launcher-hides", ["--font-patcher"], {"/android/dev/a7hacks.on": "font\n", LASTMODE: "APP_LIST",
                                                 "shim": "launcherhides 40\n"}, 90),
    ("font-launcher-hidden", ["--font-patcher"], {"/android/dev/a7hacks.on": "font\n", LASTMODE: "BLACK"}, 60),
    # also the patcher with every switch on (its first step: files, memory and log compared as they are after it)
    ("font-then-restore", [["--font-patcher"], ["--font-restore"]], {"/android/dev/a7hacks.on": ALL, "/android/dev/a7hacks.ss": SS50,
                                                                    "/android/dev/a7hacks.pk": "913622\n"}, 300),
    ("android-font", ["--android-font"], {}, 30),
    # the shutdown screen (in the OSD loop): the cave in Sony's UI asks for the picture at 3 s (a switch-off), held
    # 2.5 s; the OSD buffers (snap) at the stop: during the hold (the picture over Sony's OSD), or after it
    ("shutdown-png", ["--osd-loop"], {"/android/dev/a7hacks.on": "osd shutdown=2.5\n", "shim": SDOFF,
                                      SDPIC: lambda: sdpicture("png")}, 4),
    ("shutdown-png-end", ["--osd-loop"], {"/android/dev/a7hacks.on": "osd shutdown=2.5\n", "shim": SDOFF,
                                          SDPIC: lambda: sdpicture("png")}, 9),
    ("shutdown-gif", ["--osd-loop"], {"/android/dev/a7hacks.on": "osd shutdown=2.5\n", "shim": SDOFF,
                                      SDPIC: lambda: sdpicture("gif")}, 5),
    ("shutdown-gif640", ["--osd-loop"], {"/android/dev/a7hacks.on": "shutdown=2.5\n", "shim": SDOFF,
                                         SDPIC: lambda: sdpicture("gif640")}, 4),
    # an Android app in front (oom_adj 0): stopped for the hold; not the one behind it, nor a system process
    ("shutdown-app", ["--osd-loop"], dict({"/android/dev/a7hacks.on": "shutdown=2.5\n", "shim": SDOFF,
                                           SDPIC: lambda: sdpicture("gif")}, **APPS), 12),
    ("shutdown-app-stop", ["--osd-loop"], dict({"/android/dev/a7hacks.on": "shutdown=2.5\n", "shim": SDOFF,
                                                SDPIC: lambda: sdpicture("gif")}, **APPS), 4),
    ("android-font-off", [["--android-font"], ["--android-font", "--off"]], {}, 30),
    ("pic-flash", ["--pic-flash"], {}, 120),
    ("fs-patcher", ["--fs-patcher"], {}, 60),
    ("fs-restore", ["--fs-restore"], {}, 10),
    ("set-clock", ["--set-clock"], {}, 10),
    ("glyph-cache", ["--glyph-cache"], {}, 30),
    ("glyph-cache-list", ["--glyph-cache", "--list"], {}, 30),
    ("pic-census", ["--pic-census"], {}, 60),
    ("pic-bench", ["--pic-bench", "200"], {}, 600),
    ("screenshot", ["--screenshot", "/android/dev/osd.png", "/android/dev/lv.png", "/android/dev/both.png"], {}, 30),
    ("osd-loop", ["--osd-loop"], {"/android/dev/a7hacks.on": "osd\n", "shim": "lvflip\n"}, 20),
    ("osd-loop-still", ["--osd-loop"], {"/android/dev/a7hacks.on": "osd\n"}, 20),
    ("osd-loop-toast", ["--osd-loop"], {"/android/dev/a7hacks.on": "osd\n", "shim": "lvflip\n",
                                        "/android/dev/a7hacks.tt": "1000000 1030000 WiFi: testnet [192.0.2.7]\n"}, 20),
    ("clock-test", ["--clock-test", "3"], {"/android/dev/a7hacks.on": "osd\n", "shim": "lvflip\n"}, 30),
    ("osd-probe", ["--osd-probe"], {}, 30),
    ("reg-read", ["--reg-read", "f3441200", "16"], {}, 10),
    ("reg-log", ["--reg-log", "/android/dev/r.txt", "f3441200", "10", "2"], {"shim": "lvflip\n"}, 10),
    ("mem-find", ["--mem-find", "53746561647953", "83541000", "c80000"], {}, 30),
    ("ui-find", ["--ui-find", "53746561647953"], {}, 30),
    ("memory-changes", ["--memory-changes", "83dc0000", "100000", "500"], {}, 30),
] + CHARGE


def die(msg):
    print("run.py: " + msg, file=sys.stderr)
    sys.exit(2)


def localprop(name):
    try:
        for line in open(os.path.join(REPO, "local.properties")):
            if line.startswith(name + "="):
                return line.split("=", 1)[1].strip()
    except OSError:
        pass
    return None


# ---- builds ----
# the cases that use the research binary (liba7research.so, research.c) since it has one; before, the helper
RESEARCH = {"label-find", "label-find-all", "android-font", "android-font-off", "pic-flash", "glyph-cache", "glyph-cache-list", "pic-census", "pic-bench",
            "screenshot", "clock-test", "osd-probe", "reg-read", "reg-log", "mem-find", "ui-find", "memory-changes"}


def build(src, out, work):
    """the test helper (out) and research binary (out + "-research") from a native/ folder; both one file before
    the research binary had its own main. With native/data, their data file too (out + "-data.so")"""
    if os.path.exists(out + "-data.so"):
        os.remove(out + "-data.so")
    helper = os.path.join(src, "helper")
    two = False
    if os.path.isdir(helper):                   # since the split: native/helper/*.c, each compiled on its own
        files = sorted(f for f in os.listdir(helper) if f.endswith(".c"))
        c = open(os.path.join(helper, "sys.c"), encoding="utf-8", errors="replace").read()
        two = "int main(" in open(os.path.join(helper, "research.c"), encoding="utf-8", errors="replace").read()
        src = helper
    else:                                       # before: one native/a7hacks.c
        files = ["a7hacks.c"]
        c = open(os.path.join(src, "a7hacks.c"), encoding="utf-8", errors="replace").read()
    if "A7TEST" not in c:
        die(src + ": no test hook (A7TEST): too old for these tests")
    defs = ["-DA7TEST", '-DA7_BUILT="test"']
    if "_start_c" in c:
        cc = localprop("a7hacks.clang") or "clang"
        cmd = [cc, "--target=arm-linux-gnueabi", "-march=armv7-a", "-mfpu=none", "-mfloat-abi=soft", "-static",
               "-nostdlib", "-ffreestanding", "-Os", "-fuse-ld=lld"] + defs + ["-o", out] + files
        env = None
    else:
        zig = localprop("a7hacks.zig") or os.environ.get("ZIG") or "zig"
        cmd = [zig, "cc", "-target", "arm-linux-musleabi", "-mcpu=cortex_a5-neon", "-Os", "-static", "-s"] + defs + \
              ["-o", out] + files
        env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=os.path.join(work, "zig-cache"),
                   ZIG_LOCAL_CACHE_DIR=os.path.join(work, "zig-cache"))
    if not two:
        r = subprocess.run(cmd, cwd=src, env=env, capture_output=True, text=True)
        if r.returncode:
            die("build failed in %s:\n%s" % (src, r.stderr[-3000:]))
        shutil.copyfile(out, out + "-research")
        return
    common = os.path.join(os.path.dirname(src), "common")     # since native/common: shared with the SSH service
    if os.path.isdir(common):
        files = files + sorted(os.path.join("..", "common", f) for f in os.listdir(common) if f.endswith(".c"))
    gc = ["-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections"]
    for o, left in ((out, ("research.c", "a7hwmonitor.c")), (out + "-research", ("a7hacks.c", "a7hwmonitor.c"))):
        k = cmd.index("-o")                     # (a7hwmonitor.c: the third binary's main, not tested here)
        r = subprocess.run(cmd[:k] + gc + ["-o", o] + [f for f in files if f not in left], cwd=src, env=env,
                           capture_output=True, text=True)
        if r.returncode:
            die("build failed in %s:\n%s" % (src, r.stderr[-3000:]))
    data = os.path.join(os.path.dirname(src), "data")         # since native/data: picpatch.h's and fontpatch.h's arrays
    if os.path.isdir(data):
        r = subprocess.run(cmd[:cmd.index("-target") + 2] + ["-nostdlib", "-static", "-s", "-Wl,-e,0", "-T", "data.ld",
                           "-o", out + "-data.so"] + sorted(f for f in os.listdir(data) if f.endswith(".c")),
                           cwd=data, env=env, capture_output=True, text=True)
        if r.returncode:
            die("build failed in %s:\n%s" % (data, r.stderr[-3000:]))


def source(commit, work, name):
    """native/ of a commit (or the working tree for None) in a folder"""
    if commit is None or commit == "-":
        return os.path.join(REPO, "native")
    d = os.path.join(work, "src-" + name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    a = subprocess.run(["git", "-C", REPO, "archive", commit, "native"], capture_output=True)
    if a.returncode:
        die("git archive %s: %s" % (commit, a.stderr.decode(errors="replace").strip()))
    subprocess.run(["tar", "-x", "-C", d], input=a.stdout, check=True)
    shutil.copyfile(os.path.join(HERE, "shim.c"), os.path.join(d, "native", "test", "shim.c"))   # (the tests' own)
    return os.path.join(d, "native")


# ---- the fake camera ----
FIRMWARE_FILES = [  # camera path, path under the firmware folder
    ("/usr/lib/libInfraFsys.so", "nflasha15_unpacked_unpacked/lib/libInfraFsys.so"),
    ("/usr/lib/libInfraFuFsys.so", "nflasha15_unpacked_unpacked/lib/libInfraFuFsys.so"),
    ("/usr/lib/libInfraNfc.so", "nflasha15_unpacked_unpacked/lib/libInfraNfc.so"),
    ("/usr/lib/libObj.so", "nflasha15_unpacked_unpacked/lib/libObj.so"),
    ("/usr/lib/libUsbControl.so", "nflasha15_unpacked_unpacked/lib/libUsbControl.so"),
    ("/usr/lib/viewUnified2.so", "nflasha15_unpacked_unpacked/lib/viewUnified2.so"),
    ("/usr/lib/viewUnified8.so", "nflasha15_unpacked_unpacked/lib/viewUnified8.so"),
    ("/lib/libc-2.11.2.so", "nflasha7_unpacked_unpacked/lib/libc-2.11.2.so"),
    ("/android/system/fonts/UniversOTS-SJ.ttf", "nflasha16_unpacked_unpacked/fonts/UniversOTS-SJ.ttf"),
    ("/android/system/fonts/Roboto-Bold.ttf", "nflasha16_unpacked_unpacked/fonts/Roboto-Bold.ttf"),
    ("/android/system/fonts/Sony_DI_Icons.ttf", "nflasha16_unpacked_unpacked/fonts/Sony_DI_Icons.ttf"),
]
APPDIR = "nflasha15_unpacked_unpacked/share/app"
POOL = 0xb0000000          # the files' own page-cache places in the fake /dev/mem (RAM, nothing captured there)
POOL_END = 0xbe000000
MEMSIZE = 0x100000000      # /dev/mem: the whole 32-bit physical address space (sparse)


def rpath(root, p):
    return os.path.join(root, p.lstrip("/"))


def wfile(root, p, data, mode=0o644):
    f = rpath(root, p)
    os.makedirs(os.path.dirname(f), exist_ok=True)
    with open(f, "wb") as o:
        o.write(data if isinstance(data, bytes) else data.encode())
    os.chmod(f, mode)


def unpack(capture, root):
    """the capture into the fake camera: /proc files and links, pagemaps, physical pages; the UI's pid"""
    mem = open(rpath(root, "/dev/mem"), "r+b")
    pagemaps = {}
    ui = None
    with open(capture, "rb") as f:
        if f.read(8) != b"A7CAP1\n\0":
            die(capture + ": not a capture (A7CAP1)")
        while True:
            t, = struct.unpack("<I", f.read(4))
            if t == 1:
                pa, = struct.unpack("<I", f.read(4))
                mem.seek(pa)
                mem.write(f.read(4096))
            elif t == 2:
                f.read(4)                       # a zero page: the sparse file has zeros already
            elif t == 3:
                pid, vpn, n = struct.unpack("<III", f.read(12))
                e = f.read(n * 8)
                if pid not in pagemaps:
                    pagemaps[pid] = open(rpath(root, "/proc/%d/pagemap" % pid), "wb")
                    ui = pid
                pagemaps[pid].seek(vpn * 8)
                pagemaps[pid].write(e)
            elif t in (4, 5):
                ln, = struct.unpack("<I", f.read(4))
                name = f.read(ln).decode()
                ln, = struct.unpack("<I", f.read(4))
                data = f.read(ln)
                if t == 4:
                    wfile(root, name, data)
                else:
                    os.makedirs(os.path.dirname(rpath(root, name)), exist_ok=True)
                    os.symlink(data.decode(), rpath(root, name))
            elif t == 6:
                break
            else:
                die(capture + ": unknown record %d" % t)
    for p in pagemaps.values():
        p.truncate(1 << 23)                     # 4 GB of 4 KB pages, 8 bytes each
        p.close()
    mem.close()
    return ui


def uipages(root, ui, files):
    """(camera path, page) -> physical address of the file pages the UI has mapped"""
    pages = {}
    pm = open(rpath(root, "/proc/%d/pagemap" % ui), "rb")
    for line in open(rpath(root, "/proc/%d/maps" % ui)):
        w = line.split()
        if len(w) < 6 or w[5] not in files:
            continue
        lo, hi = (int(x, 16) for x in w[0].split("-"))
        off = int(w[2], 16)
        pm.seek((lo >> 12) * 8)
        e = pm.read(((hi - lo) >> 12) * 8)
        for i in range(len(e) // 8):
            v, = struct.unpack_from("<Q", e, i * 8)
            if v >> 63 and (v >> 61) & 1:
                pfn = v & ((1 << 55) - 1)
                pg = (off >> 12) + i
                if pg * 4096 < files[w[5]]:
                    pages.setdefault((w[5], pg), pfn << 12)
    return pages


def master(args, work):
    """the fake camera before any run, made once per capture and firmware"""
    key = hashlib.sha256(("%s %d %s %s" % (os.path.abspath(args.capture), os.path.getmtime(args.capture),
                                           os.path.abspath(args.firmware), FIRMWARE_FILES)).encode()).hexdigest()[:12]
    root = os.path.join(work, "master-" + key)
    if os.path.exists(os.path.join(root, "test", "shim.conf")):
        return root
    print("making the fake camera (once per capture) in " + root)
    shutil.rmtree(root, ignore_errors=True)
    for d in ["dev", "proc", "test", "android/dev", "android/mnt/wv_cache", "usr/bin", "usr/lib64",
              "usr/share/app", "tmp"]:
        os.makedirs(rpath(root, "/" + d), exist_ok=True)
    os.symlink("usr/lib64", rpath(root, "/lib64"))
    with open(rpath(root, "/dev/mem"), "wb") as m:
        m.truncate(MEMSIZE)
    os.link(rpath(root, "/dev/mem"), rpath(root, "/dev/stream"))
    wfile(root, "/usr/bin/qemu-arm", b"")          # mount points for the host's qemu
    ui = unpack(args.capture, root)
    if ui is None:
        die(args.capture + ": no UI pagemap in the capture")
    # the firmware's files, each with its own place in /dev/mem holding it (its page cache)
    files = []
    for cam, fw in FIRMWARE_FILES:
        files.append((cam, os.path.join(args.firmware, fw)))
    appdir = os.path.join(args.firmware, APPDIR)
    for n in sorted(os.listdir(appdir)):
        if os.path.isfile(os.path.join(appdir, n)):
            files.append(("/usr/share/app/" + n, os.path.join(appdir, n)))
    sizes = {}
    conf = []
    base = POOL
    with open(rpath(root, "/dev/mem"), "r+b") as mem:
        for cam, src in files:
            if not os.path.isfile(src):
                die("firmware file missing: " + src)
            dst = rpath(root, cam)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(src, dst)
            data = open(src, "rb").read()
            sizes[cam] = len(data)
            if base + len(data) > POOL_END:
                die("the firmware files don't fit in the pool")
            mem.seek(base)
            mem.write(data)
            conf.append("file %s %x %x" % (cam, base, len(data)))
            base += (len(data) + 4095) & ~4095
    order = {cam: i for i, (cam, _) in enumerate(files)}
    for line in open(rpath(root, "/proc/%d/maps" % ui)):       # the OSD buffers: a snapshot at the stop time
        w = line.split()
        lo, hi = (int(x, 16) for x in w[0].split("-"))
        if len(w) >= 6 and w[5] == "/dev/stream" and hi - lo == 640 * 480 * 2:
            conf.append("snap %x %x" % (int(w[2], 16), hi - lo))
    conf.extend(blockdevs(root, args.firmware, [cam for cam, _ in files]))
    for (cam, pg), pa in sorted(uipages(root, ui, sizes).items(), key=lambda x: (order[x[0][0]], x[0][1])):
        conf.append("page %s %x %x" % (cam, pg, pa))
    wfile(root, "/test/shim.conf", "\n".join(conf) + "\n")
    return root


def blockdevs(root, firmware, cams):
    """The file systems' block devices, as on the camera: each mounted partition's ext2 image (the firmware's
    nflashaN_unpacked) at its device path from /proc/mounts, and the blocks of each of our files in it (debugfs
    stat), for the shim's FIBMAP: /test/fibmap holds them (u32 each), conf lines "fibmap PATH BLOCKSIZE INDEX COUNT"."""
    mounts = []
    for line in open(rpath(root, "/proc/mounts")):
        w = line.split()
        m = re.match(r"/dev/d(nflasha\d+)$", w[0]) if len(w) > 2 else None
        if m and w[2] == "ext2" and os.path.isfile(os.path.join(firmware, m.group(1) + "_unpacked")):
            mounts.append((w[1], w[0], os.path.join(firmware, m.group(1) + "_unpacked")))
    mounts.sort(key=lambda x: -len(x[1]))
    conf, table = [], []
    for mnt, dev, img in sorted(mounts, key=lambda x: -len(x[0])):
        pre = mnt.rstrip("/") + "/"
        mine = [c for c in cams if c.startswith(pre) and not any(c.startswith(o.rstrip("/") + "/") and len(o) > len(mnt)
                                                                  for o, _, _ in mounts)]
        if not mine:
            continue
        subprocess.run(["cp", "--reflink=auto", img, rpath(root, dev)], check=True)
        bs = int(re.search(r"Block size:\s+(\d+)", subprocess.run(["debugfs", "-R", "stats", img], capture_output=True,
                                                                     text=True).stdout).group(1))
        cmds = "".join("stat %s\n" % c[len(pre) - 1:] for c in mine)
        out = subprocess.run(["debugfs", "-f", "-", img], input=cmds, capture_output=True, text=True).stdout
        parts = re.split(r"^debugfs: stat ", out, flags=re.M)[1:]
        for cam, part in zip(mine, parts):
            if not part.startswith(cam[len(pre) - 1:]):
                die("debugfs: stat %s answered for something else" % cam)
            m = re.search(r"\nBLOCKS:\n(.*?)\nTOTAL:", part, re.S)
            blocks = {}
            for lo, hi, plo, phi in re.findall(r"\((\d+)(?:-(\d+))?\):(\d+)(?:-(\d+))?", m.group(1) if m else ""):
                lo, plo = int(lo), int(plo)
                for k in range((int(hi) if hi else lo) - lo + 1):
                    blocks[lo + k] = plo + k
            n = max(blocks) + 1 if blocks else 0
            conf.append("fibmap %s %x %x %x" % (cam, bs, len(table), n))
            table.extend(blocks.get(k, 0) for k in range(n))
    wfile(root, "/test/fibmap", struct.pack("<%dI" % len(table), *table))
    return conf


# ---- a run ----
def run(root, work, helper, case, keep):
    name, argv, files, stop = case
    d = os.path.join(work, "runs", name + "-" + os.path.basename(helper))
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.dirname(d), exist_ok=True)
    subprocess.run(["cp", "-a", "--reflink=always", root, d], check=True)
    for p, data in files.items():
        if p != "shim":
            wfile(d, p, data() if callable(data) else data)
    conf = open(rpath(d, "/test/shim.conf")).read()
    if "{ui}" in files.get("shim", ""):                     # the camera UI's pid and the shutdown screen's words
        pid, va = uidata(root)
        files = dict(files, shim=files["shim"].replace("{ui}", "%d %x" % (pid, va)))
    if "{uipid}" in files.get("shim", ""):                  # the camera UI's pid
        files = dict(files, shim=files["shim"].replace("{uipid}", "%d" % uidata(root)[0]))
    if "{kliro" in files.get("shim", ""):                   # av-cam's thread liro-kliro_1, and new pids for it
        kl = avthread(root)
        sh = files["shim"]
        for k in range(1, 4):
            sh = sh.replace("{kliro%d}" % k, "%d" % (kl + 1000 * k))
        files = dict(files, shim=sh.replace("{kliro}", "%d" % kl))
    wfile(d, "/test/shim.conf", "stop %d\n" % stop + files.get("shim", "") + conf)
    shutil.copyfile(helper, rpath(d, "/test/a7"))
    os.chmod(rpath(d, "/test/a7"), 0o755)
    data = helper[:-len("-research")] if helper.endswith("-research") else helper
    if os.path.exists(data + "-data.so"):                      # next to it, as in the app's library folder
        shutil.copyfile(data + "-data.so", rpath(d, "/test/liba7data.so"))
    script = ('set -e; echo 9999 > /proc/sys/kernel/ns_last_pid; '
              'mount --rbind /usr/lib64 "$R/usr/lib64"; mount --bind /usr/bin/qemu-arm "$R/usr/bin/qemu-arm"; '
              'set +e; chroot "$R" /test/a7 "$@"; echo $? >> "$R/test/status"')
    out, err = b"", b""
    steps = []          # what the files and memory looked like after each step but the last
    for k, step in enumerate(argv if isinstance(argv[0], list) else [argv]):   # several: one after the other
        if k:
            steps.append((filechanges(root, d), memchanges(rpath(root, "/dev/mem"), rpath(d, "/dev/mem"))))
            out += b"---- next step: " + " ".join(step).encode() + b"\n"
        try:
            r = subprocess.run(["unshare", "-rmpf", "--mount-proc", "sh", "-c", script, "sh"] + step,
                               env=dict(os.environ, R=d), capture_output=True, timeout=1800)
            out, err = out + r.stdout, err + r.stderr
        except subprocess.TimeoutExpired as e:
            out, err = out + (e.stdout or b""), err + (e.stderr or b"") + b"\n(run.py: no end within 30 minutes)"
    res = {"stdout": out.decode(errors="replace"), "stderr": err.decode(errors="replace"), "steps": steps}
    if keep:
        wfile(d, "/test/stdout", out)
        wfile(d, "/test/stderr", err)
    try:
        res["status"] = " ".join(open(rpath(d, "/test/status")).read().split())
    except OSError:
        res["status"] = "none"
    try:
        res["log"] = open(rpath(d, "/test/log"), errors="replace").read()
    except OSError:
        res["log"] = ""
    res["files"] = filechanges(root, d)
    res["pages"] = memchanges(rpath(root, "/dev/mem"), rpath(d, "/dev/mem"))
    if not keep:
        shutil.rmtree(d, ignore_errors=True)
    return res


SKIP = {"/dev/mem", "/dev/stream", "/dev/dnflasha7", "/dev/dnflasha15", "/dev/dnflasha16", "/test/fibmap", "/test/log", "/test/selfpm", "/test/null", "/test/status", "/test/shim.conf",
        "/test/a7", "/test/liba7data.so", "/test/udate", "/test/stdout", "/test/stderr", "/test/interrupts"}


def filechanges(a, b):
    """files the run made or changed (the inputs we wrote count too: they are the same for both builds)"""
    ch = {}
    for dp, dn, fn in os.walk(b):
        for n in fn:
            p = os.path.join(dp, n)
            cam = "/" + os.path.relpath(p, b)
            if cam in SKIP or os.path.islink(p):
                continue
            q = os.path.join(a, os.path.relpath(p, b))
            data = open(p, "rb").read()
            if os.path.isfile(q) and open(q, "rb").read() == data:
                continue
            ch[cam] = data if len(data) <= 4096 else "%d bytes, sha256 %s" % (len(data), hashlib.sha256(data).hexdigest())
    return ch


def memchanges(a, b):
    """physical pages that differ from the fake camera's start: {address: sha256}"""
    ch = {}
    fa, fb = open(a, "rb"), open(b, "rb")
    fd = os.open(b, os.O_RDONLY)                # its own offset for SEEK_DATA: fb's buffer must not see it move
    pos = 0
    while True:
        try:
            s = os.lseek(fd, pos, os.SEEK_DATA)
        except OSError:
            break
        e = os.lseek(fd, s, os.SEEK_HOLE)
        s &= ~4095
        while s < e:
            n = min(e - s, 1 << 20)
            fa.seek(s); fb.seek(s)
            x, y = fa.read(n), fb.read(n)
            if x != y:
                for i in range(0, n, 4096):
                    if x[i:i + 4096] != y[i:i + 4096]:
                        ch[s + i] = hashlib.sha256(y[i:i + 4096]).hexdigest()[:16]
            s += n
        pos = e
    os.close(fd)
    return ch


def where(pa, conf):
    for base, size, cam in conf:
        if base <= pa < base + size:
            return "%s+%x" % (cam, pa - base)
    return "%08x" % pa


def compare(name, a, b, conf, show):
    diffs = []
    for k in ("status", "stdout", "stderr", "log"):
        if a[k] != b[k]:
            al, bl = a[k].splitlines(), b[k].splitlines()
            i = 0
            while i < min(len(al), len(bl)) and al[i] == bl[i]:
                i += 1
            diffs.append("%s differs from line %d:\n    ref: %s\n    new: %s" % (
                k, i + 1, (al[i] if i < len(al) else "(end)")[:300], (bl[i] if i < len(bl) else "(end)")[:300]))
    states = list(zip(a["steps"], b["steps"])) + [((a["files"], a["pages"]), (b["files"], b["pages"]))]
    for k, ((af, ap), (bf, bp)) in enumerate(states):
        after = " after step %d" % (k + 1) if len(states) > 1 else ""
        for p in sorted(set(af) | set(bf)):
            if af.get(p) != bf.get(p):
                diffs.append("file %s%s: ref %r, new %r" % (p, after, str(af.get(p))[:200], str(bf.get(p))[:200]))
        bad = [x for x in sorted(set(ap) | set(bp)) if ap.get(x) != bp.get(x)]
        if bad:
            diffs.append("%d memory pages differ%s, the first: %s" % (len(bad), after, ", ".join(where(x, conf) for x in bad[:8])))
    print("%-18s %s" % (name, "same" if not diffs else "DIFFERENT"))
    if show or diffs:
        print("    status %s, stdout %d lines, log %d lines, %d files, %d pages changed" % (
            b["status"], len(b["stdout"].splitlines()), len(b["log"].splitlines()), len(b["files"]), len(b["pages"])))
        if show:
            for line in b["stdout"].splitlines()[:6]:
                print("    | " + line[:150])
    for d in diffs:
        print("    " + d)
    return not diffs


def main():
    sys.stdout.reconfigure(line_buffering=True)
    if any(a in ("-h", "--help") for a in sys.argv[1:]):
        print(HELP)
        return 0
    ap = argparse.ArgumentParser(add_help=False)
    ap.add_argument("--ref", default="HEAD")
    ap.add_argument("--new")
    ap.add_argument("--case", nargs="+")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--show", action="store_true")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1)
    caps = sorted(f for f in os.listdir(os.path.join(PROJECT, "testdata")) if f.startswith("capture-")) \
        if os.path.isdir(os.path.join(PROJECT, "testdata")) else []
    ap.add_argument("--capture", default=os.path.join(PROJECT, "testdata", caps[-1]) if caps else None)
    ap.add_argument("--firmware", default=os.path.join(PROJECT, "firmware", "nflasha"))
    args = ap.parse_args()
    if args.list:
        for name, argv, files, stop in CASES:
            steps = " ; ".join(" ".join(a) for a in (argv if isinstance(argv[0], list) else [argv]))
            print("%-18s %s%s (stop after %d s)" % (name, steps, "".join(
                "\n%20s%s: %r" % ("", p, d) for p, d in files.items()), stop))
        return 0
    if not args.capture or not os.path.isfile(args.capture):
        die("no capture (--capture; made with native/test/capture.c on the camera)")
    cases = [c for c in CASES if not args.case or c[0] in args.case]
    if args.case and len(cases) != len(args.case):
        die("unknown case: " + " ".join(set(args.case) - {c[0] for c in CASES}))
    work = os.path.join(REPO, "build", "test")
    os.makedirs(work, exist_ok=True)
    root = master(args, work)
    conf = []
    for line in open(rpath(root, "/test/shim.conf")):
        w = line.split()
        if w[0] == "file":
            conf.append((int(w[2], 16), (int(w[3], 16) + 4095) & ~4095, w[1]))
    ref, new = os.path.join(work, "a7-ref"), os.path.join(work, "a7-new")
    build(source(args.ref, work, "ref"), ref, work)
    build(source(args.new, work, "new"), new, work)
    print("ref: %s, new: %s; %d cases" % (args.ref, args.new or "the working tree", len(cases)))
    ok = True
    with concurrent.futures.ThreadPoolExecutor(max(1, args.jobs)) as pool:   # the runs are processes: threads will do
        # the slowest first, so the last ones to finish are short
        order = sorted(cases, key=lambda c: c[0] not in SLOW)
        runs = {}
        for c in order:
            x = "-research" if c[0] in RESEARCH else ""
            runs[c[0]] = [pool.submit(run, root, work, h + x, c, args.keep) for h in (ref, new)]
        for c in cases:
            a, b = (f.result() for f in runs[c[0]])
            ok &= compare(c[0], a, b, conf, args.show)
    print("all the same" if ok else "SOME CASES DIFFER")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
