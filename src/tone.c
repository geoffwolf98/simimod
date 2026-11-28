/*
 * simimod - test tones: a sine per channel from a 256 entry table with
 * linear interpolation
 * Licence: 0BSD (see COPYING).
 */
#include <math.h>
#include "tone.h"

static int16_t sine[257];

static void table(void)
{
	int i;
	if (sine[64])
		return;
	for (i = 0; i <= 256; ++i)
		sine[i] = (int16_t)lrint(32767.0 * sin(i * 2.0 * M_PI / 256.0));
}

void tone_set(tone_t *t, uint32_t rate, int hz_l, int hz_r, int amp)
{
	table();
	t->step[0] = hz_l > 0 ? (uint32_t)(((uint64_t)hz_l << 32) / rate) : 0;
	t->step[1] = hz_r > 0 ? (uint32_t)(((uint64_t)hz_r << 32) / rate) : 0;
	t->amp[0] = hz_l > 0 ? amp : 0;
	t->amp[1] = hz_r > 0 ? amp : 0;
}

void tone_render(void *ctx, int16_t *lr, int frames)
{
	tone_t *t = ctx;
	int i, c;
	for (i = 0; i < frames; ++i) {
		for (c = 0; c < 2; ++c) {
			uint32_t p = t->phase[c];
			int idx = (int)(p >> 24), frac = (int)((p >> 8) & 0xffff);
			int s = sine[idx] + (((sine[idx + 1] - sine[idx]) * frac) >> 16);
			lr[2 * i + c] = (int16_t)((s * t->amp[c]) >> 15);
			t->phase[c] = p + t->step[c];
		}
	}
}
