/* uipc.c: Sony's OSAL message queues, through /dev/uipc (the kernel side of libosal_uipc.so: Sony's processes and
 * av-cam send each other messages this way), and Darwin's adjust requests over them. Used by the charge loop
 * (charge.c: the input service's USB jack messages, the charger's setting) and the hardware monitor (monitor.c:
 * peeks of Darwin's battery readings). Darwin, the power microcontroller, runs an adjust request only when its
 * step differs from the one before (see udarwin), so each process keeps a range of its own in dstep. */
#include "a7hacks.h"

static int ufd = -1;
static u32 umap, ulen;
long uio(u32 cmd, void *a) {                    /* libosal_uipc retries while the driver says -1021 */
    long r = -1021;
    for (int i = 0; i < 100 && (r = sc(SYS_IOCTL, ufd, (long)cmd, (long)a, 0, 0)) == -1021; i++) {}
    return r;
}
int uopen(void) {
    ufd = sc(SYS_OPEN, (long)"/dev/uipc", 2, 0, 0, 0);
    if (ufd < 0) return -1;
    u32 info[4] = {0, 0, 0, 0}, a[2] = {0, (u32)info};
    if (uio(0x80000010u, a) || !info[0] || info[0] > 0x4000000u) return -1;
    long m = sc6(SYS_MMAP2, 0, info[0], 3, 1, ufd, 0);
    if ((unsigned long)m >= 0xfffff000ul) return -1;
    umap = (u32)m; ulen = info[0];
    return 0;
}
/* a message of N bytes on queue Q (also its pool), with SENDER in the word before it; 0 if none */
u8 *ualloc(u32 q, u32 sender, u32 n) {
    u8 *msg = 0; u32 va[3] = {(u32)&msg, n, 0}, vb[2] = {q, (u32)va};
    if (uio(0x8000000au, vb) || !msg) return 0;
    if ((u32)msg < umap + 16 || (u32)msg + n > umap + ulen) return 0;       /* not where it should be: not touched */
    *(volatile u32 *)(msg - 4) = sender;
    for (u32 i = 0; i < n; i++) msg[i] = 0;
    return msg;
}
void ufree(u32 q, u8 *msg) { u32 fb[2] = {q, (u32)msg}; uio(0x8000000bu, fb); }

/* one adjust request to Darwin, as adjstctl.elf would send it (block 0x0d20): 0x140 bytes {01 01 step16 len32 0040 ..
 * block16@0x18 code16@0x1a data@0x1c} to Darwin's queue, synchronously; the reply comes back in the same buffer {mode,
 * res, ..}. CODE with N data bytes; the reply's data (8 bytes) to REPLY; its res (1 = done), or -1. Each request
 * takes the next step (dstep). */
u32 dstep;
int udarwin(u32 code, const u8 *d, int n, u8 *reply) {
    u8 *m = ualloc(DQ, DSENDER, 0x140);
    if (!m) return -1;
    if (++dstep == 0xffff) dstep = 1;               /* (0xffff: Darwin's "none yet") */
    m[0] = m[1] = 1; m[2] = (u8)dstep; m[3] = (u8)(dstep >> 8); wr32(m + 4, (u32)n + 4);
    m[8] = 0x40; m[0x18] = 0x20; m[0x19] = 0x0d; m[0x1a] = (u8)code; m[0x1b] = (u8)(code >> 8);
    for (int i = 0; i < n; i++) m[0x1c + i] = d[i];
    u32 sy[3] = {(u32)m, 0, 0}, sa[2] = {DQ, (u32)sy};
    long r = uio(0x80000005u, sa);                  /* synchronous: the answer is in the same buffer */
    int res = r ? -1 : m[1];
    if (!r && reply) for (int i = 0; i < 8; i++) reply[i] = m[0x10 + i];
    ufree(DQ, m);
    return res;
}
/* Darwin's RAM: the 32-bit word at A (adjust command 0xce, peek) to V; 1 if done */
int dpeek(u32 a, u32 *v) {
    u8 p[4], r[8];
    wr32(p, a);
    if (udarwin(0x00ce, p, 4, r) != 1) return 0;
    *v = rd32(r);
    return 1;
}
