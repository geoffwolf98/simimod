/*
 * simimod - cover art (see cover.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "cover.h"
#include "tjpgd.h"

#define WORK 3600	/* TJpgDec's workspace (JD_FASTDECODE 1: 3500) */

typedef struct src {
	const cover_io_t *io;
	uint32_t left;		/* bytes of the JPEG still to read */
	/* out */
	uint8_t *px;
	int box, sw, sh;	/* the decoded (scaled) size */
	int dw, dh;		/* the size in the box */
} src_t;

static size_t j_in(JDEC *jd, uint8_t *buf, size_t n)
{
	src_t *s = (src_t *)jd->device;
	if (n > s->left)
		n = s->left;
	if (!buf) {	/* skip */
		uint8_t tmp[64];
		size_t k = n;
		while (k) {
			size_t g = k < sizeof(tmp) ? k : sizeof(tmp), got = s->io->read(s->io->ctx, tmp, g);
			if (!got)
				break;
			k -= got;
		}
		s->left -= (uint32_t)(n - k);
		return n - k;
	}
	n = s->io->read(s->io->ctx, buf, n);
	s->left -= (uint32_t)n;
	return n;
}

/* ordered dither, then 3:3:2 */
static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

static int j_out(JDEC *jd, void *bitmap, JRECT *r)
{
	src_t *s = (src_t *)jd->device;
	const uint8_t *p = (const uint8_t *)bitmap;
	int x, y;
	for (y = r->top; y <= r->bottom; ++y)
		for (x = r->left; x <= r->right; ++x, p += 3) {
			int dx = x * s->dw / s->sw, dy = y * s->dh / s->sh;
			int t = bayer[dy & 3][dx & 3], rr, gg, bb;
			if (dx >= s->dw || dy >= s->dh || x * s->dw % s->sw >= s->dw)
				continue;	/* not the pixel picked for this place */
			if (y * s->dh % s->sh >= s->dh)
				continue;
			rr = p[0] + t * 2 - 15;	/* +-15: about half a step of 3 bits */
			gg = p[1] + t * 2 - 15;
			bb = p[2] + t * 4 - 30;	/* blue has 2 bits: a full half step */
			rr = rr < 0 ? 0 : rr > 255 ? 255 : rr;
			gg = gg < 0 ? 0 : gg > 255 ? 255 : gg;
			bb = bb < 0 ? 0 : bb > 255 ? 255 : bb;
			s->px[dy * s->box + dx] = (uint8_t)((rr & 0xe0) | (gg & 0xe0) >> 3 | bb >> 6);
		}
	return 1;
}

/* decode the JPEG of len bytes at the io's present place */
static int decode(const cover_io_t *io, uint32_t len, int box, uint8_t *px, int *w, int *h)
{
	JDEC jd;
	src_t s;
	void *work = malloc(WORK);
	int scale = 0, big;
	JRESULT r;
	if (!work)
		return -1;
	memset(&s, 0, sizeof(s));
	s.io = io;
	s.left = len;
	s.px = px;
	s.box = box;
	memset(&jd, 0, sizeof(jd));
	r = jd_prepare(&jd, j_in, work, WORK, &s);
	if (r != JDR_OK || !jd.width || !jd.height) {
		free(work);
		return -1;
	}
	/* the most it can be scaled down while still as big as the box */
	big = jd.width > jd.height ? jd.width : jd.height;
	while (scale < 3 && (big >> (scale + 1)) >= box)
		scale++;
	s.sw = (jd.width + (1 << scale) - 1) >> scale;
	s.sh = (jd.height + (1 << scale) - 1) >> scale;
	if (s.sw >= s.sh) {	/* fit the box, keeping its shape */
		s.dw = s.sw < box ? s.sw : box;
		s.dh = s.sh * s.dw / s.sw;
	} else {
		s.dh = s.sh < box ? s.sh : box;
		s.dw = s.sw * s.dh / s.sh;
	}
	if (s.dw < 1 || s.dh < 1) {
		free(work);
		return -1;
	}
	memset(px, 0, (size_t)box * box);
	r = jd_decomp(&jd, j_out, (uint8_t)scale);
	free(work);
	if (r != JDR_OK)
		return -1;
	*w = s.dw;
	*h = s.dh;
	return 0;
}

/* ---- finding it ---- */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t syncsafe(const uint8_t *p) { return (uint32_t)p[0] << 21 | p[1] << 14 | p[2] << 7 | p[3]; }

/* a JPEG in an MP3's ID3v2 tag: its offset and length; 0 found */
static int find_mp3(const cover_io_t *io, uint32_t *off, uint32_t *len)
{
	uint8_t h[10], b[300];
	uint32_t at, end, best_off = 0, best_len = 0;
	int ver, best_front = 0;
	if (io->seek(io->ctx, 0) || io->read(io->ctx, h, 10) != 10 || memcmp(h, "ID3", 3))
		return -1;
	ver = h[3];
	if (ver < 2 || ver > 4 || (h[5] & 0x80))	/* unsynchronised: rare, not read */
		return -1;
	at = 10;
	end = 10 + syncsafe(h + 6);
	if (ver >= 3 && (h[5] & 0x40)) {	/* extended header */
		uint8_t e[4];
		if (io->read(io->ctx, e, 4) != 4)
			return -1;
		at += ver == 4 ? syncsafe(e) : be32(e) + 4;
	}
	while (at + 10 <= end) {
		int hl = ver == 2 ? 6 : 10, dli = 0;
		uint32_t fl;
		size_t n, i;
		const char *id;
		if (io->seek(io->ctx, at) || io->read(io->ctx, b, (size_t)hl) != (size_t)hl || !b[0])
			break;
		fl = ver == 2 ? (uint32_t)(b[3] << 16 | b[4] << 8 | b[5]) : ver == 4 ? syncsafe(b + 4) : be32(b + 4);
		id = (const char *)b;
		if ((ver == 2 && !memcmp(id, "PIC", 3)) || (ver > 2 && !memcmp(id, "APIC", 4))) {
			int enc, pictype, jpeg;
			uint32_t body = at + (uint32_t)hl;
			if (ver == 4 && (b[9] & 0x02))	/* this frame unsynchronised */
				goto next;
			if (ver == 4 && (b[9] & 0x01))	/* a data length first */
				dli = 4;
			n = io->read(io->ctx, b, sizeof(b));
			if (n < (size_t)(dli + 8))
				goto next;
			i = (size_t)dli;
			enc = b[i++];
			if (ver == 2) {
				jpeg = !memcmp(b + i, "JPG", 3) || !memcmp(b + i, "jpg", 3);
				i += 3;
			} else {
				jpeg = strstr((const char *)b + i, "jpeg") || strstr((const char *)b + i, "jpg") ||
				       strstr((const char *)b + i, "JPEG");
				while (i < n && b[i])
					i++;
				i++;
			}
			pictype = i < n ? b[i++] : 0;
			if (enc == 1 || enc == 2) {	/* UTF-16 description: ends with 00 00 */
				while (i + 1 < n && (b[i] || b[i + 1]))
					i += 2;
				i += 2;
			} else {
				while (i < n && b[i])
					i++;
				i++;
			}
			if (i + 2 < n && b[i] == 0xff && b[i + 1] == 0xd8)
				jpeg = 1;	/* it is one, whatever it says */
			if (jpeg && i < fl && (!best_len || (pictype == 3 && !best_front))) {
				best_off = body + (uint32_t)i;
				best_len = fl - (uint32_t)i;
				best_front = pictype == 3;
			}
		}
next:
		at += (uint32_t)hl + fl;
	}
	if (!best_len)
		return -1;
	*off = best_off;
	*len = best_len;
	return 0;
}

/* a JPEG in a FLAC's PICTURE block */
static int find_flac(const cover_io_t *io, uint32_t *off, uint32_t *len)
{
	uint8_t b[8];
	uint32_t at = 4, best_off = 0, best_len = 0;
	int best_front = 0, last = 0;
	if (io->seek(io->ctx, 0) || io->read(io->ctx, b, 4) != 4 || memcmp(b, "fLaC", 4))
		return -1;
	while (!last) {
		uint32_t bl, p, t;
		if (io->seek(io->ctx, at) || io->read(io->ctx, b, 4) != 4)
			break;
		last = b[0] & 0x80;
		bl = (uint32_t)b[1] << 16 | b[2] << 8 | b[3];
		if ((b[0] & 0x7f) == 6) {	/* PICTURE */
			uint8_t m[12];
			uint32_t ml, dl, pictype, data_len;
			int jpeg;
			p = at + 4;
			if (io->read(io->ctx, b, 8) != 8)
				break;
			pictype = be32(b);
			ml = be32(b + 4);
			memset(m, 0, sizeof(m));
			io->read(io->ctx, m, ml < 11 ? ml : 11);
			jpeg = strstr((const char *)m, "jpeg") || strstr((const char *)m, "jpg");
			t = p + 8 + ml;
			if (io->seek(io->ctx, t) || io->read(io->ctx, b, 4) != 4)
				break;
			dl = be32(b);
			t += 4 + dl + 16;	/* the description; width, height, depth, colours */
			if (io->seek(io->ctx, t) || io->read(io->ctx, b, 4) != 4)
				break;
			data_len = be32(b);
			if (jpeg && (!best_len || (pictype == 3 && !best_front))) {
				best_off = t + 4;
				best_len = data_len;
				best_front = pictype == 3;
			}
		}
		at += 4 + bl;
	}
	if (!best_len)
		return -1;
	*off = best_off;
	*len = best_len;
	return 0;
}

int cover_load(const cover_io_t *io, const char *path, const char *dir, int kind, int box, uint8_t *px, int *w,
	       int *h, const char **from)
{
	static const char *const names[] = { "cover.jpg", "folder.jpg", "front.jpg", "album.jpg" };
	static char p[300];
	uint32_t off, len;
	size_t i;
	if (kind != COVER_OTHER && !io->open(io->ctx, path)) {
		int r = kind == COVER_MP3 ? find_mp3(io, &off, &len) : find_flac(io, &off, &len);
		if (!r && !io->seek(io->ctx, off) && !decode(io, len, box, px, w, h)) {
			io->close(io->ctx);
			*from = "in the file";
			return 0;
		}
		io->close(io->ctx);
	}
	for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
		snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
		if (io->open(io->ctx, p))
			continue;
		if (!decode(io, 0xffffffffu, box, px, w, h)) {
			io->close(io->ctx);
			*from = names[i];
			return 0;
		}
		io->close(io->ctx);
	}
	return -1;
}
