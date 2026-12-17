/* fs.c: the file system patcher (--fs-patcher, --fs-restore): SD card names in any case, long file names, the
 * files' offset from UTC. */
#include "a7hacks.h"

/* the offset word for the files' times (codepatch.c, tzw): the camera's minutes east of UTC from udate, when it
 * knows them (its time is set), else none (Sony's "not valid" stays) */
static void tzupdate(void) {
    long t; int off;
    tzon = udread(&t, &off) == 1;
    if (!tzon) return;
    tzw[0] = 1; tzw[1] = 0; tzw[2] = (u8)off; tzw[3] = (u8)((u32)off >> 8);
    u32 secs = (u32)(off * 60);
    fuw[0] = (u8)secs; fuw[1] = (u8)(secs >> 8); fuw[2] = (u8)(secs >> 16); fuw[3] = (u8)(secs >> 24);
}
/* File names on the SD card in any case. FuFsys (libInfraFuFsys.so, the card's FUSE layer inside im.elf) answers a
 * lookup (getattr) from a list of the directory's names, read with Fsys_FindFirst/FindNext as they are on the
 * card, which it compares with the name asked for, upper-cased on the way (g_fufsysCharConv), using strcmp: so
 * lower.txt, as a PC writes it, is listed but "not there" (LOWER.TXT != lower.txt), while the file system
 * underneath (PrFILE2) would find it. Ours: FuFsys's import slot for strcmp (its R_ARM_JUMP_SLOT at 0xf5ec, in
 * its writable data, so a word of im.elf's own memory) points to libc's strcasecmp instead: every name compare in
 * FuFsys ignores case, as FAT and exFAT themselves do (all ten of its strcmp calls only test for 0). New files still
 * get upper-case names (Fsys upper-cases them). Only if both files are the ones we know (sizes, page hashes: the
 * relocation and data pages of FuFsys, libc's strcmp and strcasecmp pages) and the slot holds strcmp's address
 * (or ours). on: ours, off: Sony's. Returns 1 / 0 when in, <0 if it can't (status token l: ours is in). */
#define FU_SLOT_STRCMP 0xf5ecu          /* FuFsys vaddr of the slot */
#define LIBC_STRCMP 0x5c1d5u            /* libc-2.11.2.so, Thumb */
#define LIBC_STRCASECMP 0x5e269u
/* the first n bytes of page PAGE of file PATH (SIZE bytes) hash to HASH (n: 4096, or less where ours may follow) */
static int filepage(const char *path, u32 size, u32 page, u32 n, u32 hash) {
    int h = sc(SYS_OPEN, (long)path, 0, 0, 0, 0);
    if (h < 0) return 0;
    unsigned long long end = 0;
    int ok = sc(SYS_LLSEEK, h, 0, 0, (long)&end, 2) >= 0 && end == size;
    long a = ok ? sc6(SYS_MMAP2, 0, 4096, 1 /* PROT_READ */, 1 /* MAP_SHARED */, h, (long)(page >> 12)) : -1;
    sc(SYS_CLOSE, h, 0, 0, 0, 0);
    if (!ok || (unsigned long)a >= (unsigned long)-4095L) return 0;
    ok = fnv((const u8 *)a, n) == hash;
    sc(SYS_MUNMAP, a, 4096, 0, 0, 0);
    return ok;
}
static int fucase(int on) {
    static int known = -1;              /* the files are on the camera's read-only root: checked once */
    fuin = 0;
    if (known < 0) known = filepage("/usr/lib/libInfraFuFsys.so", 32044u, 0x3000u, 0x0e80u, 0xe73430a3u)  /* up to the long names' words */
                        && filepage("/usr/lib/libInfraFuFsys.so", 32044u, 0x7000u, 0x0d2cu, 0xcc679267u)  /* up to the end of the file */
                        && filepage("/lib/libc-2.11.2.so", 976084u, 0x5c000u, 4096u, 0x9e9a051eu)
                        && filepage("/lib/libc-2.11.2.so", 976084u, 0x5e000u, 4096u, 0x2835875eu);
    if (!known) return -2;
    findprocs(0);
    if (!npids) return -1;
    int pid = pids[0];
    if (readmaps(pid) < 0 || !futext || !libctext) return -1;
    u32 va = futext + FU_SLOT_STRCMP, sony = libctext + LIBC_STRCMP, ours = libctext + LIBC_STRCASECMP, cur = 0;
    if (vrw(pid, va, (u8 *)&cur, 4, 0) != 1) return -3;
    u32 want = on ? ours : sony;
    if (cur != want) {
        if (cur != sony && cur != ours) return -4;          /* not what we know: leave it */
        hold(1);
        int r = vrw(pid, va, (u8 *)&want, 4, 1);            /* one aligned word */
        hold(0);
        if (r != 1) return -3;
    }
    fuin = on;
    return on;
}
/* ---- the file system patches (--fs-patcher, --fs-restore) ----
 * The camera's SD card layer, inside im.elf, on its own and before the app reads A7HACKS.INI (so that a7hacks.ini,
 * as a PC may save it, is found from the start; and not tied to the font options):
 *  - file names in any case (fucase: FuFsys's strcmp slot -> strcasecmp);
 *  - files' times on an exFAT card with the camera's offset from UTC (codepatch.c, kinds TZC and TZL, the offset word
 *    from udate: time zone plus summer time, so a summer time switch is followed within ~10 s), and FuFsys
 *    turning the card's local times into Linux's UTC and back with that same offset (kinds FUC, FUL; any card);
 *  - long file names (codepatch.c, kind LFN: both 8.3 path parsers, bounded, and FuFsys's lookup).
 * Light, at normal priority for its first pass (everything else at start-up waits for it), then every 10 s at
 * nice 19: the offset, and that both are still in (once a second until both are). Status (after each pass, to
 * /android/dev/a7hacks.fs): on [l | lerrN] [z+M | z-M | znone | zerrN] [n | nerrN] (l: names in any case; z: the
 * files' offset in minutes east of UTC; n: long names; znone: the camera's clock isn't set, so Sony's "offset unknown" stays; N: why
 * not: 1 the UI process not found, 2 a file isn't the one we know, 3 memory, 4 the place holds something else) | off [partly] | error ...; --fs-restore puts Sony's back. A stop (SIGTERM) is held off while it
 * writes. */
static void fsstatus(const char *s) { statusto(FSSTATUS, FSSTATUS ".t", s); }
static int fsreport(char *st, int t, int c) {
    int k = scat(st, 0, "on");
    if (c >= 0 && fuin) k = scat(st, k, " l");
    else { k = scat(st, k, " lerr"); k = scatn(st, k, (u32)(c < 0 ? -c : 1)); }
    if (tzinon) { k = scat(st, k, tzin < 0 ? " z-" : " z+"); k = scatn(st, k, (u32)(tzin < 0 ? -tzin : tzin)); }
    else if (!tzon) k = scat(st, k, " znone");
    else { k = scat(st, k, " zerr"); k = scatn(st, k, (u32)(t < 0 ? -t : 1)); }
    if (lfnin) k = scat(st, k, " n");
    else { k = scat(st, k, " nerr"); k = scatn(st, k, (u32)(t < 0 ? -t : 1)); }
    return fuin && (tzinon || !tzon) && lfnin;
}
int fspatch(int on) {
    swread();
    if (!(sw & SW_FS)) on = 0;                     /* switched off: the camera's own back, and done */
    mypid = sc(SYS_GETPID, 0, 0, 0, 0, 0);
    memfd = sc(SYS_OPEN, (long)"/dev/mem", 2, 0, 0, 0);
    if (memfd < 0) { fsstatus("error open /dev/mem"); out("error open /dev/mem"); return 2; }
    h24fsgrp = 1;                                  /* clock24: only the file system's places */
    if (!on) {
        tzon = 0;
        int t = clock24(0), c = fucase(0);
        const char *e = t < 0 || c < 0 ? "off partly" : "off";
        fsstatus(e); out(e); return t < 0 || c < 0 ? 2 : 0;
    }
    char last[80]; last[0] = 0;
    for (u32 pass = 0; ; pass++) {
        tzupdate();
        int t = clock24(1), c = fucase(1);
        char st[80];
        int all = fsreport(st, t, c);
        int changed = 0;
        for (int i = 0; ; i++) { if (st[i] != last[i]) { changed = 1; break; } if (!st[i]) break; }
        if (changed) { fsstatus(st); for (int i = 0; i < 80; i++) { last[i] = st[i]; if (!st[i]) break; } }
        if (pass == 0) sc(SYS_NICE, 19, 0, 0, 0, 0);   /* first pass done: the camera comes first again */
        long ts[2] = {all || pass >= 60 ? 10 : 1, 0};
        sc(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
    }
}
