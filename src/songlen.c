/*
 * simimod - SID tune lengths from HVSC's Songlengths.md5 (see songlen.h)
 */
#include <stdlib.h>
#include <string.h>
#include "songlen.h"

#define CHUNK 4096
#define LINE_MAX_LEN 4096	/* a tune with many subtunes has a long line */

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
