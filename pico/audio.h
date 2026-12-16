/*
 * simimod - PicoCalc audio out: PWM on GP26 (left) and GP27 (right),
 * PWM slice 5 channels A and B, fed by DMA paced by a DMA timer.
 *
 * One 32-bit DMA write to the slice's CC register sets both channels
 * (A in the low half, B in the high half), so one word per stereo
 * sample.  Two DMA channels chained in a ping-pong; core 1 refills the
 * buffer that has just finished by calling the source.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_AUDIO_H
#define SM_AUDIO_H
#include <stdint.h>

#define AUDIO_FRAMES 1024	/* stereo frames per DMA buffer (32 ms at 32 kHz) */

/* fill `frames` stereo frames of interleaved signed 16-bit samples
 * (L, R, L, R ...).  Runs on core 1: no SD or screen work in here. */
typedef void (*audio_source_t)(void *ctx, int16_t *lr, int frames);

/* start the output (and core 1) at about `rate` Hz; returns the rate
 * actually set by the DMA timer */
uint32_t audio_init(uint32_t rate);
uint32_t audio_rate(void);
/* change it (nothing playing); returns the rate got */
uint32_t audio_set_rate(uint32_t rate);

/* change what plays (NULL: silence).  Safe from core 0. */
void audio_set_source(audio_source_t fn, void *ctx);

/* volume 0 (mute) .. AUDIO_VOL_MAX; AUDIO_VOL_UNITY passes samples
 * through unchanged */
#define AUDIO_VOL_MAX   32
#define AUDIO_VOL_UNITY 16
void audio_set_volume(int v);
int audio_volume(void);

/* peak levels of the last buffer, 0..32767, for meters */
void audio_levels(int *l, int *r);
/* buffers not refilled in time since start (clicks) */
uint32_t audio_underruns(void);
void audio_clear_underruns(void);
/* before writing flash: no source, and the output held at the mid
 * level with the DMA stopped (core 1 is held while the flash is busy);
 * audio_release starts it again (and clears the clicks count) */
void audio_hold(void);
void audio_release(void);
/* percent of core 1's time spent in the source, last buffer */
int audio_load(void);

/* another output (Bluetooth): called on core 1 with every buffer, after
 * the volume, at audio_rate(); the speaker stays at the mid level while
 * one is set.  NULL: back to the speaker.  Safe from core 0. */
typedef void (*audio_tap_t)(const int16_t *lr, int frames, uint32_t rate);
void audio_set_tap(audio_tap_t fn);

#endif
