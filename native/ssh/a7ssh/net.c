/* net.c: the interface: flags, addresses, nl80211 (see a7ssh.c). */
#include "a7ssh.h"

/* ---- the interface ---- */
int ifflags(int set, int clear) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct ifreq r;
    memset(&r, 0, sizeof r);
    strcpy(r.ifr_name, IFACE);
    int f = ioctl(s, SIOCGIFFLAGS, &r) ? -1 : r.ifr_flags;
    if (f >= 0 && (set || clear)) {
        r.ifr_flags = (f | set) & ~clear;
        if (ioctl(s, SIOCSIFFLAGS, &r)) f = -1;
    }
    close(s);
    return f;
}
int ipv4(char *out, size_t n) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
    struct ifreq r;
    memset(&r, 0, sizeof r);
    strcpy(r.ifr_name, IFACE);
    int ok = !ioctl(s, SIOCGIFADDR, &r);
    close(s);
    if (ok) inet_ntop(AF_INET, &((struct sockaddr_in *)&r.ifr_addr)->sin_addr, out, n);
    return ok;
}
/* the interface's global IPv6 address, if any (/proc/net/if_inet6: scope 00) */
int ipv6(char *out, size_t n) {
    FILE *f = fopen("/proc/net/if_inet6", "r");
    if (!f) return 0;
    char hex[33], dev[20];
    unsigned idx, plen, scope, fl;
    int ok = 0;
    while (fscanf(f, "%32s %x %x %x %x %19s", hex, &idx, &plen, &scope, &fl, dev) == 6)
        if (!strcmp(dev, IFACE) && scope == 0) {
            unsigned char a[16];
            for (int i = 0; i < 16; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); a[i] = v; }
            inet_ntop(AF_INET6, a, out, n);
            ok = 1;
            break;
        }
    fclose(f);
    return ok;
}

/* nl80211 over generic netlink, for what Sony does through its iw.so right after loading the driver (startWlan):
 * "iw dev ath0 interface add ath1 type managed" and "iw ath0/ath1 set power_save off". With power saving on, the
 * camera answers pings in ~180 ms instead of a few. ath1 matters for Sony's stopWlan (see sony.c): it deletes
 * ath1 before ath0 and gives up with "Software Error" if ath1 isn't there. */
#define GENL_ID_CTRL 16
#define CTRL_CMD_GETFAMILY 3
#define CTRL_ATTR_FAMILY_ID 1
#define CTRL_ATTR_FAMILY_NAME 2
#define NL80211_CMD_NEW_INTERFACE 7
#define NL80211_CMD_SET_POWER_SAVE 61
#define NL80211_ATTR_IFINDEX 3
#define NL80211_ATTR_IFNAME 4
#define NL80211_ATTR_IFTYPE 5
#define NL80211_ATTR_PS_STATE 93
#define NL80211_IFTYPE_STATION 2
#define NL80211_PS_DISABLED 0
struct genlmsghdr_ { uint8_t cmd, version; uint16_t reserved; };
static int nlattr(char *buf, int off, int type, const void *data, int len) {
    struct nlattr *a = (struct nlattr *)(buf + off);
    a->nla_type = type;
    a->nla_len = NLA_HDRLEN + len;
    memcpy(buf + off + NLA_HDRLEN, data, len);
    return off + NLA_ALIGN(a->nla_len);
}
/* sends a generic netlink request, returns the first answer's payload length (or -1) in buf */
static int genl(int s, int family, int cmd, char *buf, int len) {
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    h->nlmsg_len = len; h->nlmsg_type = family; h->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK; h->nlmsg_seq = time(0); h->nlmsg_pid = 0;
    struct genlmsghdr_ *g = (struct genlmsghdr_ *)NLMSG_DATA(h);
    g->cmd = cmd; g->version = 1; g->reserved = 0;
    if (send(s, buf, len, 0) != len) return -1;
    int n = recv(s, buf, 4096, 0);
    return n < (int)sizeof *h ? -1 : n;
}
#define GENL_HDR (NLMSG_HDRLEN + (int)sizeof(struct genlmsghdr_))
/* a generic netlink socket (2 s receive timeout) and nl80211's family id in *FAMILY; -1 if either fails */
static int nl80211(int *family) {
    int s = socket(AF_NETLINK, SOCK_RAW, 16 /* NETLINK_GENERIC */);
    if (s < 0) return -1;
    struct timeval tv = {2, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char buf[4096];
    memset(buf, 0, sizeof buf);
    int len = nlattr(buf, GENL_HDR, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
    int n = genl(s, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, buf, len);
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    *family = -1;
    if (n > 0 && h->nlmsg_type == GENL_ID_CTRL)
        for (int off = GENL_HDR; off + NLA_HDRLEN <= (int)h->nlmsg_len; ) {
            struct nlattr *a = (struct nlattr *)(buf + off);
            if (a->nla_len < NLA_HDRLEN) break;
            if (a->nla_type == CTRL_ATTR_FAMILY_ID) { *family = *(uint16_t *)(buf + off + NLA_HDRLEN); break; }
            off += NLA_ALIGN(a->nla_len);
        }
    if (*family > 0) return s;
    close(s);
    return -1;
}
/* IFNAME's power saving off: 0, or the kernel's -errno, or -1 */
int powersave_off(const char *ifname) {
    unsigned idx = if_nametoindex(ifname);
    int family, s = idx ? nl80211(&family) : -1, r = -1;
    if (s < 0) return -1;
    char buf[4096];
    uint32_t ps = NL80211_PS_DISABLED;
    memset(buf, 0, sizeof buf);
    int len = nlattr(buf, GENL_HDR, NL80211_ATTR_IFINDEX, &idx, 4);
    len = nlattr(buf, len, NL80211_ATTR_PS_STATE, &ps, 4);
    int n = genl(s, family, NL80211_CMD_SET_POWER_SAVE, buf, len);
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    if (n > 0 && h->nlmsg_type == NLMSG_ERROR) r = ((struct nlmsgerr *)NLMSG_DATA(h))->error;
    close(s);
    return r;
}
/* a station interface NAME on PARENT's radio ("iw dev PARENT interface add NAME type managed"): 0 once NAME
 * exists, -1 if it doesn't (the kernel answers with the new interface, or with an error) */
int addiface(const char *parent, const char *name) {
    unsigned idx = if_nametoindex(parent);
    int family, s = idx ? nl80211(&family) : -1;
    if (s < 0) return -1;
    char buf[4096];
    uint32_t type = NL80211_IFTYPE_STATION;
    memset(buf, 0, sizeof buf);
    int len = nlattr(buf, GENL_HDR, NL80211_ATTR_IFINDEX, &idx, 4);
    len = nlattr(buf, len, NL80211_ATTR_IFNAME, name, strlen(name) + 1);
    len = nlattr(buf, len, NL80211_ATTR_IFTYPE, &type, 4);
    genl(s, family, NL80211_CMD_NEW_INTERFACE, buf, len);
    close(s);
    return if_nametoindex(name) ? 0 : -1;
}
