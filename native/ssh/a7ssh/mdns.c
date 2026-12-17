/* mdns.c: the mDNS responder (--mdns HOST PORT) (see a7ssh.c).
 *
 * mDNS: while up, the loop runs "liba7ssh.so --mdns HOST PORT" as a child (stopped with Dropbear, so on every way
 * down): a small responder on ath0 only, IPv4 and IPv6, for HOST.local (A, AAAA: the addresses as they are at each
 * answer) and the services _ssh._tcp and _sftp-ssh._tcp (PTR, SRV, TXT, and in _services._dns-sd._udp), so file
 * managers find the camera. It announces twice at start and when the addresses change, says goodbye (TTL 0) when
 * stopped, answers plain resolvers (source port not 5353) by unicast. No probing for name conflicts: HOST is the
 * camera's device name, which the owner picked. */
#include "a7ssh.h"

/* ---- mDNS (--mdns HOST PORT, a child of the loop while Wi-Fi is up): see the top of this file ---- */
enum { T_A = 1, T_PTR = 12, T_TXT = 16, T_AAAA = 28, T_SRV = 33, T_ANY = 255 };
enum { R_A, R_AAAA, R_PTR_SSH, R_PTR_SFTP, R_SRV_SSH, R_SRV_SFTP, R_TXT_SSH, R_TXT_SFTP, R_SD_SSH, R_SD_SFTP, R_N };
static const char *const svc[2] = {"_ssh._tcp.local", "_sftp-ssh._tcp.local"};
static struct { char host[80], inst[2][96]; int port; struct in_addr v4; int has4; struct in6_addr v6[4]; int n6; } md;

/* ath0's addresses now: IPv4, and IPv6 (global and link-local, not the tentative ones); 1 if they changed */
static int mdaddrs(void) {
    struct in_addr v4 = {0};
    struct in6_addr v6[4];
    int has4 = 0, n6 = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s >= 0) {
        struct ifreq r;
        memset(&r, 0, sizeof r);
        strcpy(r.ifr_name, IFACE);
        if (!ioctl(s, SIOCGIFADDR, &r)) { v4 = ((struct sockaddr_in *)&r.ifr_addr)->sin_addr; has4 = 1; }
        close(s);
    }
    FILE *f = fopen("/proc/net/if_inet6", "r");
    char hex[33], dev[20];
    unsigned idx, plen, scope, fl;
    while (f && n6 < 4 && fscanf(f, "%32s %x %x %x %x %19s", hex, &idx, &plen, &scope, &fl, dev) == 6) {
        if (strcmp(dev, IFACE) || (fl & 0x40) || (scope != 0 && scope != 0x20)) continue;
        for (int i = 0; i < 16; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); v6[n6].s6_addr[i] = v; }
        n6++;
    }
    if (f) fclose(f);
    int changed = has4 != md.has4 || (has4 && v4.s_addr != md.v4.s_addr) || n6 != md.n6 || memcmp(v6, md.v6, n6 * sizeof *v6);
    md.v4 = v4; md.has4 = has4; md.n6 = n6;
    memcpy(md.v6, v6, n6 * sizeof *v6);
    return changed;
}
/* a name in DNS form, no compression; "a.b.c" */
static unsigned char *dnput(unsigned char *p, const char *name) {
    while (*name) {
        const char *d = strchr(name, '.');
        size_t l = d ? (size_t)(d - name) : strlen(name);
        *p++ = l;
        memcpy(p, name, l);
        p += l;
        name += l + (d ? 1 : 0);
    }
    *p++ = 0;
    return p;
}
static unsigned char *rr(unsigned char *p, const char *name, int type, int unique, unsigned ttl, const void *data, int len) {
    p = dnput(p, name);
    *p++ = type >> 8; *p++ = type;
    *p++ = unique ? 0x80 : 0; *p++ = 1;                 /* class IN, cache-flush bit for our own unique records */
    *p++ = ttl >> 24; *p++ = ttl >> 16; *p++ = ttl >> 8; *p++ = ttl;
    *p++ = len >> 8; *p++ = len;
    memcpy(p, data, len);
    return p + len;
}
/* record set K into P; *n += how many records */
static unsigned char *put(unsigned char *p, int k, unsigned ttl, int legacy, int *n) {
    unsigned host = ttl ? (legacy ? 10 : 120) : 0, other = ttl ? (legacy ? 10 : 4500) : 0;
    unsigned char d[300];
    int s = k & 1;                                       /* ssh or sftp-ssh, for the paired ones */
    switch (k) {
    case R_A: if (md.has4) { p = rr(p, md.host, T_A, !legacy, host, &md.v4, 4); ++*n; } break;
    case R_AAAA: for (int i = 0; i < md.n6; i++) { p = rr(p, md.host, T_AAAA, !legacy, host, &md.v6[i], 16); ++*n; } break;
    case R_PTR_SSH: case R_PTR_SFTP:
        s = k == R_PTR_SFTP;
        p = rr(p, svc[s], T_PTR, 0, other, d, dnput(d, md.inst[s]) - d); ++*n; break;
    case R_SRV_SSH: case R_SRV_SFTP: {
        s = k == R_SRV_SFTP;
        d[0] = d[1] = d[2] = d[3] = 0;                   /* priority, weight */
        d[4] = md.port >> 8; d[5] = md.port;
        p = rr(p, md.inst[s], T_SRV, !legacy, host, d, dnput(d + 6, md.host) - d); ++*n; break;
    }
    case R_TXT_SSH: case R_TXT_SFTP:
        s = k == R_TXT_SFTP;
        d[0] = 0;
        p = rr(p, md.inst[s], T_TXT, !legacy, other, d, 1); ++*n; break;
    case R_SD_SSH: case R_SD_SFTP:
        s = k == R_SD_SFTP;
        p = rr(p, "_services._dns-sd._udp.local", T_PTR, 0, other, d, dnput(d, svc[s]) - d); ++*n; break;
    }
    return p;
}
/* a name from a packet (pointers followed), lower case, dots between labels; offset past it, or -1 */
static int dnget(const unsigned char *b, int n, int o, char *out, int max) {
    int len = 0, end = -1, hops = 0;
    for (;;) {
        if (o >= n) return -1;
        int l = b[o];
        if (!l) { o++; break; }
        if ((l & 0xc0) == 0xc0) {
            if (o + 1 >= n || ++hops > 16) return -1;
            if (end < 0) end = o + 2;
            o = (l & 0x3f) << 8 | b[o + 1];
            continue;
        }
        if (l & 0xc0 || o + 1 + l > n || len + l + 2 > max) return -1;
        if (len) out[len++] = '.';
        for (int i = 0; i < l; i++) out[len++] = tolower(b[o + 1 + i]);
        o += 1 + l;
    }
    out[len] = 0;
    return end >= 0 ? end : o;
}
static int lceq(const char *a, const char *b) { return !strcasecmp(a, b); }
static int sock4 = -1, sock6 = -1;
static void mdsend(int fd, const unsigned char *b, int len, const struct sockaddr *to, socklen_t tl) {
    if (fd >= 0 && len > 12) sendto(fd, b, len, 0, to, tl);
}
static struct sockaddr_in grp4;
static struct sockaddr_in6 grp6;
/* everything we have, as an announcement (TTL 0: goodbye), to both groups */
static void announce(unsigned ttl) {
    unsigned char b[1500], *p = b + 12;
    int n = 0;
    for (int k = 0; k < R_N; k++) p = put(p, k, ttl, 0, &n);
    memset(b, 0, 12);
    b[2] = 0x84; b[6] = n >> 8; b[7] = n;
    mdsend(sock4, b, p - b, (struct sockaddr *)&grp4, sizeof grp4);
    mdsend(sock6, b, p - b, (struct sockaddr *)&grp6, sizeof grp6);
}
static void answer(int fd, const unsigned char *q, int n, const struct sockaddr *from, socklen_t fl) {
    if (n < 12 || (q[2] & 0x80) || (q[2] & 0x78)) return;            /* responses and other opcodes: not for us */
    int port = from->sa_family == AF_INET ? ntohs(((struct sockaddr_in *)from)->sin_port) : ntohs(((struct sockaddr_in6 *)from)->sin6_port);
    int legacy = port != 5353;                                       /* a plain resolver: unicast, its id, its question */
    int qd = q[4] << 8 | q[5], o = 12, ans = 0, add = 0;
    for (int i = 0; i < qd; i++) {
        char name[256];
        if ((o = dnget(q, n, o, name, sizeof name)) < 0 || o + 4 > n) return;
        int t = q[o] << 8 | q[o + 1];
        o += 4;
        int any = t == T_ANY;
        if (lceq(name, md.host)) {
            if (any || t == T_A) ans |= 1 << R_A, add |= 1 << R_AAAA;
            if (any || t == T_AAAA) ans |= 1 << R_AAAA, add |= 1 << R_A;
        }
        for (int s = 0; s < 2; s++) {
            if (lceq(name, svc[s]) && (any || t == T_PTR))
                ans |= 1 << (R_PTR_SSH + s), add |= 1 << (R_SRV_SSH + s) | 1 << (R_TXT_SSH + s) | 1 << R_A | 1 << R_AAAA;
            if (lceq(name, md.inst[s]) && (any || t == T_SRV)) ans |= 1 << (R_SRV_SSH + s), add |= 1 << R_A | 1 << R_AAAA;
            if (lceq(name, md.inst[s]) && (any || t == T_TXT)) ans |= 1 << (R_TXT_SSH + s);
        }
        if (lceq(name, "_services._dns-sd._udp.local") && (any || t == T_PTR)) ans |= 1 << R_SD_SSH | 1 << R_SD_SFTP;
    }
    add &= ~ans;
    if (!ans) return;
    unsigned char b[1500], *p = b + 12;
    memset(b, 0, 12);
    b[2] = 0x84;
    if (legacy) {
        if (o - 12 > 600) return;
        memcpy(b, q, 2);                                            /* its id */
        memcpy(p, q + 12, o - 12);                                  /* its questions (pointers stay valid) */
        p += o - 12;
        b[4] = q[4]; b[5] = q[5];
    }
    int na = 0, nr = 0;
    for (int k = 0; k < R_N; k++) if (ans & 1 << k) p = put(p, k, 1, legacy, &na);
    for (int k = 0; k < R_N; k++) if (add & 1 << k) p = put(p, k, 1, legacy, &nr);
    if (!na) return;                                                /* AAAA asked, no IPv6 address: nothing */
    b[6] = na >> 8; b[7] = na; b[10] = nr >> 8; b[11] = nr;
    if (legacy) mdsend(fd, b, p - b, from, fl);
    else if (fd == sock4) mdsend(fd, b, p - b, (struct sockaddr *)&grp4, sizeof grp4);
    else mdsend(fd, b, p - b, (struct sockaddr *)&grp6, sizeof grp6);
}
static volatile sig_atomic_t mdquit;
static void onmdquit(int s) { (void)s; mdquit = 1; }
int mdns(const char *host, const char *port) {
    snprintf(md.host, sizeof md.host, "%s.local", host);
    for (int s = 0; s < 2; s++) snprintf(md.inst[s], sizeof md.inst[s], "%s.%s", host, svc[s]);
    md.port = atoi(port);
    signal(SIGTERM, onmdquit);
    signal(SIGINT, onmdquit);
    unsigned idx = if_nametoindex(IFACE);
    if (!idx) return 1;
    int one = 1, ttl = 255, zero = 0;
    grp4.sin_family = AF_INET; grp4.sin_port = htons(5353);
    inet_pton(AF_INET, "224.0.0.251", &grp4.sin_addr);
    grp6.sin6_family = AF_INET6; grp6.sin6_port = htons(5353); grp6.sin6_scope_id = idx;
    inet_pton(AF_INET6, "ff02::fb", &grp6.sin6_addr);
    sock4 = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a4 = {.sin_family = AF_INET, .sin_port = htons(5353)};
    struct ip_mreqn m4 = {.imr_multiaddr = grp4.sin_addr, .imr_ifindex = idx};
    if (sock4 >= 0 && (setsockopt(sock4, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) ||
                       setsockopt(sock4, SOL_SOCKET, SO_BINDTODEVICE, IFACE, sizeof IFACE) ||
                       bind(sock4, (struct sockaddr *)&a4, sizeof a4) ||
                       setsockopt(sock4, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m4, sizeof m4) ||
                       setsockopt(sock4, IPPROTO_IP, IP_MULTICAST_IF, &m4, sizeof m4) ||
                       setsockopt(sock4, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl) ||
                       setsockopt(sock4, IPPROTO_IP, IP_MULTICAST_LOOP, &zero, sizeof zero))) { close(sock4); sock4 = -1; }
    sock6 = socket(AF_INET6, SOCK_DGRAM, 0);
    struct sockaddr_in6 a6 = {.sin6_family = AF_INET6, .sin6_port = htons(5353)};
    struct ipv6_mreq m6 = {.ipv6mr_multiaddr = grp6.sin6_addr, .ipv6mr_interface = idx};
    if (sock6 >= 0 && (setsockopt(sock6, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one) ||
                       setsockopt(sock6, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) ||
                       setsockopt(sock6, SOL_SOCKET, SO_BINDTODEVICE, IFACE, sizeof IFACE) ||
                       bind(sock6, (struct sockaddr *)&a6, sizeof a6) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, &m6, sizeof m6) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_MULTICAST_IF, &idx, sizeof idx) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof ttl) ||
                       setsockopt(sock6, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, &zero, sizeof zero))) { close(sock6); sock6 = -1; }
    if (sock4 < 0 && sock6 < 0) { fprintf(stderr, "a7ssh: mdns: no socket (%s)\n", strerror(errno)); return 1; }
    fprintf(stderr, "a7ssh: mdns: %s%s%s\n", md.host, sock4 < 0 ? " (no IPv4)" : "", sock6 < 0 ? " (no IPv6)" : "");
    mdaddrs();
    double next = mono(), check = mono() + 1;
    int left = 2;                                       /* announcements: two, a second apart (RFC 6762 8.3) */
    while (!mdquit) {
        double now = mono();
        if (now >= check) {
            check = now + 1;
            if (getppid() == 1 || !if_nametoindex(IFACE)) return 0;     /* the loop or ath0 is gone */
            if (mdaddrs()) { left = 2; next = now; }
        }
        if (left && now >= next) { announce(1); left--; next = now + 1; }
        struct pollfd pf[2] = {{sock4, POLLIN, 0}, {sock6, POLLIN, 0}};
        if (poll(pf, 2, 250) <= 0) continue;
        for (int i = 0; i < 2; i++) {
            if (!(pf[i].revents & POLLIN)) continue;
            unsigned char q[1500];
            struct sockaddr_storage from;
            socklen_t fl = sizeof from;
            int n = recvfrom(pf[i].fd, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
            if (n > 0) answer(pf[i].fd, q, n, (struct sockaddr *)&from, fl);
        }
    }
    announce(0);                                        /* goodbye */
    return 0;
}
