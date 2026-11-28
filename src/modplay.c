/*
 * simimod - .MOD playback through micromod (see modplay.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include "zw.h"
#include "modplay.h"
#include "micromod.h"

static uint32_t rate;
static volatile uint32_t frames_played;
static uint32_t length_frames;
static volatile int blend = 25;		/* softens the Amiga's hard panning */
static char title[24];

int modplay_open(uint8_t *data, uint32_t len, uint32_t r)
{
	long need;
	if (len < MOD_MIN_LEN)
		return ZW_EFORMAT;
	need = micromod_calculate_mod_file_len((signed char *)data);
	if (need < 0 || (uint32_t)need > len)
		return ZW_EFORMAT;
	if (micromod_initialise((signed char *)data, (long)r) < 0)
		return ZW_EFORMAT;
	rate = r;
	/* 64 is clean for 4 channels; more channels need less */
	{
		long ch = micromod_mute_channel(-1);
		micromod_set_gain(ch <= 4 ? 64 : ch <= 8 ? 32 : 16);
	}
	micromod_get_string(0, title);
	/* trailing spaces off the title */
	{
		int n = (int)strlen(title);
		while (n > 0 && title[n - 1] == ' ')
			title[--n] = 0;
	}
	length_frames = (uint32_t)micromod_calculate_song_duration();
	frames_played = 0;
	return ZW_OK;
}

void modplay_render(void *ctx, int16_t *lr, int frames)
{
	int i, b = blend;
	(void)ctx;
	memset(lr, 0, (size_t)frames * 4);
	micromod_get_audio(lr, frames);
	if (b > 0) {
		/* l' = l (1 - b) + r b, b in 1/128ths */
		int k = b * 128 / 100;
		for (i = 0; i < frames; ++i) {
			int l = lr[2 * i], r = lr[2 * i + 1];
			lr[2 * i] = (int16_t)(l + (((r - l) * k) >> 7));
			lr[2 * i + 1] = (int16_t)(r + (((l - r) * k) >> 7));
		}
	}
	frames_played += (uint32_t)frames;
}

void modplay_set_blend(int pc)
{
	blend = pc < 0 ? 0 : pc > 50 ? 50 : pc;
}

int modplay_blend(void) { return blend; }

void modplay_set_position(int seq_pos)
{
	long len;
	micromod_get_info(NULL, &len, NULL, NULL);
	if (seq_pos < 0)
		seq_pos = 0;
	if (seq_pos >= len)
		seq_pos = (int)len - 1;
	micromod_set_position(seq_pos);
	/* the time shown restarts from an estimate: the share of the song */
	frames_played = len ? (uint32_t)((uint64_t)length_frames * (uint32_t)seq_pos / (uint32_t)len) : 0;
}

void modplay_info(modplay_info_t *mi)
{
	long pos, len, row, ch;
	mi->ended = (int)micromod_get_info(&pos, &len, &row, &ch);
	mi->seq_pos = (int)pos;
	mi->seq_len = (int)len;
	mi->row = (int)row;
	mi->channels = (int)ch;
	memcpy(mi->title, title, sizeof(title));
	mi->played_ms = rate ? (uint32_t)((uint64_t)frames_played * 1000 / rate) : 0;
	mi->length_ms = rate ? (uint32_t)((uint64_t)length_frames * 1000 / rate) : 0;
}
