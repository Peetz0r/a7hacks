/* wpa.c: wpa_supplicant: its configuration, its control socket and events, the link (see a7ssh.c). */
#include "a7ssh.h"

/* our wpa_supplicant.conf: the camera's saved networks (the network={...} blocks), our control socket */
int wpaconf(void) {
    char *s = readfile(NETWORKS, 0);
    if (!s) return -1;
    mkdir(WORK, 0700);
    FILE *f = fopen(WORK "/wpa.conf", "w");
    if (!f) { free(s); return -1; }
    fchmod(fileno(f), 0600);
    fprintf(f, "ctrl_interface=" WORK "/ctrl\nupdate_config=0\nap_scan=1\n\n");
    int n = 0;
    for (char *p = strstr(s, "network={"); p; p = strstr(p, "network={")) {
        char *e = strchr(p, '}');
        if (!e) break;
        fprintf(f, "%.*s\n", (int)(e + 1 - p), p);
        p = e + 1; n++;
    }
    fclose(f);
    free(s);
    return n;
}
/* our subscription to wpa_supplicant's events (see wpaevents) ended */
void wpaclose(void) {
    if (st.evfd >= 0) close(st.evfd);
    st.evfd = -1; st.evpid = 0;
    unlink(WORK "/ev");
}
/* an IPv4 or IPv6 address (no DNS needed) */
int literal(const char *s) {
    unsigned char a[16];
    char b[128];
    snprintf(b, sizeof b, "%s", s[0] == '[' ? s + 1 : s);
    b[strcspn(b, "]")] = 0;
    return inet_pton(AF_INET, b, a) == 1 || inet_pton(AF_INET6, b, a) == 1;
}
/* a socket of ours to wpa_supplicant's control socket, ours at WORK/NAME ("cli" for questions, "ev" for events) */
static int wpaopen(const char *name) {
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un me = {.sun_family = AF_UNIX}, it = {.sun_family = AF_UNIX};
    snprintf(me.sun_path, sizeof me.sun_path, WORK "/%s", name);
    snprintf(it.sun_path, sizeof it.sun_path, WORK "/ctrl/" IFACE);
    unlink(me.sun_path);
    if (bind(fd, (struct sockaddr *)&me, sizeof me) || connect(fd, (struct sockaddr *)&it, sizeof it)) {
        close(fd); unlink(me.sun_path); return -1;
    }
    return fd;
}
/* question Q, its answer into B (N): its length, or -1 when none within 100 ms (the loop must keep watching for a
 * suspend). Events ("<3>CTRL-EVENT-..." on a subscribed socket) in between aren't the answer: skipped. */
static int wpaask(int fd, const char *q, char *b, size_t n) {
    if (send(fd, q, strlen(q), 0) != (ssize_t)strlen(q)) return -1;
    double t0 = mono();
    for (;;) {
        int left = 100 - (int)((mono() - t0) * 1000);
        struct pollfd p = {fd, POLLIN, 0};
        if (left <= 0 || poll(&p, 1, left) != 1) return -1;
        int r = recv(fd, b, n - 1, 0);
        if (r <= 0) return -1;
        b[r] = 0;
        if (b[0] != '<') return r;
    }
}
/* the link as wpa_supplicant has it: 1 connected (wpa_state COMPLETED; the network's name in SSID, as it prints it:
 * bytes outside printable ASCII escaped), 0 not, -1 no answer */
static int wpastatus(char *ssid, size_t n) {
    int fd = wpaopen("cli");
    if (fd < 0) return -1;
    char b[2048];
    int r = wpaask(fd, "STATUS", b, sizeof b);
    close(fd);
    unlink(WORK "/cli");
    if (r <= 0) return -1;
    int done = 0;
    ssid[0] = 0;
    for (char *l = b; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0) {
        if (!strncmp(l, "ssid=", 5)) snprintf(ssid, n, "%.*s", (int)strcspn(l + 5, "\n"), l + 5);
        if (!strncmp(l, "wpa_state=COMPLETED", 19)) done = 1;
    }
    return done;
}
/* IPv6 off and on: its addresses and routes gone, the link-local one made anew, then (after its duplicate check,
 * ~1 s) the kernel asks for a router (3 solicitations, 4 s apart) */
void v6restart(void) {
    writefile("/proc/sys/net/ipv6/conf/" IFACE "/disable_ipv6", "1\n", 0644);
    writefile("/proc/sys/net/ipv6/conf/" IFACE "/disable_ipv6", "0\n", 0644);
}
/* the link dropped (out of range, the AP let go, another network next): nothing of this network may stay, or the
 * next one gets its addresses, routes and DNS (seen 2026-12-13: home network to phone hotspot kept the home ones).
 * The DHCP client stopped (anew at once on the next link), the IPv4 address removed (its routes go with the last
 * one), IPv6 off and on (its addresses and routes go; the next router's advertisement brings new ones), our RAM
 * resolv.conf gone, the time check due again (once per connection). */
static void netforget(void) {
    if (st.pumpc > 0) { kill(st.pumpc, SIGTERM); waitpid(st.pumpc, 0, 0); }
    if (st.pumpd > 0) kill(st.pumpd, SIGTERM);
    st.pumpd = st.pumpc = 0;
    st.pumpat = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s >= 0) {
        struct ifreq r;
        memset(&r, 0, sizeof r);
        strcpy(r.ifr_name, IFACE);
        struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
        a->sin_family = AF_INET;
        a->sin_addr.s_addr = 0;
        ioctl(s, SIOCSIFADDR, &r);
        close(s);
    }
    v6restart();
    unlink("/etc/resolv.conf");
    if (st.ntp > 0) stop(&st.ntp);
    st.ntpdone = st.ntptries = 0; st.ntpat = 0;
    if (logfd >= 0) dprintf(logfd, "a7ssh: link down: addresses, routes, DHCP and DNS forgotten\n");
}
/* the link: gone (an event, the carrier, another network), or there (connected to SSID) */
void linkdown(void) {
    if (st.conn) toast("WiFi off");
    if (st.assoc || st.link) netforget();
    st.conn = st.assoc = 0; st.addrat = 0; st.ssid[0] = 0;
}
static void linkup(const char *ssid) {
    st.assoc = 1; st.conn = 0; st.addrat = 0; st.rs = 0; st.linkat = mono();
    snprintf(st.ssid, sizeof st.ssid, "%s", ssid);
}
/* our picture made right by STATUS: connected to another network than we thought (or to none) is down first */
void resync(void) {
    char ssid[64];
    int c = wpastatus(ssid, sizeof ssid);
    if (c < 0) return;
    if (st.assoc && (!c || strcmp(ssid, st.ssid))) linkdown();
    if (c && !st.assoc) linkup(ssid);
}
/* wpa_supplicant's events, every one (the carrier alone misses a switch to another known network: it is down for
 * less than a round, seen 2026-12-13): subscribed (ATTACH, then STATUS for where things stand) on a socket of ours,
 * anew when that fails or wpa_supplicant was started again; read each round without waiting. DISCONNECTED: down.
 * CONNECTED: up, to whichever network STATUS names (down first when it isn't ours: a switch without a DISCONNECTED
 * between). */
void wpaevents(void) {
    if (st.evfd >= 0 && st.evpid != st.wpa) wpaclose();
    if (st.evfd < 0) {
        if (st.wpa <= 0) return;
        int fd = wpaopen("ev");
        if (fd < 0) return;
        char b[64];
        if (wpaask(fd, "ATTACH", b, sizeof b) < 2 || strncmp(b, "OK", 2)) { close(fd); unlink(WORK "/ev"); return; }
        st.evfd = fd; st.evpid = st.wpa;
        resync();
    }
    char b[2048];
    for (;;) {
        int r = recv(st.evfd, b, sizeof b - 1, MSG_DONTWAIT);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (r <= 0) { wpaclose(); break; }                     /* subscribed anew next round */
        b[r] = 0;
        if (strstr(b, "CTRL-EVENT-DISCONNECTED")) linkdown();
        else if (strstr(b, "CTRL-EVENT-CONNECTED")) {
            char ssid[64];
            int c = wpastatus(ssid, sizeof ssid);
            if (c > 0 && st.assoc && strcmp(ssid, st.ssid)) linkdown();
            if (!st.assoc) linkup(c > 0 ? ssid : "");
        }
    }
}
/* Sony's Wi-Fi menu open while we aren't connected: our wpa_supplicant and DHCP client stop until it is done.
 * Sony's wpa_supplicant runs on the same interface, and each sees every connection on it: ours disconnects one to a
 * network it doesn't know ("No network configuration found for the current AP"), so a new network could never be
 * added while we ran (seen 2026-12-27: Sony's DHCP got no answer, "verify the IP address"). SIGKILL: a polite end
 * would take the interface down under Sony's. Addresses and routes stay as they are: they may be Sony's by now. */
void stepaside(void) {
    if (st.aside) return;
    st.aside = 1;
    wpaclose();
    if (st.wpa > 0) { kill(-st.wpa, SIGKILL); waitpid(st.wpa, 0, 0); st.wpa = 0; }
    if (st.pumpc > 0) { kill(st.pumpc, SIGKILL); waitpid(st.pumpc, 0, 0); }
    if (st.pumpd > 0) kill(st.pumpd, SIGKILL);
    st.pumpc = st.pumpd = 0;
    st.link = 0;
    unlink(WORK "/ctrl/" IFACE);
    if (logfd >= 0) dprintf(logfd, "a7ssh: Sony's Wi-Fi menu: our wpa_supplicant stepped aside\n");
}
/* Sony's done and left our Wi-Fi up (mostly it takes it down, see gone): on again (tend starts wpa_supplicant),
 * with the networks as they are saved now */
void stepback(void) {
    if (!st.aside) return;
    st.aside = 0;
    st.pumpat = 0;
    st.link = 1;                   /* no carrier: tend sees the link drop and clears what Sony left (netforget) */
    wpaconf();
    if (logfd >= 0) dprintf(logfd, "a7ssh: Sony's Wi-Fi menu done: our wpa_supplicant again\n");
}
