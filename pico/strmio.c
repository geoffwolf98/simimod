/*
 * simimod - the card side of .WAV/.MP3/.FLAC playback (see strmio.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "ff.h"
#include "zw.h"
#include "strmplay.h"
#include "strmio.h"
#include "audio.h"

#define RING (64u * 1024u)	/* a power of two */
#define RING_HI (128u * 1024u)	/* 88.2/96 kHz files, if it can be had */
#define FEED_MAX (24u * 1024u)	/* most read in one call, so keys stay quick */

static FIL sf;
static int open_;
static uint8_t *ring;
static uint32_t ring_sz = RING;	/* RING or RING_HI */
/* written by core 0 (head) and core 1 (tail) only; free-running counts */
static volatile uint32_t head, tail;
static int direct;		/* core 0 reads the file itself (open, seek) */
static FSIZE_t fed;		/* file offset the ring has reached */
static FSIZE_t fsize;
static volatile int all_fed;	/* fed has reached fsize (one word: core 1 reads it) */

static uint32_t avail(void)
{
	return __atomic_load_n(&head, __ATOMIC_ACQUIRE) - tail;
}

static size_t io_read(void *ud, void *dst, size_t n)
{
	(void)ud;
	if (direct) {
		UINT got = 0;
		if (f_read(&sf, dst, (UINT)n, &got) != FR_OK)
			return 0;
		return got;
	} else {
		uint32_t a = avail(), t = tail, k, first;
		if (n > a)
			n = a;
		k = (uint32_t)n;
		first = ring_sz - (t & (ring_sz - 1));
		if (first > k)
			first = k;
		memcpy(dst, ring + (t & (ring_sz - 1)), first);
		memcpy((uint8_t *)dst + first, ring, k - first);
		__atomic_store_n(&tail, t + k, __ATOMIC_RELEASE);
		return n;
	}
}

static int io_seek(void *ud, int64_t off, int whence)
{
	FSIZE_t base;
	(void)ud;
	if (!direct) {	/* playing: only skipping forward, through the ring */
		uint32_t a = avail();
		if (whence != SEEK_CUR || off < 0 || (uint64_t)off > a)
			return -1;
		__atomic_store_n(&tail, tail + (uint32_t)off, __ATOMIC_RELEASE);
		return 0;
	}
	base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f_tell(&sf) : fsize;
	if (off < 0 && (FSIZE_t)(-off) > base)
		return -1;
	return f_lseek(&sf, base + off) == FR_OK ? 0 : -1;
}

static int64_t io_tell(void *ud)
{
	(void)ud;
	if (direct)
		return (int64_t)f_tell(&sf);
	return (int64_t)(fed - avail());
}

static int io_ready(void *ud, size_t need)
{
	(void)ud;
	if (direct || all_fed)
		return 1;
	return need != (size_t)-1 && avail() >= need;
}

void strmio_feed(void)
{
	uint32_t done = 0;
	if (!open_ || direct || !ring)
		return;
	while (fed < fsize && done < FEED_MAX) {
		uint32_t free_ = ring_sz - avail(), h = head, at = h & (ring_sz - 1), k;
		UINT got = 0;
		if (free_ < 4096)
			break;
		k = ring_sz - at;	/* up to the end of the ring */
		if (k > free_)
			k = free_;
		if (k > 8192)
			k = 8192;
		if (f_read(&sf, ring + at, k, &got) != FR_OK || got == 0) {
			fed = fsize;	/* can read no more: let it end */
			break;
		}
		fed += got;
		done += got;
		__atomic_store_n(&head, h + got, __ATOMIC_RELEASE);
	}
	if (fed >= fsize)
		__atomic_store_n(&all_fed, 1, __ATOMIC_RELEASE);
}

/* from direct reading to the ring, at the file's present place */
static void to_ring(void)
{
	head = tail = 0;
	fed = f_tell(&sf);
	all_fed = fed >= fsize;
	direct = 0;
	strmio_feed();
	strmio_feed();	/* 48 KB to start with */
}

void strmio_close(void)
{
	strm_close();
	if (open_)
		f_close(&sf);
	open_ = 0;
	free(ring);
	ring = NULL;
}

int strmio_open(const char *path, int type)
{
	strm_io_t io;
	int r;
	strmio_close();
	ring_sz = RING;
	ring = malloc(RING);
	if (!ring)
		return ZW_ENOMEM;
	if (f_open(&sf, path, FA_READ) != FR_OK) {
		free(ring);
		ring = NULL;
		return ZW_ENOTFOUND;
	}
	open_ = 1;
	fsize = f_size(&sf);
	direct = 1;
	io.read = io_read;
	io.seek = io_seek;
	io.tell = io_tell;
	io.ready = io_ready;
	io.size = (int64_t)fsize;
	io.ud = NULL;
	r = strm_open(type, &io);
	if (r) {
		strmio_close();
		return r;
	}
	if (strm_halved()) {	/* twice the bytes a second: a longer ring */
		uint8_t *big;
		free(ring);
		big = malloc(RING_HI);
		if (big) {
			ring = big;
			ring_sz = RING_HI;
		} else {
			ring = malloc(RING);	/* just freed, so there */
			if (!ring) {
				strmio_close();
				return ZW_ENOMEM;
			}
		}
	}
	to_ring();
	return ZW_OK;
}

int strmio_seek_ms(uint32_t ms)
{
	int r;
	if (!open_)
		return -1;
	/* the decoder's own buffers hold bytes from the ring's past: the file
	 * place it seeks from is where it thinks it is */
	f_lseek(&sf, (FSIZE_t)(fed - avail()));
	direct = 1;
	r = strm_seek_ms(ms);
	to_ring();
	return r;
}
