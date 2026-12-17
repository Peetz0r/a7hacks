/* chip.c: the Wi-Fi chip (power, through /dev/gpio) and its drivers (see a7ssh.c). */
#include "a7ssh.h"

/* ---- the chip: /dev/gpio (Sony's libWlanResource, setPortToStartWlan_Stamina / setPortToStopWlan_Stamina) ---- */
struct gpio { uint32_t zero; uint8_t port, p1[3]; uint8_t pin, p2[3]; uint32_t mode; };
#define GPIO_SET 0xc0104702
static const int sdio[6] = {4, 5, 0, 1, 2, 3};   /* port 3: the SDIO lines, channel 1 */
static int gpio(int fd, int port, int pin, int mode) {
    struct gpio g;
    memset(&g, 0, sizeof g);
    g.port = port; g.pin = pin; g.mode = mode;
    return ioctl(fd, GPIO_SET, &g);
}
/* Sony waits 10000 + 1000 units of its timer before the pins and 3000 before the power pin, 1000 when switching
 * off: microseconds, by all appearances (the first tests waited that many milliseconds; nothing changed). Here
 * ten times the microseconds.
 * The power pin (port 1, pin 4) is what Sony's backup store says for this camera (0x00f90365, 0x00f90366). */
int poweron(void) {
    int fd = open("/dev/gpio", O_RDWR);
    if (fd < 0) return -1;
    int r = 0;
    msleep(110);
    for (int i = 0; i < 6 && !r; i++) r = gpio(fd, 3, sdio[i], i ? 6 : 0xa);
    if (!r) { msleep(30); r = gpio(fd, 1, 4, 9); }
    close(fd);
    return r;
}
int poweroff(void) {
    int fd = open("/dev/gpio", O_RDWR);
    if (fd < 0) return -1;
    int r = 0;
    for (int i = 0; i < 6; i++) r |= gpio(fd, 3, sdio[i], 5);
    msleep(10);
    r |= gpio(fd, 1, 4, 0x11);
    for (int i = 0; i < 6; i++) r |= gpio(fd, 3, sdio[i], 5);
    close(fd);
    return r;
}

/* ---- the drivers ---- */
const char *const mods[] = {"cfg80211", "mmc_core", "mmcioWrapper", "ath6kl_sdio"};
int loaded(const char *name) {
    char *m = readfile("/proc/modules", 0);
    int r = 0;
    if (m) {
        size_t n = strlen(name);
        for (char *l = m; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
            if (!strncmp(l, name, n) && l[n] == ' ') { r = 1; break; }
        free(m);
    }
    return r;
}
int insmod(const char *name, const char *params) {
    char path[128];
    snprintf(path, sizeof path, KMOD "%s.ko", name);
    size_t n;
    char *b = readfile(path, &n);
    if (!b) return -1;
    int r = syscall(SYS_init_module, b, n, params);
    free(b);
    return r;
}
int rmmod(const char *name) { return loaded(name) ? syscall(SYS_delete_module, name, O_NONBLOCK) : 0; }
