/*
 * simimod - SID tune lengths from HVSC's Songlengths.md5 (see songlen.h)
 * Licence: 0BSD (see COPYING).
 */
#include <stdlib.h>
#include <string.h>
#include "songlen.h"
#include "sm_md5.h"

#define CHUNK 4096
#define LINE_MAX_LEN 4096	/* a tune with many subtunes has a long line */

/* libsidplayfp PSID::createMD5, which HVSC's Songlengths.md5 is keyed by */
int songlen_sid_fingerprint(const uint8_t *d, uint32_t len, uint8_t out[16])
{
	md5_t m;
	uint8_t t[6];
	uint32_t off, load, init, play, songs, speed, s;
	int rsid, ntsc = 0;
	if (len < 0x76 || (memcmp(d, "PSID", 4) && memcmp(d, "RSID", 4)))
		return -1;
	rsid = d[0] == 'R';
	off = (uint32_t)(d[6] << 8 | d[7]);
	load = (uint32_t)(d[8] << 8 | d[9]);
	init = (uint32_t)(d[10] << 8 | d[11]);
	play = (uint32_t)(d[12] << 8 | d[13]);
	songs = (uint32_t)(d[14] << 8 | d[15]);
	speed = (uint32_t)d[18] << 24 | (uint32_t)d[19] << 16 | (uint32_t)d[20] << 8 | d[21];
	if (off + 2 > len)
		return -1;
	if (load == 0) {	/* the load address is the data's first two bytes */
		load = (uint32_t)(d[off] | d[off + 1] << 8);
		off += 2;
	}
	if (init == 0)
		init = load;
	if (songs > 256)
		songs = 256;
	if (rsid)
		speed = 0xffffffffu;	/* real C64 tunes count as CIA timed */
	if ((d[4] << 8 | d[5]) >= 2 && len >= 0x78) {
		uint32_t flags = (uint32_t)(d[0x76] << 8 | d[0x77]);
		ntsc = !(flags & 1) && (flags & 0x0c) == 0x08;	/* not MUS, NTSC only */
	}
	md5_init(&m);
	md5_add(&m, d + off, len - off);
	t[0] = (uint8_t)init;
	t[1] = (uint8_t)(init >> 8);
	t[2] = (uint8_t)play;
	t[3] = (uint8_t)(play >> 8);
	t[4] = (uint8_t)songs;
	t[5] = (uint8_t)(songs >> 8);
	md5_add(&m, t, 6);
	for (s = 0; s < songs; ++s) {
		uint8_t sp = (speed >> (s < 31 ? s : 31)) & 1 ? 60 : 0;
		md5_add(&m, &sp, 1);
	}
	if (ntsc) {
		t[0] = 2;
		md5_add(&m, t, 1);
	}
	md5_done(&m, out);
	return 0;
}

int32_t songlen_parse_time(const char *s, const char **end)
{
	int32_t m = 0, sec = 0, ms = 0, digits = 0;
	if (*s < '0' || *s > '9')
		return -1;
	while (*s >= '0' && *s <= '9')
		m = m * 10 + (*s++ - '0');
	if (*s++ != ':')
		return -1;
	if (*s < '0' || *s > '9')
		return -1;
	while (*s >= '0' && *s <= '9')
		sec = sec * 10 + (*s++ - '0');
	if (*s == '.') {
		++s;
		while (*s >= '0' && *s <= '9' && digits < 3) {
			ms = ms * 10 + (*s++ - '0');
			digits++;
		}
		while (*s >= '0' && *s <= '9')
			++s;
		if (digits == 1)
			ms *= 100;
		else if (digits == 2)
			ms *= 10;
	}
	while (*s && *s != ' ' && *s != '\t')	/* old style attributes such as (G) */
		++s;
	if (end)
		*end = s;
	return (m * 60 + sec) * 1000 + ms;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int cmp_want(const void *a, const void *b)
{
	return memcmp(((const sl_want_t *)a)->md5, ((const sl_want_t *)b)->md5, 16);
}

/* one line of the file */
static int line(char *s, sl_want_t *w, int nw)
{
	uint8_t md5[16];
	int i, lo, hi;
	const char *p;
	sl_want_t *e;
	int32_t t;
	static uint32_t tmp[256];	/* static: keep the 4 KB main stack free */
	int n = 0;

	for (i = 0; i < 16; ++i) {
		int a = hexval(s[2 * i]), b = a < 0 ? -1 : hexval(s[2 * i + 1]);
		if (b < 0)
			return 0;
		md5[i] = (uint8_t)(a * 16 + b);
	}
	if (s[32] != '=')
		return 0;
	/* binary search: the wanted list is sorted */
	lo = 0;
	hi = nw - 1;
	e = NULL;
	while (lo <= hi) {
		int mid = (lo + hi) / 2, c = memcmp(md5, w[mid].md5, 16);
		if (!c) {
			e = &w[mid];
			break;
		}
		if (c < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	if (!e || e->ms)
		return 0;
	p = s + 33;
	for (;;) {
		while (*p == ' ' || *p == '\t')
			++p;
		if (!*p || *p == '\r' || n == 256)
			break;
		t = songlen_parse_time(p, &p);
		if (t < 0)
			break;
		tmp[n++] = (uint32_t)t;
	}
	if (!n)
		return 0;
	e->ms = malloc(sizeof(uint32_t) * (size_t)n);
	if (!e->ms)
		return 0;
	memcpy(e->ms, tmp, sizeof(uint32_t) * (size_t)n);
	e->n = (uint16_t)n;
	return 1;
}

int songlen_scan(sl_read_fn rd, void *rctx, uint32_t size, sl_want_t *w, int nw,
		 sl_progress_fn prog, void *pctx)
{
	char *buf, *ln;
	uint32_t off = 0;
	int found = 0, ll = 0, skip = 0, i, k;

	if (nw <= 0)
		return 0;
	for (i = 0; i < nw; ++i) {
		w[i].ms = NULL;
		w[i].n = 0;
	}
	qsort(w, (size_t)nw, sizeof(w[0]), cmp_want);
	buf = malloc(CHUNK);
	ln = malloc(LINE_MAX_LEN + 1);
	if (!buf || !ln) {
		free(buf);
		free(ln);
		return -2;
	}
	while (off < size && found < nw) {
		uint32_t n = size - off < CHUNK ? size - off : CHUNK;
		if (rd(rctx, off, buf, n)) {
			found = -1;
			break;
		}
		off += n;
		for (k = 0; k < (int)n; ++k) {
			char c = buf[k];
			if (c == '\n') {
				ln[ll] = 0;
				if (!skip && ll > 33)
					found += line(ln, w, nw);
				ll = 0;
				skip = 0;
			} else if (ll < LINE_MAX_LEN) {
				ln[ll++] = c;
			} else {
				skip = 1;	/* far too long: not a line we can use */
			}
		}
		if (prog && prog(pctx, off, size)) {
			found = -3;
			break;
		}
	}
	if (found >= 0 && ll > 33 && !skip) {	/* last line without a newline */
		ln[ll] = 0;
		found += line(ln, w, nw);
	}
	free(buf);
	free(ln);
	return found;
}
