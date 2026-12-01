/*
 * simimod - libxmp's samples in PSRAM (see psstore.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include "psstore.h"

#define FIRST 256	/* room before the first sample: the mixer may ask a little before one */

static ps_dev_t dev;
static int have;
static uint32_t next = FIRST, kept, blk_at, blk_end;
static int in_blk;

void psstore_begin(const ps_dev_t *d)
{
	dev = *d;
	have = 1;
	next = FIRST;
	kept = 0;
	in_blk = 0;
}

void *psstore_open(int len)
{
	uint32_t at = (next + 7) & ~7u;
	if (!have || len <= 0 || in_blk || at + (uint32_t)len + 16 > dev.size)
		return NULL;
	blk_at = at;
	blk_end = at;
	in_blk = 1;
	return (void *)(dev.base + at);
}

int psstore_write(const void *p, int n)
{
	if (!in_blk)
		return -1;
	dev.write(blk_end, p, (uint32_t)n);
	blk_end += (uint32_t)n;
	return 0;
}

int psstore_close(void)
{
	if (!in_blk)
		return -1;
	in_blk = 0;
	next = blk_end;
	return 0;
}

void *psstore_put(const void *block, int len)
{
	void *at;
	if (!have)
		return NULL;
	if ((uint32_t)len <= dev.keep_small && kept + (uint32_t)len <= dev.ram_budget) {
		kept += (uint32_t)len;
		return NULL;	/* stays in RAM */
	}
	at = psstore_open(len);
	if (!at)
		return NULL;
	psstore_write(block, len);
	psstore_close();
	return at;
}

int psstore_owns(const void *p)
{
	uintptr_t a = (uintptr_t)p;
	return have && a >= dev.base && a < dev.base + dev.size;
}

void psstore_fetch(const void *src, void *dst, int n)
{
	uintptr_t a = (uintptr_t)src;
	if (a < dev.base) {	/* (cannot happen: FIRST) */
		memset(dst, 0, (size_t)n);
		return;
	}
	dev.read((uint32_t)(a - dev.base), dst, (uint32_t)n);
}

uint32_t psstore_used(void) { return next > FIRST ? next - FIRST : 0; }
uint32_t psstore_in_ram(void) { return kept; }
