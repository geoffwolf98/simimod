/*
 * simimod - MD5 (RFC 1321), for matching SID files with HVSC's
 * Songlengths.md5 and for checking copies on the card
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_MD5_H
#define SM_MD5_H
#include <stdint.h>
#include <stddef.h>

typedef struct md5 {
	uint32_t h[4];
	uint64_t len;
	uint8_t buf[64];
} md5_t;

void md5_init(md5_t *m);
void md5_add(md5_t *m, const void *data, size_t n);
void md5_done(md5_t *m, uint8_t out[16]);
/* 32 lower case hex digits and a 0 */
void md5_hex(const uint8_t d[16], char out[33]);

#endif
