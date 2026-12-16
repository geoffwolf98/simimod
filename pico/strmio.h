/*
 * simimod - the card side of .WAV/.MP3/.FLAC playback
 *
 * The file is opened and its header read on core 0; from then on core
 * 0 tops up a 64 KB ring (128 KB for 88.2/96 kHz, if there is room)
 * from the card (strmio_feed, from the main loop) and core 1 decodes
 * from the ring (strm_render).  Seeking stops
 * the sound, reads the file directly again, and refills the ring.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_STRMIO_H
#define SM_STRMIO_H
#include <stdint.h>

int strmio_open(const char *path, int type);	/* 0 ok */
void strmio_close(void);
void strmio_feed(void);			/* often, from the main loop */
int strmio_seek_ms(uint32_t ms);	/* with the sound stopped; 0 ok */

#endif
