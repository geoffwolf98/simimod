/*
 * simimod - .MOD playback (ProTracker and compatible, via micromod)
 *
 * micromod keeps its state in globals, so there is one player.  The
 * module data must stay in memory while it plays.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_MODPLAY_H
#define SM_MODPLAY_H
#include <stdint.h>

#define MOD_MIN_LEN 1084	/* the header micromod needs to recognise a module */

/* 0 ok; ZW_EFORMAT not a module (or file cut short) */
int modplay_open(uint8_t *data, uint32_t len, uint32_t rate);
/* an audio_source_t (ctx unused) */
void modplay_render(void *ctx, int16_t *lr, int frames);

/* stereo blend: 0 = hard Amiga left/right .. 50 = mono (percent) */
void modplay_set_blend(int pc);
int modplay_blend(void);

/* call only while not playing (audio source NULL) */
void modplay_set_position(int seq_pos);

typedef struct modplay_info {
	char title[24];
	int seq_pos, seq_len, row, channels;
	uint32_t played_ms, length_ms;
	int ended;		/* reached the end (it loops from there) */
} modplay_info_t;
void modplay_info(modplay_info_t *mi);

#endif
