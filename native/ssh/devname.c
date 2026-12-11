/* liba7devname - prints the camera's device name (MENU > Wireless > Edit Device Name) for liba7ssh, which makes
 * its host name from it. The name is in Sony's live settings store, property 0x13e0000 (empty until it has been
 * edited; then the camera goes by its model name, 0x3e0005, read only), read with libbackup.so's Backup_read.
 * Unlike the rest of native/ssh this is a dynamic program for the camera's own glibc 2.11 (zig cc -target
 * arm-linux-gnueabi.2.11), because it calls Sony's libraries; it opens them at run time (libbackup.so needs
 * libosal_uipc.so's symbols, so that one first and global), so building it needs no firmware files.
 * Nothing is written. Exit status 1 and a message on stderr when the name can't be read.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define DEVICE_NAME 0x13e0000
#define MODEL_NAME 0x3e0005

static int (*get_datasize)(int);
static int (*backup_read)(int, void *);

static int name(int id, char *out, int n) {
    int size = get_datasize(id);
    char b[256] = {0};
    if (size <= 0 || size >= (int)sizeof b || backup_read(id, b) < 0) return -1;
    snprintf(out, n, "%s", b);
    return out[0] ? 0 : -1;
}

int main(int argc, char **argv) {
    if (argc > 1) {
        fputs("usage: liba7devname.so\n"
              "Prints the camera's device name (Edit Device Name), or its model name when none was set, from\n"
              "Sony's settings store (libbackup.so, properties 0x13e0000 and 0x3e0005). Reads only.\n"
              "\n"
              "This help text was written by an LLM\n", strcmp(argv[1], "--help") ? stderr : stdout);
        return strcmp(argv[1], "--help") ? 2 : 0;
    }
    void *h = dlopen("libosal_uipc.so", RTLD_NOW | RTLD_GLOBAL);
    if (h) h = dlopen("libbackup.so", RTLD_NOW);
    if (h) {
        get_datasize = (int (*)(int))dlsym(h, "Backup_get_datasize");
        backup_read = (int (*)(int, void *))dlsym(h, "Backup_read");
    }
    if (!get_datasize || !backup_read) { fprintf(stderr, "liba7devname: %s\n", dlerror()); return 1; }
    char out[256];
    if (name(DEVICE_NAME, out, sizeof out) && name(MODEL_NAME, out, sizeof out)) {
        fputs("liba7devname: no name in the settings store\n", stderr);
        return 1;
    }
    puts(out);
    return 0;
}
