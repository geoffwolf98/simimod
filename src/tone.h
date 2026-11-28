/*
 * simimod - test tones for checking the audio path
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_TONE_H
#define SM_TONE_H
#include <stdint.h>

typedef struct tone {
	uint32_t phase[2], step[2];	/* 32-bit phase per channel */
	int amp[2];			/* 0..32767 */
} tone_t;

/* hz 0 silences a channel */
void tone_set(tone_t *t, uint32_t rate, int hz_l, int hz_r, int amp);
/* an audio_source_t */
void tone_render(void *ctx, int16_t *lr, int frames);

#endif
