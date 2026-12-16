/*
 * simimod - .WAV, .MP3 and .FLAC playback (dr_wav, dr_mp3, dr_flac)
 *
 * The file is read through an io_t.  On the PicoCalc core 0 reads the
 * card into a ring buffer and core 1 decodes from it (strm_render), so
 * the decoder only runs when ready() says enough bytes are waiting;
 * opening and seeking run on core 0 with io reading the file directly.
 * One stream at a time.  Licence: 0BSD (see COPYING).
 */
#ifndef SM_STRMPLAY_H
#define SM_STRMPLAY_H
#include <stdint.h>
#include <stddef.h>

enum { STRM_WAV, STRM_MP3, STRM_FLAC };

typedef struct strm_io {
	size_t (*read)(void *ud, void *dst, size_t n);
	int (*seek)(void *ud, int64_t off, int whence);	/* 0 ok; SEEK_SET/CUR/END */
	int64_t (*tell)(void *ud);
	/* non-zero when need bytes are waiting (or the rest of the file is) */
	int (*ready)(void *ud, size_t need);
	int64_t size;
	void *ud;
} strm_io_t;

/* 0 ok, ZW_EFORMAT, ZW_ENOMEM, ZW_EUNSUPPORTED (over 96 kHz, or an
 * MP3 over 48 kHz).  48.001 to 96 kHz plays halved (strm_halved). */
int strm_open(int type, const strm_io_t *io);
void strm_close(void);
uint32_t strm_rate(void);		/* the rate it plays at */
int strm_halved(void);			/* 1: the file is at twice strm_rate */
void strm_render(void *ctx, int16_t *lr, int frames);	/* an audio_source_t */
/* core 0, not playing, io reading directly: 0 ok */
int strm_seek_ms(uint32_t ms);

typedef struct strm_info {
	char title[96], artist[96];
	char format[64];	/* e.g. "MP3 192 kbps, 44.1 kHz stereo" */
	uint32_t played_ms, length_ms;	/* length 0 if unknown */
	uint32_t starved;	/* times the card was too slow */
	int ended;
} strm_info_t;
void strm_info(strm_info_t *si);
uint64_t strm_played_frames(void);

#endif
