/*
 * simimod - libxmp's samples kept in spare flash instead of RAM
 *
 * While a module loads, each sample libxmp has made (unpacked,
 * converted, with its guard bytes) is handed to xmstore_put, which puts
 * it at the next place in the store and returns where.  Before writing,
 * it compares: if the store already holds those bytes there (the same
 * module as last time) nothing is written, so the second load of a
 * module is quick and the flash is not worn.  From the first difference
 * on it writes, a sector at a time (the start of that sector is kept).
 *
 * The device is a sector-erasable area read through memory (the flash,
 * through XIP).  Licence: 0BSD (see COPYING).
 */
#ifndef SM_XMSTORE_H
#define SM_XMSTORE_H
#include <stdint.h>

#define XMS_SECTOR 4096u

typedef struct xms_dev {
	const uint8_t *base;	/* the area, readable */
	uint32_t cap;		/* its size, whole sectors */
	int (*erase)(uint32_t off);			/* 0 ok */
	int (*program)(uint32_t off, const uint8_t *sector);	/* a whole sector, after erase */
	int (*progress)(uint32_t done, int writing);	/* non-zero stops */
} xms_dev_t;

void xmstore_begin(const xms_dev_t *dev);
/* the stored copy of block, or NULL (no room, stopped, or failed) */
void *xmstore_put(const void *block, int len);
/* or in pieces: open says where the block will be, write adds to it,
 * close finishes it (0 ok) */
void *xmstore_open(int len);
int xmstore_write(const void *p, int n);
int xmstore_close(void);
/* finish writing: 0 ok, else the store's content is not to be trusted */
int xmstore_end(void);
int xmstore_owns(const void *p);
uint32_t xmstore_used(void);
uint32_t xmstore_written(void);

#endif
