/*
 * simimod - .SID playback (PSID, and RSID where it can) through Hermit's
 * cSID-light: a 6510 CPU and SID chip emulation.
 *
 * cSID keeps its state in globals: one player.  sidplay_open copies the
 * file into one allocation with cSID's 64 KB C64 memory and tables, so
 * the caller can free its copy at once (fewer holes in the heap).
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_SIDPLAY_H
#define SM_SIDPLAY_H
#include <stdint.h>

/* 0 ok; ZW_EFORMAT not a SID file.  subtune is 1-based; 0 = the file's
 * default */
int sidplay_open(const uint8_t *data, uint32_t len, uint32_t rate, int subtune);
/* call only while not playing (audio source NULL) */
void sidplay_close(void);	/* gives back the C64 memory, tables and file copy */
int sidplay_subtune(int subtune);
/* run on `frames` without sound (about 10 times faster than playing),
 * for seeking; to go back, sidplay_subtune() the same tune and skip on.
 * Only while not playing. */
void sidplay_skip(uint32_t frames);
/* an audio_source_t (ctx unused) */
void sidplay_render(void *ctx, int16_t *lr, int frames);

typedef struct sidplay_info {
	char title[33], author[33], released[33];
	int subtune, subtunes;		/* 1-based */
	int model;			/* 6581 or 8580 */
	int chips;			/* 1..3 */
	int rsid;
	uint32_t played_ms;
	uint32_t silent_ms;		/* silent for this long, after sound was heard */
} sidplay_info_t;
void sidplay_info(sidplay_info_t *si);

#endif
