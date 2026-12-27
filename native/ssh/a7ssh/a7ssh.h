/* a7ssh.h: what the SSH service's files share (see a7ssh.c for the whole). */
#ifndef A7SSH_H
#define A7SSH_H

#define _GNU_SOURCE
#include <ctype.h>
#include <poll.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <linux/netlink.h>
#include "../../common/udate.h"            /* the camera's clock, parsed: shared with the helper */

#define LIBDIR "/android/data/lib/nl.peetz0r.a7hacks/lib/"
#define DROPBEAR LIBDIR "libdropbear.so"
#define SFTPSERVER LIBDIR "libsftpserver.so"
#define SELF LIBDIR "liba7ssh.so"
#define DEVNAME LIBDIR "liba7devname.so"           /* prints the camera's device name (native/ssh/devname.c) */
#define BUSYBOX LIBDIR "libbusybox.so"             /* BusyBox 1.38, every applet (native/busybox) */
#define APPLETS "/etc/bin"                          /* its applets as links, in the loop's namespace (see applets) */
#define SYSPATH "/sbin:/usr/sbin:/bin:/usr/bin"     /* the camera's own, as Dropbear sets it (localoptions.h) */
#define INI "/android/storage/sdcard0/A7HACKS.INI"
#define STATUS "/android/dev/a7hacks.sh"
#define LOG "/android/dev/a7hacks.sh.log"
#define WORK "/android/dev/a7hacks.sh.d"          /* wpa_supplicant's configuration and control socket */
#define HOSTKEY "/android/data/ssh/dropbear_ed25519_host_key"
#define NETWORKS "/proc/1/root/android/data/system/wpa_supplicant.conf"   /* init's view: not mounted in ours (see letgo) */
#define KMOD "/usr/kmod/"
#define HOTPLUG "/proc/sys/kernel/hotplug"
#define FWLOADER "/usr/bin/compat_firmware.sh"
#define IFACE "ath0"
#define UDATE "/proc/udm/udate"                    /* the camera's own clock (see ntp) */
#define TZFILE "/android/mnt/wv_cache/a7hacks-tz"   /* the time zone as a POSIX TZ string, from the app (SummerTime) */
#define TOAST "/android/dev/a7hacks.tt"            /* a toast for the OSD loop (see toast) */
#define APO "/android/dev/a7hacks-apo"           /* Sony's auto power-off mode, for the app to send (see apo) */
#define BATT "/android/dev/a7hacks.bt"           /* the battery level for the shell's prompt (see battery) */
#define NTPFILE "/android/dev/a7hacks.nt"          /* the time check's answer, for the app (see ntp) */

/* ---- util.c ---- */
void status(const char *fmt, ...);
void toasts(int n, char texts[][96], const unsigned *ms);
void toast(const char *text);
int writefile(const char *path, const char *data, int mode);
char *readfile(const char *path, size_t *len);
double mono(void);
void msleep(int ms);

/* ---- settings.c ---- */
#define MAXKEYS 16
struct settings {
    int enabled, sftp, shell, port;     /* sftp, shell: OFF, RO or RW */
    char listen[64], ntp[128];          /* ntp: a server's name or address, "" for off */
    char *keys[MAXKEYS];
    int nkeys;
};
extern struct settings cfg;
enum { OFF, RO, RW };
extern const char *const modes[];
int mode(const char *v, int def);
extern const char *ini;
void readcfg(void);

/* ---- sony.c ---- */
int airplane(void);
int suspending(void);
int boardok(void);
int wlanflag(void);
int setwlanflag(int from, int to);
int wlanlock(int apply);
int wlock(int waitms);
void wunlock(void);
int chippower(void);
int sonywifi(int ours, int procs);
int sonywifiprocs(void);

/* ---- chip.c ---- */
int poweron(void);
int poweroff(void);
extern const char *const mods[];
int loaded(const char *name);
int insmod(const char *name, const char *params);
int rmmod(const char *name);

/* ---- net.c ---- */
int ifflags(int set, int clear);
int ipv4(char *out, size_t n);
int ipv6(char *out, size_t n);
int powersave_off(const char *ifname);
int addiface(const char *parent, const char *name);

/* ---- proc.c ---- */
pid_t spawn(char *const argv[], int logfd);
int run(char *const argv[]);
void stop(pid_t *p);
void killall(const char *prog);
int alive(pid_t *p);
int namespace(void);
int applets(void);
void authkeys(void);

/* ---- session.c ---- */
int session(const char *sftp, const char *shell);

/* ---- mdns.c ---- */
int mdns(const char *host, const char *port);

/* ---- ntp.c ---- */
int ntp(const char *server);

/* ---- plog.c ---- */
struct plogbuf { int fd; unsigned long addr; size_t len; double last; char *buf, *prev; };
extern struct plogbuf plog;
void ploginit(void);
int offsoon(void);

/* ---- wpa.c ---- */
int wpaconf(void);
void wpaclose(void);
int literal(const char *s);
void v6restart(void);
void linkdown(void);
void resync(void);
void wpaevents(void);
void stepaside(void);
void stepback(void);

/* ---- updown.c ---- */
extern int susp;
int nap(int ms);
/* the loop's state: what is up, its programs, the connection (see updown.c, wpa.c, a7ssh.c) */
struct state {
    int on, power, mods, ifup, flag;
    pid_t wpa, sshd, mdns, pumpd, pumpc, ntp;
    char oldhost[65], host[64], hotplug[256];
    time_t pumpat, sshdat, mdnsat, failat, ntpat;
    int ps, half, ntptries, ntpdone, conn, link, rs, assoc, evfd, aside;
    pid_t evpid;
    char ssid[64];
    double addrat, linkat;
};
extern struct state st;
extern int logfd;
int sessions(void);
void apo(int hold);
void battery(int want);
void down2(int fast);
void down(void);
int gone(void);
void orphans(void);
int leftovers(void);
void forget(void);
pid_t pumpdaemon(void);
int up(void);

#endif
