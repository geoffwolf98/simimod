/*
 * simimod - .S3M, .XM and .IT playback through libxmp-lite
 *
 * libxmp copies what it needs from the file while loading, so the file
 * buffer can be freed once xmplay_open returns.  One player at a time.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_XMPLAY_H
#define SM_XMPLAY_H
#include <stdint.h>

/* 0 ok; ZW_EFORMAT not a module it knows; ZW_ENOMEM */
int xmplay_open(const uint8_t *data, uint32_t len, uint32_t rate);
/* the same, reading the file through these (fread-like read) */
typedef struct xmplay_io {
	unsigned long (*read)(void *dest, unsigned long size, unsigned long n, void *priv);
	int (*seek)(void *priv, long offset, int whence);
	long (*tell)(void *priv);
} xmplay_io_t;
int xmplay_open_cb(void *priv, const xmplay_io_t *io, uint32_t rate);
void xmplay_close(void);
/* an audio_source_t (ctx unused) */
void xmplay_render(void *ctx, int16_t *lr, int frames);

/* stereo blend 0 (hard) .. 50 (mono), percent, as modplay */
void xmplay_set_blend(int pc);

/* call only while not playing (audio source NULL) */
void xmplay_set_position(int seq_pos);

typedef struct xmplay_info {
	char title[64];
	char format[40];	/* e.g. "Fast Tracker II", from libxmp */
	int seq_pos, seq_len, row, rows, channels, voices;
	uint32_t played_ms, length_ms;
	int ended;		/* reached the end (it loops from there) */
} xmplay_info_t;
void xmplay_info(xmplay_info_t *xi);

#endif
