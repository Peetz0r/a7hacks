/* onecpu.c: linked into every static musl binary built with zig (the helpers, a7ssh, Dropbear, sftp-server, BusyBox).
 *
 * zig 0.16's libc has its own malloc (lib/c/malloc.zig, on std.heap.SmpAllocator), not musl's. That one keeps a free
 * list per size class in each of cpu_count slots; when the current slot's list is empty it looks in one other slot
 * only, then maps a fresh 64 KB slab and stays on the slot it moved to. Blocks freed into the slots it moved away
 * from mostly never come back into use, so a long-running single-threaded loop grows without end: a7ssh's loop did
 * ~25 MB an hour on the camera's 4 cores (2026-12-19; readfile's realloc doubling through several size classes),
 * until the camera ran out of RAM. With cpu_count 1 there is a single slot and nothing gets stranded.
 *
 * cpu_count is the number of CPUs in the affinity mask, read once, at the first malloc. So before main: the process
 * pinned to one CPU of its mask, one malloc, the mask back as it was (the program and its children still run on
 * every core). The volatile pointer keeps the compiler from dropping the malloc/free pair. If a newer zig reads the
 * count differently, this stops working silently: watch a loop's VmRSS after a zig update.
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdlib.h>

__attribute__((constructor)) static void onecpu(void) {
    cpu_set_t all, one;
    if (sched_getaffinity(0, sizeof all, &all)) return;
    int cpu = 0;
    while (cpu < CPU_SETSIZE && !CPU_ISSET(cpu, &all)) cpu++;
    if (cpu == CPU_SETSIZE) return;
    CPU_ZERO(&one);
    CPU_SET(cpu, &one);
    if (sched_setaffinity(0, sizeof one, &one)) return;
    void *volatile p = malloc(1);
    free(p);
    sched_setaffinity(0, sizeof all, &all);
}
