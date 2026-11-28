/*
 * simimod - .SID playback through cSID-light (see sidplay.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include "zw.h"
#include "sidplay.h"
#include "libcsid.h"

#define SID_HEADER_MIN 0x76		/* PSID v1 header */
#define SID_MAX_FILE   (0x7c + 2 + 65536)

static const uint8_t *file;		/* our copy, in block: a new subtune reloads it */
static uint8_t *block;			/* one allocation: cSID's memory and tables, then the file */
static uint32_t file_len;
static uint32_t rate;
static int cur_sub;
static volatile uint32_t frames_played;
static volatile uint32_t silent_frames;	/* quiet in a row */
static volatile int heard;		/* any sound yet (tunes can start quiet) */
#define QUIET 96			/* peak below this counts as silence */

int sidplay_open(const uint8_t *data, uint32_t len, uint32_t r, int subtune)
{
	if (len < SID_HEADER_MIN || len > SID_MAX_FILE)
		return ZW_EFORMAT;
	if (memcmp(data, "PSID", 4) && memcmp(data, "RSID", 4))
		return ZW_EFORMAT;
	if (data[7] < 0x76 || data[7] > 0x7c || (uint32_t)data[7] + 2 > len)
		return ZW_EFORMAT;	/* data offset: 0x76 (v1) or 0x7c (v2+) */
	sidplay_close();
	{	/* one block for everything, so a SID leaves no holes in the heap */
		uint32_t cs = (uint32_t)((libcsid_block_size() + 3) & ~3ul);
		block = malloc(cs + len);
		if (!block)
			return ZW_ENOMEM;
		memcpy(block + cs, data, len);
		libcsid_use_block(block);
		file = block + cs;
	}
	file_len = len;
	rate = r;
	libcsid_init((int)r, -1);	/* -1: the model the file asks for */
	if (subtune <= 0)
		subtune = file[0x11] ? file[0x11] : 1;
	return sidplay_subtune(subtune);
}

int sidplay_subtune(int subtune)
{
	int n;
	if (!file)
		return ZW_EFORMAT;
	n = file[0xf];
	if (n < 1)
		n = 1;
	if (subtune < 1)
		subtune = n;
	if (subtune > n)
		subtune = 1;
	if (libcsid_load((unsigned char *)file, (int)file_len, subtune - 1) < 0)
		return ZW_ENOMEM;
	cur_sub = subtune;
	frames_played = 0;
	silent_frames = 0;
	heard = 0;
	return ZW_OK;
}

void sidplay_skip(uint32_t frames)
{
	if (!file)
		return;
	libcsid_skip((int)frames);
	frames_played += frames;
	silent_frames = 0;	/* not known while skipping */
}

void sidplay_render(void *ctx, int16_t *lr, int frames)
{
	int i;
	(void)ctx;
	/* mono into the first half, then spread to both channels from the end */
	libcsid_render((unsigned short *)lr, frames);
	{
		int peak = 0;
		for (i = frames - 1; i >= 0; --i) {
			int v = lr[i];
			if (v < 0)
				v = -v;
			if (v > peak)
				peak = v;
			lr[2 * i] = lr[2 * i + 1] = lr[i];
		}
		if (peak < QUIET) {
			silent_frames += (uint32_t)frames;
		} else {
			silent_frames = 0;
			heard = 1;
		}
	}
	frames_played += (uint32_t)frames;
}

static void str32(char *out, const char *in)
{
	int i;
	for (i = 0; i < 32 && in[i]; ++i)
		out[i] = (in[i] >= 32 && in[i] < 127) ? in[i] : '?';
	out[i] = 0;
}

void sidplay_info(sidplay_info_t *si)
{
	str32(si->title, libcsid_gettitle());
	str32(si->author, libcsid_getauthor());
	str32(si->released, libcsid_getinfo());
	si->subtune = cur_sub;
	si->subtunes = libcsid_subtunes() < 1 ? 1 : libcsid_subtunes();
	si->model = libcsid_sidmodel();
	si->chips = libcsid_sidcount();
	si->rsid = libcsid_is_rsid();
	si->played_ms = rate ? (uint32_t)((uint64_t)frames_played * 1000 / rate) : 0;
	si->silent_ms = heard && rate ? (uint32_t)((uint64_t)silent_frames * 1000 / rate) : 0;
}


void sidplay_close(void)
{
	libcsid_free();
	free(block);
	block = NULL;
	file = NULL;
}
