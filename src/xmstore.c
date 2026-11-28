/*
 * simimod - libxmp's samples in spare flash (see xmstore.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include "xmstore.h"

static xms_dev_t dev;
static int have_dev;
static uint32_t cur;		/* next free offset */
static int writing, failed, stopped;
static uint8_t *sbuf;		/* the sector being written */
static uint32_t sbuf_off;	/* its offset */
static uint32_t written;
static uint32_t blk_pos;	/* where the block being stored is up to */
static int in_blk;

void xmstore_begin(const xms_dev_t *d)
{
	dev = *d;
	have_dev = 1;
	cur = 0;
	writing = failed = stopped = 0;
	written = 0;
	in_blk = 0;
	free(sbuf);
	sbuf = NULL;
}

static int flush(void)
{
	if (dev.erase(sbuf_off) || dev.program(sbuf_off, sbuf))
		return -1;
	written += XMS_SECTOR;
	return 0;
}

/* bytes into the sector buffer, writing each sector as it fills */
static int emit(const uint8_t *p, uint32_t n, uint32_t at)
{
	while (n) {
		uint32_t in = at - sbuf_off, k = XMS_SECTOR - in;
		if (k > n)
			k = n;
		memcpy(sbuf + in, p, k);
		p += k;
		at += k;
		n -= k;
		if (at - sbuf_off == XMS_SECTOR) {
			if (flush())
				return -1;
			sbuf_off += XMS_SECTOR;
			memset(sbuf, 0xff, XMS_SECTOR);
		}
	}
	return 0;
}

void *xmstore_open(int len)
{
	uint32_t at;
	if (!have_dev || failed || stopped || len <= 0 || in_blk)
		return NULL;
	at = (cur + 7) & ~7u;
	if (at + (uint32_t)len > dev.cap)
		return NULL;	/* no room: this one stays in RAM */
	if (writing && at > cur) {	/* the alignment gap */
		static const uint8_t z[8];
		if (emit(z, at - cur, cur)) {
			failed = 1;
			return NULL;
		}
	}
	cur = at;
	blk_pos = at;
	in_blk = 1;
	return (void *)(dev.base + at);
}

int xmstore_write(const void *p, int n)
{
	if (!in_blk || failed)
		return -1;
	if (!writing) {
		if (!memcmp(dev.base + blk_pos, p, (size_t)n)) {
			blk_pos += (uint32_t)n;
			return 0;
		}
		/* different from here on: write, keeping what is before this
		 * in the sector (it matched) */
		sbuf = malloc(XMS_SECTOR);
		if (!sbuf) {
			failed = 1;
			return -1;
		}
		writing = 1;
		sbuf_off = blk_pos & ~(XMS_SECTOR - 1);
		memset(sbuf, 0xff, XMS_SECTOR);
		memcpy(sbuf, dev.base + sbuf_off, blk_pos - sbuf_off);
	}
	if (emit(p, (uint32_t)n, blk_pos)) {
		failed = 1;
		return -1;
	}
	blk_pos += (uint32_t)n;
	return 0;
}

int xmstore_close(void)
{
	if (!in_blk)
		return -1;
	in_blk = 0;
	cur = blk_pos;
	if (dev.progress && dev.progress(cur, writing))
		stopped = 1;
	return failed ? -1 : 0;
}

void *xmstore_put(const void *block, int len)
{
	void *at = xmstore_open(len);
	if (!at)
		return NULL;
	if (xmstore_write(block, len) | xmstore_close())
		return NULL;
	return at;
}

int xmstore_end(void)
{
	int r = failed || stopped || in_blk ? -1 : 0;
	in_blk = 0;
	if (writing && !failed && cur > sbuf_off && flush())
		r = -1;
	free(sbuf);
	sbuf = NULL;
	writing = 0;
	return r;
}

int xmstore_owns(const void *p)
{
	const uint8_t *b = p;
	return have_dev && b >= dev.base && b < dev.base + dev.cap;
}

uint32_t xmstore_used(void) { return cur; }
uint32_t xmstore_written(void) { return written; }
