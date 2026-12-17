/* uxclz.h: Sony's LZ77 (uxclz.c): its ways of packing and its functions, for the helper and for gen.py's
 * standalone build (-DUXCLZ_MAIN). */
#ifndef UXCLZ_H
#define UXCLZ_H
#define LZ_CHEAPEST 0
#define LZ_QUICK 1
#define LZ_MEDIUM 2
int lz_decode(const unsigned char *src, int n, unsigned char *dst, int cap);
int lz_encode(const unsigned char *s, int n, unsigned char *dst, int how);
#endif
