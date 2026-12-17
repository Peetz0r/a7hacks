/* capture - a read-only snapshot of what the helper looks at on the camera, for the tests in native/test (run.py
 * builds a fake camera from it). Static, musl (zig cc, see run.py --help). Writes OUT (a pack file, below) and
 * changes nothing on the camera: it only reads /proc and /dev/mem.
 *
 * Into the pack:
 *  - every process's cmdline, maps, comm and exe link, and its open files (fd links, fdinfo);
 *  - the camera UI's (the process that maps libObj.so) pagemap for all its mappings, and the RAM pages present in
 *    them (zero pages only as a mark), with the /dev/stream ones it maps (the OSD pair: their file offset is the
 *    physical address) as physical ranges;
 *  - the physical ranges given with --phys (registers, av-cam, the live view buffers);
 *  - a few text files: /proc/mounts, /proc/udm/udate, /proc/cpuinfo.
 * Pack format (little endian): "A7CAP1\n\0", then records, each a u32 type and its data:
 *   1 page:    u32 pa, 4096 bytes          2 zero page: u32 pa
 *   3 pagemap: u32 pid, u32 vpn, u32 n, n x 8 bytes
 *   4 file:    u32 name length, name, u32 length, bytes      5 link: the same, the bytes being the link's target
 *   6 end
 * The pages of the UI are read while it runs, so the snapshot isn't one instant (it doesn't need to be). */
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define RAM_LO 0x80000000u
#define RAM_SIZE 0x40000000u

static FILE *out;
static unsigned long long total, limit = 90ull << 20;
static unsigned npages, nzero, nmaps;
static int memfd = -1;

static void put(const void *p, size_t n) {
    if (fwrite(p, 1, n, out) != n) { fprintf(stderr, "capture: write failed\n"); exit(2); }
    total += n;
    if (total > limit) { fprintf(stderr, "capture: over the limit (%llu MB), stopped\n", limit >> 20); exit(3); }
}
static void put32(uint32_t v) { put(&v, 4); }
static void putblob(uint32_t type, const char *name, const void *p, uint32_t n) {
    put32(type); put32(strlen(name)); put(name, strlen(name)); put32(n); put(p, n);
}
static void putfile(const char *path) {
    static char buf[1 << 20];
    int f = open(path, O_RDONLY);
    if (f < 0) return;
    size_t n = 0; ssize_t r;
    while (n < sizeof buf && (r = read(f, buf + n, sizeof buf - n)) > 0) n += r;
    close(f);
    putblob(4, path, buf, n);
}
/* one physical page, if it is in RAM or a register page asked for */
static void putpage(uint32_t pa, int any) {
    static uint8_t pg[4096];
    if (!any && pa - RAM_LO >= RAM_SIZE) return;
    if (pa - RAM_LO < RAM_SIZE) {
        if (pread(memfd, pg, 4096, (off_t)pa) != 4096) { fprintf(stderr, "capture: can't read %08x\n", pa); return; }
    } else {                                      /* registers: /dev/mem only maps them; read word by word */
        void *m = mmap(0, 4096, PROT_READ, MAP_SHARED, memfd, (off_t)pa);
        if (m == MAP_FAILED) { fprintf(stderr, "capture: can't map %08x\n", pa); return; }
        for (int i = 0; i < 1024; i++) ((uint32_t *)pg)[i] = ((const volatile uint32_t *)m)[i];
        munmap(m, 4096);
    }
    int z = 1;
    for (int i = 0; i < 4096; i++) if (pg[i]) { z = 0; break; }
    if (z) { put32(2); put32(pa); nzero++; }
    else { put32(1); put32(pa); put(pg, 4096); npages++; }
}
/* the physical pages already in the pack (a bit per page of the 4 GB), so each goes in once */
static uint8_t seen[1 << 17];
static void putonce(uint32_t pa, int any) {
    uint32_t p = pa >> 12;
    if (seen[p >> 3] & (1 << (p & 7))) return;
    seen[p >> 3] |= 1 << (p & 7);
    putpage(pa & ~4095u, any);
}

static int isui(int pid) {
    char path[64], line[512]; snprintf(path, sizeof path, "/proc/%d/maps", pid);
    FILE *f = fopen(path, "r"); if (!f) return 0;
    int r = 0;
    while (fgets(line, sizeof line, f)) if (strstr(line, "/libObj.so")) { r = 1; break; }
    fclose(f);
    return r;
}
static void ui(int pid) {
    char path[64], line[512]; snprintf(path, sizeof path, "/proc/%d/maps", pid);
    snprintf(line, sizeof line, "/proc/%d/pagemap", pid);
    int pm = open(line, O_RDONLY);
    FILE *f = fopen(path, "r");
    if (pm < 0 || !f) { fprintf(stderr, "capture: can't read the UI's pagemap or maps\n"); exit(2); }
    static uint64_t e[4096];
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi, off; char perms[8];
        if (sscanf(line, "%lx-%lx %7s %lx", &lo, &hi, perms, &off) != 4) continue;
        if (strstr(line, "/dev/stream")) {           /* the physical address is the offset */
            if (hi - lo <= (2u << 20)) for (unsigned long a = 0; a < hi - lo; a += 4096) putonce((uint32_t)(off + a), 0);
            continue;
        }
        nmaps++;
        for (unsigned long vpn = lo >> 12; vpn < hi >> 12; ) {
            uint32_t n = (hi >> 12) - vpn; if (n > 4096) n = 4096;
            if (pread(pm, e, n * 8, (off_t)vpn * 8) != (ssize_t)(n * 8)) break;
            put32(3); put32(pid); put32(vpn); put32(n); put(e, n * 8);
            for (uint32_t i = 0; i < n; i++)
                if (e[i] >> 63) {
                    uint64_t pfn = e[i] & ((1ull << 55) - 1);
                    if (pfn < 0x100000) putonce((uint32_t)pfn << 12, 0);
                }
            vpn += n;
        }
    }
    fclose(f); close(pm);
}

int main(int argc, char **argv) {
    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        printf("Usage: capture OUT [--phys START:LEN ...] [--limit MB]\n"
               "  A read-only snapshot for native/test: every process's cmdline, maps, comm, exe and fd links; the camera\n"
               "  UI's pagemap and RAM pages (and the OSD buffers it maps from /dev/stream); the physical ranges\n"
               "  given (hex, e.g. f3441000:1000); /proc/mounts, /proc/udm/udate, /proc/cpuinfo. Written to OUT, at\n"
               "  most --limit MB (default 90). See the top of native/test/capture.c for the format.\n"
               "This help text was written by an LLM\n");
        return argc < 2;
    }
    for (int i = 2; i < argc; i++) if (!strcmp(argv[i], "--limit") && i + 1 < argc) limit = strtoull(argv[++i], 0, 10) << 20;
    memfd = open("/dev/mem", O_RDONLY | O_SYNC);
    if (memfd < 0) { fprintf(stderr, "capture: can't open /dev/mem\n"); return 2; }
    out = fopen(argv[1], "w");
    if (!out) { fprintf(stderr, "capture: can't write %s\n", argv[1]); return 2; }
    put("A7CAP1\n", 8);
    putfile("/proc/mounts"); putfile("/proc/udm/udate"); putfile("/proc/cpuinfo");
    DIR *d = opendir("/proc");
    struct dirent *de; int uipid = 0;
    while ((de = readdir(d))) {
        int pid = atoi(de->d_name);
        if (pid <= 0 || pid == getpid()) continue;
        char path[64], link[512];
        static const char *const names[] = {"cmdline", "maps", "comm"};
        for (int k = 0; k < 3; k++) { snprintf(path, sizeof path, "/proc/%d/%s", pid, names[k]); putfile(path); }
        snprintf(path, sizeof path, "/proc/%d/exe", pid);
        ssize_t n = readlink(path, link, sizeof link);
        if (n > 0) putblob(5, path, link, n);
        snprintf(path, sizeof path, "/proc/%d/fd", pid);    /* the open files' links (findwindows reads them) */
        DIR *fd = opendir(path);
        struct dirent *fe;
        while (fd && (fe = readdir(fd))) {
            if (fe->d_name[0] == '.') continue;
            char fp[96]; snprintf(fp, sizeof fp, "/proc/%d/fd/%s", pid, fe->d_name);
            ssize_t m = readlink(fp, link, sizeof link);
            if (m > 0) putblob(5, fp, link, m);
            snprintf(fp, sizeof fp, "/proc/%d/fdinfo/%s", pid, fe->d_name);   /* pos: the read position */
            putfile(fp);
        }
        if (fd) closedir(fd);
        if (!uipid && isui(pid)) uipid = pid;
    }
    closedir(d);
    if (!uipid) { fprintf(stderr, "capture: no camera UI (nothing maps libObj.so)\n"); return 2; }
    ui(uipid);
    for (int i = 2; i < argc; i++) {
        unsigned long s, l;
        if (!strcmp(argv[i], "--phys") && i + 1 < argc && sscanf(argv[++i], "%lx:%lx", &s, &l) == 2)
            for (unsigned long a = 0; a < l; a += 4096) putonce((uint32_t)(s + a), 1);
    }
    put32(6);
    if (fclose(out)) { fprintf(stderr, "capture: write failed\n"); return 2; }
    printf("capture: UI pid %d, %u mappings, %u pages, %u zero pages, %llu bytes\n", uipid, nmaps, npages, nzero, total);
    return 0;
}
