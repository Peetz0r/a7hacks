/* a7hacks.h: what the helper's files share (see a7hacks.c for the whole). Each part is the file it comes from:
 * its constants and types, then its functions and variables that other files use; everything else stays in its
 * file (static). */
#ifndef A7HACKS_H
#define A7HACKS_H

typedef unsigned int u32;
typedef unsigned char u8;
typedef unsigned short u16;
#include "../common/udate.h"     /* the camera's clock, parsed: shared with the SSH service */

/* ---- util.c ---- */
int same(const void *a, const void *b, int n);
int eq(const char *a, const char *b);
u32 fnv(const void *p, u32 n);
u32 rd32(const u8 *p);
void wr32(u8 *p, u32 v);
int dec(const char *s, u32 *v);
int hexv(char c);
const char *dstr(u32 v, char *b);
const char *xstr(u32 v, char *b);

/* ---- sys.c ---- */
#define STATUS "/android/dev/a7hacks.st"
#define EXSTATUS "/android/dev/a7hacks.ex"
#define UISTATUS "/android/dev/a7hacks.ui"
#define ODSTATUS "/android/dev/a7hacks.od"
#define TTFILE "/android/dev/a7hacks.tt"
#define FTSTATUS "/android/dev/a7hacks.ft"
#define FSSTATUS "/android/dev/a7hacks.fs"
#define CWSTATUS "/android/dev/a7hacks.cw"
#define FONTFILE "/usr/share/app/UniversOTS-SJ_wIcon.ltt"
#define ICONFILE "/usr/share/app/Sony_DI_Icons.ttf"
#define AFONTFILE "/android/system/fonts/UniversOTS-SJ.ttf"
#define ABOLDFILE "/android/system/fonts/Roboto-Bold.ttf"
#define AICONFILE "/android/system/fonts/Sony_DI_Icons.ttf"
#define AFONTMNT "/android/system"
#define PICDIR "/usr/share/app/"
#define DROPCACHES "/proc/sys/vm/drop_caches"
#define SSFILE "/android/dev/a7hacks.ss"
#define PKFILE "/android/dev/a7hacks.pk"
#define CKSTATUS "/android/dev/a7hacks.ck"
#define SWFILE "/android/dev/a7hacks.on"
#define PWFILE "/android/dev/a7hacks.pw"
#define UDATE "/proc/udm/udate"
#define ALARMDEV "/dev/alarm"
#define RAM_LO 0x80000000u     /* physical RAM: 1 GB from 0x80000000 */
#define RAM_SIZE 0x40000000u
#define SYS_EXIT 1
#define SYS_READ 3
#define SYS_WRITE 4
#define SYS_OPEN 5
#define SYS_CLOSE 6
#define SYS_GETPID 20
#define SYS_KILL 37
#define SYS_RENAME 38
#define SYS_LLSEEK 140
#define SYS_NANOSLEEP 162
#define SYS_GETDENTS64 217
#define SYS_READLINK 85
#define SYS_MLOCK 150
#define SYS_MUNMAP 91
#define SYS_MMAP2 192
#define SYS_NICE 34
#define SYS_RT_SIGPENDING 176
#define SYS_IOCTL 54
#define SYS_GETTIMEOFDAY 78
#define SYS_CLOCK_GETTIME 263
#define SYS_SETTIMEOFDAY 79
long sc(long n, long a, long b, long c, long d, long e);
long sc6(long n, long a, long b, long c, long d, long e, long f);
extern char msg[2048];
extern int mlen;
void out(const char *s);
void outb(const u8 *s, int n);
void outn(u32 v);
void statusto(const char *path, const char *tmp, const char *s);
void outx(u32 v);
void hold(int on);
void say(const char *s);
void sayn(u32 v);
void sayx(u32 v);
u32 usnow(void);
u32 msclock(int id);
u32 secs(void);
extern int mypid;                 /* our own pid (set by the modes that write through /proc/PID/pagemap) */

/* ---- mem.c ---- */
/* physical memory: /dev/mem, opened read-write by the modes that need it */
extern int memfd;
int pread_(u32 a, u8 *buf, int n);
int pwrite_(u32 a, const u8 *buf, int n);
/* other processes' memory, through /proc/PID/pagemap */
void procpath(char *b, int pid, const char *name);
int pm_open(int pid);
u32 pm_phys(const u8 *e, u32 va);
int v2p(int pid, u32 va, u32 *pa);
int vrw(int pid, u32 va, u8 *b, int n, int wr);
/* one line of /proc/PID/maps: start, end, offset, permissions, the path (n characters, not 0-terminated) */
struct mapline { u32 s, e, off; char r, w, x; const char *path; int n; };
int eachmap(int pid, void (*line)(const struct mapline *));
int starts(const char *p, int n, const char *s);
/* readmaps: the mappings of one process worth looking through (mstart..mend), the UI's mark (isui), and with
 * heaponly only its own data (heapmap: the [heap]), with wantstream its /dev/stream mappings too */
#define MAXRNG 4000
#define MAXSTREAM 64
int readmaps(int pid);
extern u32 mstart[MAXRNG], mend[MAXRNG];
extern int nmaps, isui, heaponly, heapmap, wantstream;
extern u32 streampa[MAXSTREAM], streamlen[MAXSTREAM];
extern int nstreams;
extern u32 futext, libctext;   /* FuFsys's and libc's code, in the last process read (fs.c) */
/* the page being searched (with up to LREC-1 bytes of its neighbours on each side), pagemap entries for it, and
 * how many pages the last search looked at */
extern u8 spage[32 + 4096 + 32];
extern u8 pmbuf[8 * 512];
extern u32 scanned;
/* the processes to look in (findprocs): the camera UI (the one running libObj.so), or with all every process but us */
#define MAXP 512
#define MAXPIDS 1024
extern int pids[MAXP];
extern int npids;
void findprocs(int all);
int numdir(const char *dir, int *num, int max);
#define AVTHREAD "liro-kliro_1"   /* one of av-cam's kernel threads: made anew at every switch-on (see isav) */
int isav(int pid);
int avfind(void);
int mountdev(const char *mnt);

/* ---- data.c ---- */
/* the data file (liba7data.so: picpatch.h's and fontpatch.h's arrays), mapped by main at the start */
extern int havedata;
int dataopen(void);

/* ---- switches.c ---- */
#define SW_FONT 1u
#define SW_ACCENT 2u
#define SW_TIME24 4u
#define SW_LENS 8u
#define SW_DISP 16u
#define SW_PEAKING 32u
#define SW_FS 64u
#define SW_NFC 128u
#define SW_OSD 256u
#define SW_SHUTDOWN 512u
#define SW_CHARGE 1024u
#define NFCW 272
extern u32 sw;
extern int swhue;
extern u32 swms;
extern u32 swcharger, swcomputer;
extern u8 nfcw[NFCW];
void swread(void);

/* ---- avcam.c ---- */
/* exposure focal length (mode D) */
#define MOUNT 0x83f110a8u      /* lens mount type: 0 = no electronic lens (FE 50: 4) */
int checksigs(void);
u32 steadyshot(void);
int exposure(int keep);
int lens(int argc, char **argv, char m);

/* ---- labels.c ---- */
int scat(char *b, int k, const char *s);
int scatn(char *b, int k, u32 v);
int label(void);
int labshow(int all);

/* ---- uicache.c ---- */
#define FS_HASH 1021
#define SRV_BUCKETS 0x1c
#define SRV_HEAP 0x1010
#define SRV_USED 0x1014
#define SRV_SIZE 0x1064
#define CE_SIZE 0x34
#define CE_TYPE 4
#define CE_FLAGS 8
#define CE_DATA 12
#define CE_NEXT 0x2c
#define MAXSRV 4
#define TC_USED 0x48
#define TC_SIZE 0x58
#define MAXCAND 64
int inrng(u32 a);
void findservers(int pid);
int walkcache(int pid, u32 s, int mark, u32 *cnt, u32 *stale, u32 *marked);
int flushcache(void);
extern int nold;
extern u32 tctaken;
void findlabels(int pid);
int tcwalk(int pid, int fresh, u32 *txt, u32 *taken);
int labelflush(int fresh);
/* for research.c's tools */
extern u32 srv[MAXSRV];
extern int nsrv;
extern u8 sbuf[SRV_SIZE];
extern u32 tcm;
extern u8 tbuf[TC_SIZE];
extern u32 cm[MAXCAND];
extern int tcnc;
extern u32 tcpages;
extern u32 tcmatch;
extern u32 cn[MAXCAND];

/* ---- font.c ---- */
#define AF 2                      /* Android's Univers: its place in pfs */
#define NPF 5                         /* pfs has one entry per font file */
struct pf {
    const char *path; u32 size; const u8 *head; int count;
    const u32 *off; const u16 *len, *dlen; const u32 *oldhash; const u8 *data;
    u32 *src;                     /* where each range's new bytes start in data */
    const u8 *map;                /* the file, mapped shared and read-only (and locked in RAM while the font patcher runs) */
};
int fontmap(int f, int lock);
int frange(int f, int i);
extern const u8 zeros[1024];
int fset(int f, int i);
int funset(int f, int i);
/* the font's part of the UI patcher (patcher.c), and its status */
struct ftst {
    int done, left, total;        /* ranges in, still to come, in all */
    int wrote;                    /* fontstep wrote some of the UI's (its caches are out of date) */
    int noicons, noandroid;       /* the icon font, Android's fonts: not the files we know, left alone */
    int halves;                   /* ranges found half ours at the start, put back to Sony's first (fhalf) */
    int cache, labels;            /* glyphs marked stale, labels taken out by the last flush (-1: none found, -2: none yet) */
};
extern struct ftst ft;
int fontstart(void);
void fontbegin(void);
int fontstep(u32 t0);
void fontflush(void);
int fontrestore(void);
/* for research.c's tools */
extern struct pf pfs[];

#include "uxclz.h"

/* ---- picbuild.c ---- */
#define PF_SIZE ((1u << 28) - 1)
#define PW_FONT 1                                /* a way of doing the pictures: our lettering, the accent colour */
#define PW_ACCENT 2
#define PIC_MERGE_MAX 16384u                     /* pictures bigger than this (unpacked) get no shades merged */
#define PB_MERGED 3                              /* ... with the least used shades merged into others, to fit */
#define PB_PADDING 4                             /* ... with black outside the picture (inside its tiles), to fit */
#define PB_KEPTFONT 5                            /* the colours didn't fit at all: our lettering in Sony's colours */
extern int pichue;
void pictabs(int hue);
u32 hturn8(u32 v);
int picchanges(u32 R, int way);
extern u8 pbuf[];
extern u8 pmrg[PIC_MERGE_MAX];
int picbuild(const u8 *orig, u32 room, u32 R, u32 wh, const u8 *rz, u32 rl, u32 fnlen, u32 fnew, int way, int *what);
extern u8 pout[];

/* ---- pics.c ---- */
#define MAXTEX 1024
#define FIBMAP 1
#define FIGETBSZ 2
#define NPP 4                         /* pps has one entry per picture file */
struct pp {
    const char *path; u32 size; const u8 *head; int count;
    const u32 *off, *len, *old, *ohash, *raw, *wh, *run, *rlen, *fnlen, *fnew; const u8 *runs;
    const u32 *rid; int nrid; const u32 *rix;
    const u8 *map; u8 on;
};
struct ct {
    const char *path; u32 size, hash; int n; const u32 *off, *old; u32 *nw; const u8 *map;
};
extern int picway;
extern int picflush;
void picunmap(int k);
int picmap(int k, int lock);
const u8 *picorig(int k, int i);
int picsnew(int restore);
int picfind(u32 id);
int ispic(u32 id);
int picpaint(int pid, u32 entry, u32 id);
int colours(int on);
extern u8 pblk[4096];
/* the pictures' part of the UI patcher (patcher.c), and its status */
struct picst {
    int on;                       /* the picture files are ours to look after (picsopen) */
    int state;                    /* 2: all our pictures are in */
    u32 done; int left;           /* pictures this way's, still to do (this pass) */
    int acc;                      /* text accent colours in (status a) */
    u32 other, noroom, merged;    /* status q, r, m: see picsdo */
    int texd, texe, texa;         /* textures brought up to date: at the end (-2: not looked yet, -1: can't), once
                                     the first pictures were in, after the first batch (-1: not yet) */
};
extern struct picst pic;
void picsetup(void);
void picbegin(void);
void colstep(void);
int picstep(void);
void picrecheck(void);
/* for research.c's tools */
extern u32 txpa[MAXTEX];
extern int ntx;
extern u8 tpg[4096];
extern int pbdev;
extern u32 pbsz;
extern struct pp pps[];

/* ---- codepatch.c ---- */
struct h24f { const char *path; u32 size, page, hash; const u8 *map; };
int cpapply(int on);
/* what is in (cpapply): the UI patcher's status line (h d i k u) and the file system patcher's (z n) */
struct cpst {
    u32 h24, lay;                 /* places of the 24 hour time, of the DISP layouts, ours (status h, d) */
    u32 iris;                     /* the focal length the label has been given (status i) */
    u32 pk;                       /* 0x1YYCBCR: the peaking colour that is in (status k), 0: Sony's */
    int nfc;                      /* the NFC tag is our link (status u) */
    int tzon;                     /* the camera knows its offset from UTC (udate: cptz) */
    int tzin, tz;                 /* the files' offset is ours, in minutes east of UTC (status z) */
    int lfn;                      /* long file names: ours is in (status n) */
};
extern struct cpst cp;
/* the peaking colour: the one asked for, as the lookup's bytes (pkw, pkon: one is asked for), the one cpapply just
 * took out (peaking.c) */
extern u8 pkw[4];
extern int pkon;
extern u32 pkold;
/* the code patches' part of the UI patcher (patcher.c), and the file system patcher's (fs.c) */
void cpstart(void);
void cpstep(void);
int cpidle(void (*report)(void));
void cpfsloop(void);
void cptz(void);

/* ---- peaking.c ---- */
void pkinit(int av);
void pkupdate(void);
void pkgone(void);

/* ---- patcher.c ---- */
void ftstatus(const char *s);
int patcher(int on);

/* ---- fs.c ---- */
int fspatch(int on);

/* ---- clock.c ---- */
int udread(long *t, int *off);
int setclock(void);

/* ---- text.c ---- */
struct tffont { const struct tfglyph *g; int n; const u8 *px; int digadv, digtop, digbottom; };
u16 overf(u16 s, u16 d);
extern const struct tffont tfbig;
extern struct tffont univ[2];
int univload(void);
int tftext(const struct tffont *f, u16 *src, int w, int h, int x, int y, u32 a, const char *text);
int tfwidth(const struct tffont *f, const char *text);
extern const struct tffont tfsmall;

/* ---- gif.c ---- */
#define OSDW 640                  /* Sony's OSD: 640 x 480, RGBA4444 (gif.c, shutdown.c, osd.c, screenshot.c) */
#define OSDH 480
#define OSDLEN (OSDW * OSDH * 2)
#define SDMAXPX (640u * 480u * 2u)
/* SHUTDOWN.GIF and what the decoder makes of it: for the shutdown screen (shutdown.c), and research.c's --gif-bench */
struct gifst {
    const u8 *d;                  /* the GIF's bytes (in SDPIC, after "A7SG": shutdown.c sdload), */
    u32 n;                        /* how many */
    u32 w, h;                     /* its size (gscan) */
    int direct;                   /* 640 x 480: the decoded picture (cvw) is the frame itself, no scaling */
    u32 cvw[SDMAXPX / 2];         /* the picture as decoded so far, at its own size (RGBA4444, two pixels a word) */
    u32 raw[OSDW * OSDH / 2];     /* the frame: cvw scaled to fit 640 x 480 (grender) */
};
extern struct gifst gif;
int gstep(void);
void greset(void);
void grender(void);
int gscan(void);

/* ---- shutdown.c ---- */
#define SDPIC "/android/mnt/wv_cache/a7hacks-shutdown.bin"
#define SD_DATA 0xff33c0u                         /* after .bss's end (0xff33b8), in its last page */
#define SDMAXFR 4096
/* the shutdown screen, which the OSD loop (osd.c) shows: its state (sd, with its starting values) and its frames
 * (sdf, all zeros at the start: two of them, so that the 1.8 MB of frames stay out of the binary's file) */
struct sdstate {
    u32 n;                        /* frames */
    u32 loop;                     /* the whole loop's time (ms) */
    const u32 *cur;               /* the frame in the OSD now (640 x 480 RGBA4444, two pixels a word), */
    int curi;                     /* its number (-1: none yet) */
    int gif;                      /* SDPIC holds a GIF (else one frame: SHUTDOWN.PNG) */
    int fd;                       /* the UI's /proc/PID/mem while ours is in (-1: not) */
    u32 base;                     /* libObj.so's code mapping there (SD_* are from it) */
    volatile int thr;             /* the decoder thread runs (sdspawn) */
    volatile u32 gen;             /* its generation: one up at a hold's end (the thread goes back to frame 0) */
};
extern struct sdstate sd;
struct sdframes {
    u32 ms[SDMAXFR];              /* each frame's time (ms) */
    u32 snap[OSDW * OSDH / 2];    /* Sony's OSD as it was when the hold began (under a picture not opaque) */
    u32 comp[OSDW * OSDH / 2];    /* the frame as painted: sd.cur over snap (sdcompose) */
    u32 slot[OSDW * OSDH / 2];    /* the decoder thread's frame for the loop (sdready, sdtaken) */
    u8 clear[OSDW * OSDH / 32];   /* each 32 pixels of snap: all 0 (Sony's OSD empty there: sdblendrow needn't read it) */
};
extern struct sdframes sdf;
int sdrw(u32 a, void *b, int n, int wr);
int sdload(void);
void sdgo(int i);
const char *sdin(int pid);
void sdout(void);
void sdblendrow(u32 y);
void sdclearmap(void);
void sdcompose(void);
void cpw(volatile u32 *d, const volatile u32 *s, u32 n);
void cpb(volatile u32 *d, const volatile u32 *s, u32 n);
int sddamaged(const volatile u16 *ob, int whole);
void sdclear(volatile u16 *ob);
void sdpoke(void);
int sdspawn(void);
int sdready(void);
void sdtaken(void);
void sdstop(void);
int sdguard(const int *pid, int n);
int sdpause(int *pid, int max);
void sdresume(void);

/* ---- osd.c ---- */
#define CKW 112
int inround(int x, int y, int w, int h, int r);
u16 over4(u16 s, u16 d);
int osdrun(u32 secs_, int loop);
int clocktest(const char *s);

/* ---- screenshot.c ---- */
#define LVW 640
#define LVH 426
#define LVLEN (LVW * LVH * 2)
#define LVA 0x93022000u
#define LVB 0x930ed800u
int screenshot(int argc, char **argv);
/* for research.c's tools */
extern u8 rowa[];

/* ---- a7hacks.c ---- */

/* ---- uipc.c ---- */
#define DQ 0x002804beu            /* Darwin's adjust requests (adjstctl's block 0x0d20) */
#define DSENDER 0x00dc0000u
long uio(u32 cmd, void *a);
int uopen(void);
u8 *ualloc(u32 q, u32 sender, u32 n);
void ufree(u32 q, u8 *msg);
extern u32 dstep;
int udarwin(u32 code, const u8 *d, int n, u8 *reply);
int dpeek(u32 a, u32 *v);
int bkread(u32 id, u8 *b, int n);

/* ---- charge.c ---- */
int chargeloop(void);

/* ---- monitor.c ---- */
#define HWSTATUS "/android/dev/a7hacks.hw"
int hwmonitor(void);
int hwloop(void);
#endif
