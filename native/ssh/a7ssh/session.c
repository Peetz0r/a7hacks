/* session.c: one SSH session (the forced command --session) (see a7ssh.c).
 *
 * Shells get BusyBox 1.38 (libbusybox.so, every applet) next to the camera's own busybox 1.13, which lacks a lot
 * (head, tr, cut, od, setsid ...): the loop puts a link per applet in /etc/bin (RAM, its namespace, so sessions see
 * it too), except for names the camera has as a program of its own (not a link to its busybox): those stay Sony's
 * (procps top and ps among them, better than BusyBox's). They use ncurses, and the camera only has the "linux"
 * terminal description: a session whose TERM the camera doesn't know (xterm-256color, say) gets TERM=linux.
 * A shell session's PATH has /etc/bin first, and its shell (also for ssh HOST COMMAND) is 1.38's ash. Every session
 * (sftp too) gets TZ, the camera's time zone as the app wrote it from A7HACKS.INI's timezone (TZFILE).
 *
 * Sessions: every key in authorized_keys has the forced command "liba7ssh.so --session SFTP SHELL" (the modes from
 * the INI, off, ro or rw). Dropbear passes what the client asked for in SSH_ORIGINAL_COMMAND: sftp-server's path
 * for the sftp subsystem, "" for a shell, the command otherwise. Off refuses. Ro first gives the session a mount
 * namespace of its own in which every writable mount that keeps data (the card's FuFsys, the flash file systems,
 * Sony's RAM disks ram8/ram9 that it saves to flash) is read-only; only proc, sysfs, devpts, tmpfs and cgroup stay
 * writable. That is a bind remount, so it changes nothing outside the session, and a root shell can undo it: it
 * guards against mistakes, it doesn't lock anyone out. A read-only sftp also gets sftp-server -R. */
#include "a7ssh.h"

/* ---- one SSH session (the forced command): see the top of this file ---- */
/* this process's own mount namespace, with every writable mount that keeps data read-only (bind remount: per
 * mount, the file system itself stays as it is); -1 if one of them couldn't be */
static int readonly(void) {
    static const char *const keep[] = {"proc", "sysfs", "devpts", "tmpfs", "cgroup", "rootfs", 0};
    if (unshare(CLONE_NEWNS) || mount(0, "/", 0, MS_REC | MS_PRIVATE, 0)) return -1;
    char *m = readfile("/proc/self/mounts", 0);
    if (!m) return -1;
    int bad = 0;
    for (char *l = m, *n; *l; l = n) {
        n = strchr(l, '\n');
        if (n) *n++ = 0; else n = l + strlen(l);
        char dev[128], dir[256], type[64], opt[512];
        if (sscanf(l, "%127s %255s %63s %511s", dev, dir, type, opt) != 4) continue;
        if (strcmp(opt, "rw") && strncmp(opt, "rw,", 3)) continue;
        int k = 0;
        while (keep[k] && strcmp(type, keep[k])) k++;
        if (keep[k]) continue;
        if (strchr(dir, '\\') || mount(0, dir, 0, MS_REMOUNT | MS_BIND | MS_RDONLY, 0)) bad = 1;  /* \040 ...: none here */
    }
    free(m);
    return bad ? -1 : 0;
}
int session(const char *sftp, const char *shell) {
    const char *orig = getenv("SSH_ORIGINAL_COMMAND");
    int sub = orig && !strcmp(orig, SFTPSERVER);
    int m = mode(sub ? sftp : shell, OFF);
    if (m == OFF) { fprintf(stderr, "a7ssh: %s is off in A7HACKS.INI [ssh]\n", sub ? "sftp" : "shell"); return 1; }
    if (m == RO && readonly()) { fprintf(stderr, "a7ssh: couldn't make the file systems read-only, so no session\n"); return 1; }
    /* the camera's time zone as TZ (the app's POSIX string from A7HACKS.INI's timezone, see TZFILE), so that date,
     * ls, touch -d and sftp's long listings go by it, not by UTC; none without a timezone */
    char tzs[128];
    int fd = open(TZFILE, O_RDONLY | O_CLOEXEC), n = fd < 0 ? -1 : (int)read(fd, tzs, sizeof tzs - 1);
    if (fd >= 0) close(fd);
    if (n > 0) {
        while (n > 0 && (tzs[n - 1] == '\n' || tzs[n - 1] == '\r')) n--;
        tzs[n] = 0;
        int ok = n > 0;
        for (int i = 0; i < n; i++) if (tzs[i] < 0x21 || tzs[i] > 0x7e) ok = 0;
        if (ok) setenv("TZ", tzs, 1);
    }
    if (sub) execl(SFTPSERVER, SFTPSERVER, m == RO ? "-R" : (char *)0, (char *)0);
    /* a terminal the camera has no description for: "linux", the one it has (see the top of this file) */
    const char *term = getenv("TERM");
    if (term && *term) {
        char ti[160];
        snprintf(ti, sizeof ti, "/usr/share/terminfo/%c/%s", term[0], term);
        if (strchr(term, '/') || access(ti, R_OK)) setenv("TERM", "linux", 1);
    }
    /* BusyBox 1.38 first (see the top of this file); the camera's own shell if its links aren't there */
    int bb = !access(APPLETS "/sh", X_OK);
    if (bb) setenv("PATH", APPLETS ":" SYSPATH, 1);
    const char *sh = bb ? APPLETS "/sh" : "/bin/sh";
    if (orig && *orig) execl(sh, "sh", "-c", orig, (char *)0);
    else execl(sh, "-sh", (char *)0);
    fprintf(stderr, "a7ssh: %s\n", strerror(errno));
    return 1;
}
