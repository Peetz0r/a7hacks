/* proc.c: children, and the namespace: RAM /etc and /tmp_network, the BusyBox applets, authorized_keys (see
 * a7ssh.c).
 *
 * Everything runs in a mount namespace of its own: /etc there is a RAM copy with a root account (the camera's
 * /etc has no passwd, which Dropbear and sftp-server need) and root's authorized_keys, and /tmp_network (where
 * pump keeps its socket, as with Sony) is RAM too. Outside, nothing changes but the network itself, the host
 * name, the host key (/android/data/ssh, flash, made once) and the status file.
 *
 * Sony's RAM disks (/android/data/data and /android/data/system) are not in it: see letgo(). */
#include "a7ssh.h"

/* ---- children ---- */
pid_t spawn(char *const argv[], int logfd) {
    pid_t p = fork();
    if (p) return p;
    setpgid(0, 0);                  /* its own process group: stop() ends Dropbear's sessions with it */
    sigset_t s;
    sigemptyset(&s);
    sigprocmask(SIG_SETMASK, &s, 0);
    signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL); signal(SIGHUP, SIG_DFL); signal(SIGCHLD, SIG_DFL);
    int nul = open("/dev/null", O_RDWR);
    dup2(nul, 0);
    dup2(logfd >= 0 ? logfd : nul, 1);
    dup2(logfd >= 0 ? logfd : nul, 2);
    execv(argv[0], argv);
    _exit(127);
}
int run(char *const argv[]) {
    pid_t p = spawn(argv, -1);
    int st;
    if (p < 0 || waitpid(p, &st, 0) != p) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
void stop(pid_t *p) {
    if (*p <= 0) return;
    kill(-*p, SIGTERM);
    for (int i = 0; i < 30 && waitpid(*p, 0, WNOHANG) == 0; i++) msleep(100);
    if (waitpid(*p, 0, WNOHANG) == 0) { kill(-*p, SIGKILL); waitpid(*p, 0, 0); }
    kill(-*p, SIGKILL);             /* sessions that outlived it */
    *p = 0;
}
/* every process running PROG (Dropbear's sessions: each is a session leader of its own, out of stop()'s reach) */
void killall(const char *prog) {
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    size_t n = strlen(prog);
    while ((e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], c[256];
        snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        ssize_t r = read(fd, c, sizeof c - 1);
        close(fd);
        if (r > 0 && (size_t)r > n && !memcmp(c, prog, n) && !c[n]) kill(atoi(e->d_name), SIGKILL);
    }
    closedir(d);
}
int alive(pid_t *p) {
    if (*p <= 0) return 0;
    if (waitpid(*p, 0, WNOHANG) == *p) { *p = 0; return 0; }
    return 1;
}

/* ---- the namespace: RAM /etc and /tmp_network ---- */
/* /etc/profile for the shell sessions (BusyBox's ash reads it at login): aliases, the prompt with the battery level
 * (see battery), the owner's own additions from the flash */
static const char profile[] =
    "# every SSH login shell's: written by a7hacks' SSH loop into its /etc (RAM) at each start; your own\n"
    "# additions go in /android/data/ssh/profile (read last, kept)\n"
    "alias ll='ls -alF' la='ls -A' l='ls -CF'\n"
    "# the battery level (the loop asks every 30 s while sessions are open; ? until then), at least 3 wide (\" 5%\"):\n"
    "# green, yellow below 40%, red below 10%; then the folder\n"
    "_bl() { read -r _b 2>/dev/null < /android/dev/a7hacks.bt && printf %3s \"$_b\" || printf '?'; }\n"
    "_bc() {\n"
    "\tread -r _b 2>/dev/null < /android/dev/a7hacks.bt || { printf 0; return; }\n"
    "\t_b=${_b%\\%}\n"
    "\tif [ \"$_b\" -lt 10 ]; then printf 31; elif [ \"$_b\" -lt 40 ]; then printf 33; else printf 32; fi\n"
    "}\n"
    "PS1='[\\[\\e[$(_bc)m\\]$(_bl)\\[\\e[0m\\]] \\[\\e[1;34m\\]\\w\\[\\e[0m\\] \\$ '\n"
    "[ -r /android/data/ssh/profile ] && . /android/data/ssh/profile\n";
/* Our copies of Sony's two RAM disk mounts away. At every switch-off Sony unmounts ram8 and ram9, saves them to flash
 * (bk1.bak, bk2.bak), writes the saved image back and mounts them again. A mount of ours keeps the file system alive
 * through that: Sony's umount succeeds, but the kernel goes on with the old one and its stale caches, and the next save
 * writes damaged files (packages.xml: the boot loop of 2026-12-06). So a program in a namespace of its own must never
 * keep them. -1 if one is still there */
static int letgo(void) {
    static const char *const ram[] = {"/android/data/data", "/android/data/system", 0};
    for (int i = 0; ram[i]; i++)
        while (!umount2(ram[i], 0)) ;               /* until it is no mount point any more (EINVAL) */
    char *m = readfile("/proc/self/mounts", 0);
    int left = !m || strstr(m, "/dev/ram8 ") || strstr(m, "/dev/ram9 ");
    free(m);
    if (left) errno = EBUSY;
    return left ? -1 : 0;
}
int namespace(void) {
    size_t nd = 0, nt = 0;
    char *dh = readfile("/etc/dhcpd.conf", &nd), *tp = readfile("/etc/toprc", &nt);
    if (chdir("/") || unshare(CLONE_NEWNS)) return -1;
    if (mount(0, "/", 0, MS_REC | MS_PRIVATE, 0) || letgo()) return -1;
    if (mount("tmpfs", "/etc", "tmpfs", MS_NOSUID | MS_NODEV, "mode=755,size=256k")) return -1;
    if (mount("tmpfs", "/tmp_network", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777,size=256k")) return -1;
    mkdir("/tmp_network/run", 0755);
    if (dh) { writefile("/etc/dhcpd.conf", dh, 0444); free(dh); }
    if (tp) { writefile("/etc/toprc", tp, 0644); free(tp); }
    symlink("../proc/mounts", "/etc/mtab");
    writefile("/etc/passwd", "root:x:0:0:root:/etc/root:/bin/sh\n", 0644);
    writefile("/etc/group", "root:x:0:\n", 0644);
    writefile("/etc/profile", profile, 0644);
    mkdir("/etc/root", 0700);
    mkdir("/etc/root/.ssh", 0700);
    return 0;
}
/* /etc/bin: a link to libbusybox.so as busybox, and one per applet ("busybox --list"), unless the camera has a program of that
 * name in SYSPATH that isn't its busybox (a link to it, or busybox itself); and our own programs that are any use from a
 * shell, by their names without lib and .so (not Dropbear and sftp-server: the loop and Dropbear start those). The
 * number of BusyBox's links, -1 on failure */
int applets(void) {
    static const char *const ours[][2] = {
        {"a7hacks", LIBDIR "liba7hacks.so"},           /* the root helper: --help ... */
        {"a7hwmonitor", LIBDIR "liba7hwmonitor.so"},   /* the hardware monitor */
        {"a7research", LIBDIR "liba7research.so"},     /* its research and test modes */
        {"a7devname", DEVNAME},
        {"a7ssh", SELF},
    };
    int fd[2];
    if (mkdir(APPLETS, 0755) && errno != EEXIST) return -1;
    for (size_t i = 0; i < sizeof ours / sizeof ours[0]; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, APPLETS "/%s", ours[i][0]);
        if (!access(ours[i][1], X_OK)) symlink(ours[i][1], path);
    }
    /* BusyBox goes by the name it was started under: "libbusybox.so" is no applet, "busybox" is itself */
    if (symlink(BUSYBOX, APPLETS "/busybox") && errno != EEXIST) return -1;
    if (pipe(fd)) return -1;
    char *a[] = {APPLETS "/busybox", "--list", 0};
    pid_t p = spawn(a, fd[1]);
    close(fd[1]);
    FILE *f = fdopen(fd[0], "r");
    if (!f) { close(fd[0]); waitpid(p, 0, 0); return -1; }
    char name[64];
    int n = 0;
    while (fgets(name, sizeof name, f)) {
        name[strcspn(name, "\n")] = 0;
        if (!*name || strchr(name, '/')) continue;
        int sony = 0;
        char path[PATH_MAX], real[PATH_MAX];
        for (const char *d = SYSPATH; *d && !sony; d += strcspn(d, ":") + !!d[strcspn(d, ":")]) {
            snprintf(path, sizeof path, "%.*s/%s", (int)strcspn(d, ":"), d, name);
            if (access(path, X_OK)) continue;
            const char *b = realpath(path, real) ? strrchr(real, '/') : 0;
            sony = !b || strcmp(b, "/busybox");
        }
        snprintf(path, sizeof path, APPLETS "/%s", name);
        if (!sony && (!symlink(BUSYBOX, path) || errno == EEXIST)) n++;
    }
    fclose(f);
    waitpid(p, 0, 0);
    return n;
}
void authkeys(void) {
    FILE *f = fopen("/etc/root/.ssh/authorized_keys.t", "w");
    if (!f) return;
    fchmod(fileno(f), 0600);
    for (int i = 0; i < cfg.nkeys; i++)
        fprintf(f, "command=\"" SELF " --session %s %s\",no-port-forwarding,no-agent-forwarding,no-X11-forwarding %s\n",
                modes[cfg.sftp], modes[cfg.shell], cfg.keys[i]);
    fclose(f);
    rename("/etc/root/.ssh/authorized_keys.t", "/etc/root/.ssh/authorized_keys");
}
