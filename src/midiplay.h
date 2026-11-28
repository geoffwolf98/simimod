/*
 * simimod - .MID playback: Standard MIDI Files (format 0 and 1) read
 * straight from the file in memory (no copy of the events), played on
 * TinySoundFont with a SoundFont in memory (flash).
 *
 * One player.  The file and the font must stay in memory while it plays.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_MIDIPLAY_H
#define SM_MIDIPLAY_H
#include <stdint.h>

/* 0 ok; ZW_EFORMAT not a MIDI file or a bad font; ZW_ENOMEM */
int midiplay_open(const uint8_t *mid, uint32_t len, const uint8_t *font, uint32_t font_len, uint32_t rate);
void midiplay_close(void);
/* an audio_source_t (ctx unused) */
void midiplay_render(void *ctx, int16_t *lr, int frames);
/* go to ms (no sound while getting there).  Only while not playing. */
void midiplay_seek(uint32_t ms);

typedef struct midiplay_info {
	char title[48];
	uint32_t played_ms, length_ms;
	int ended;
	int voices;			/* sounding now */
	uint8_t level[16];		/* per channel, 0..127, for the screen */
	uint8_t program[16];
} midiplay_info_t;
void midiplay_info(midiplay_info_t *mi);

#endif
