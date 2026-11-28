/*
 * simimod - SID tune lengths with a cache on the card (see lencache.h)
 *
 * Cache file: "SMLC", version 1, the list's size and date, the number of
 * records (all little-endian 32 bit), then records of
 *     md5[16], n (16 bit), n lengths in ms (32 bit)
 * n = 0 means "not in the list" (so it is not looked for again).
 * Licence: 0BSD (see COPYING).
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "zw.h"
#include "ff.h"
#include "store.h"
#include "lencache.h"

static const char *const db_names[] = {
	"/SIMIMOD/Songlengths.md5", "/Songlengths.md5", "/SIMIMOD/SONGLEN.MD5", "/SONGLEN.MD5",
};

#define HDR 20
#define CACHE_MAX_BYTES (LENCACHE_MAX * 40u + HDR)

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

/* the cache in memory */
typedef struct {
	uint8_t *buf;
	uint32_t len, cap, count;
} cache_t;

/* the record for md5 in the cache: its offset, or -1 */
static int32_t cache_find(const cache_t *c, const uint8_t md5[16])
{
	uint32_t off = HDR, i;
	for (i = 0; i < c->count && off + 18 <= c->len; ++i) {
		uint32_t n = (uint32_t)(c->buf[off + 16] | c->buf[off + 17] << 8);
		if (!memcmp(c->buf + off, md5, 16))
			return (int32_t)off;
		off += 18 + 4 * n;
	}
	return -1;
}

static int cache_add(cache_t *c, const uint8_t md5[16], const uint32_t *ms, uint32_t n)
{
	uint32_t need = 18 + 4 * n, i;
	if (c->len + need > c->cap) {
		uint32_t cap = c->cap * 2 > c->len + need ? c->cap * 2 : c->len + need + 4096;
		uint8_t *b = realloc(c->buf, cap);
		if (!b)
			return -1;
		c->buf = b;
		c->cap = cap;
	}
	memcpy(c->buf + c->len, md5, 16);
	c->buf[c->len + 16] = (uint8_t)n;
	c->buf[c->len + 17] = (uint8_t)(n >> 8);
	for (i = 0; i < n; ++i)
		wr32(c->buf + c->len + 18 + 4 * i, ms[i]);
	c->len += need;
	c->count++;
	return 0;
}

/* drop the oldest records past LENCACHE_MAX */
static void cache_trim(cache_t *c)
{
	uint32_t off = HDR, drop;
	if (c->count <= LENCACHE_MAX)
		return;
	drop = c->count - LENCACHE_MAX;
	while (drop-- && off + 18 <= c->len) {
		uint32_t n = (uint32_t)(c->buf[off + 16] | c->buf[off + 17] << 8);
		off += 18 + 4 * n;
		c->count--;
	}
	memmove(c->buf + HDR, c->buf + off, c->len - off);
	c->len -= off - HDR;
}

typedef struct { FIL f; } dbf_t;

static int db_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
	dbf_t *d = ctx;
	UINT got;
	if (f_tell(&d->f) != off && f_lseek(&d->f, off) != FR_OK)
		return -1;
	return f_read(&d->f, buf, len, &got) != FR_OK || got != len;
}

static FILINFO fi;	/* static: see store.c */
static dbf_t d;

int lencache_lookup(sl_want_t *w, int n, sl_progress_fn prog, void *pctx, char *note, size_t notelen)
{
	const char *db = NULL;
	cache_t c = { 0 };
	uint32_t dbdate, sz;
	sl_want_t *miss = NULL;
	int i, nmiss = 0, found = 0, r, dirty = 0;
	unsigned k;

	for (i = 0; i < n; ++i) {
		w[i].ms = NULL;
		w[i].n = 0;
	}
	for (k = 0; k < ZW_COUNT(db_names); ++k)
		if (f_stat(db_names[k], &fi) == FR_OK) {
			db = db_names[k];
			break;
		}
	if (!db) {
		snprintf(note, notelen, "no Songlengths.md5 on the card");
		return ZW_ENOTFOUND;
	}
	dbdate = (uint32_t)fi.fdate << 16 | fi.ftime;

	/* the cache, if it is for this list */
	if (store_read_alloc(LENCACHE_PATH, CACHE_MAX_BYTES, &c.buf, &sz) == ZW_OK && sz >= HDR &&
	    !memcmp(c.buf, "SMLC", 4) && rd32(c.buf + 4) == 1 && rd32(c.buf + 8) == (uint32_t)fi.fsize &&
	    rd32(c.buf + 12) == dbdate) {
		c.len = c.cap = sz;
		c.count = rd32(c.buf + 16);
	} else {
		free(c.buf);
		c.buf = malloc(4096);
		if (!c.buf)
			return ZW_ENOMEM;
		c.cap = 4096;
		c.len = HDR;
		c.count = 0;
		memcpy(c.buf, "SMLC", 4);
		dirty = 1;
	}

	/* what the cache knows */
	miss = malloc(sizeof(sl_want_t) * (size_t)(n ? n : 1));
	if (!miss) {
		free(c.buf);
		return ZW_ENOMEM;
	}
	for (i = 0; i < n; ++i) {
		int32_t off = cache_find(&c, w[i].md5);
		if (off < 0) {
			miss[nmiss] = w[i];
			miss[nmiss].tag = (int16_t)i;	/* back to w */
			nmiss++;
			continue;
		}
		{
			uint32_t m = (uint32_t)(c.buf[off + 16] | c.buf[off + 17] << 8), j;
			if (!m)
				continue;	/* known not to be in the list */
			w[i].ms = malloc(4 * m);
			if (!w[i].ms)
				continue;
			for (j = 0; j < m; ++j)
				w[i].ms[j] = rd32(c.buf + off + 18 + 4 * j);
			w[i].n = (uint16_t)m;
			found++;
		}
	}

	/* the rest from the list itself */
	if (nmiss) {
		if (f_open(&d.f, db, FA_READ) != FR_OK) {
			free(miss);
			free(c.buf);
			snprintf(note, notelen, "cannot open %s", db);
			return ZW_EIO;
		}
		r = songlen_scan(db_read, &d, (uint32_t)fi.fsize, miss, nmiss, prog, pctx);
		f_close(&d.f);
		if (r < 0) {
			for (i = 0; i < nmiss; ++i)
				free(miss[i].ms);
			free(miss);
			free(c.buf);
			snprintf(note, notelen, r == -3 ? "song lengths: skipped" : "song lengths: read error");
			return r == -3 ? ZW_ECANCEL : ZW_EIO;
		}
		for (i = 0; i < nmiss; ++i) {
			sl_want_t *o = &w[miss[i].tag];
			cache_add(&c, miss[i].md5, miss[i].ms, miss[i].ms ? miss[i].n : 0);
			if (miss[i].ms) {
				o->ms = miss[i].ms;
				o->n = miss[i].n;
				found++;
			}
		}
		dirty = 1;
	}
	free(miss);

	if (dirty) {
		cache_trim(&c);
		wr32(c.buf + 4, 1);
		wr32(c.buf + 8, (uint32_t)fi.fsize);
		wr32(c.buf + 12, dbdate);
		wr32(c.buf + 16, c.count);
		store_write(LENCACHE_PATH, c.buf, c.len);
	}
	free(c.buf);
	snprintf(note, notelen, "song lengths: %d of %d SIDs%s", found, n, nmiss ? "" : " (cached)");
	return found;
}
