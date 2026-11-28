/*
 * simimod - .MID playback (see midiplay.h)
 * Licence: 0BSD (see COPYING).
 */
#include <stdlib.h>
#include <string.h>
#include "zw.h"
#include "midiplay.h"

#define TSF_IMPLEMENTATION
#define TSF_NO_STDIO
#include "tsf.h"

#define MAX_TRACKS 64
#define MAX_VOICES 24
#define BLOCK 512		/* render in pieces of at most this */

typedef struct track {
	const uint8_t *p, *end;
	uint32_t next;		/* tick of the next event */
	uint8_t running;
	uint8_t done;
} track_t;

static const uint8_t *mid;
static uint32_t mid_len, rate;
static tsf *font;
static track_t trk[MAX_TRACKS];
static int ntrk;
static uint32_t division;	/* ticks per quarter note */
static uint32_t tempo;		/* microseconds per quarter note */
static uint32_t tick;		/* now, in ticks */
static uint64_t sample_fx;	/* now, in samples, 32.32 */
static uint64_t spt_fx;		/* samples per tick, 32.32 */
static uint64_t next_fx;	/* the next event, in samples, 32.32 */
static volatile uint32_t frames_played;
static uint32_t length_ms;
static volatile int ended;
static int tail;		/* frames of sound after the last event */
static char title[48];
static volatile uint8_t level[16], program[16];
static float fbuf[BLOCK * 2];

static uint32_t vlq(const uint8_t **pp, const uint8_t *end)
{
	uint32_t v = 0;
	int k;
	for (k = 0; k < 4 && *pp < end; ++k) {
		uint8_t b = *(*pp)++;
		v = (v << 7) | (b & 0x7f);
		if (!(b & 0x80))
			break;
	}
	return v;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void set_tempo(uint32_t t)
{
	tempo = t ? t : 500000;
	/* samples per tick = tempo / 1e6 * rate / division */
	spt_fx = (uint64_t)(((double)tempo * rate / 1e6 / division) * 4294967296.0);
}

/* find the tracks and start them */
static int rewind_all(void)
{
	const uint8_t *p = mid + 14, *end = mid + mid_len;
	int i;
	ntrk = 0;
	while (p + 8 <= end && ntrk < MAX_TRACKS) {
		uint32_t n = be32(p + 4);
		if (!memcmp(p, "MTrk", 4)) {
			track_t *t = &trk[ntrk++];
			t->p = p + 8;
			t->end = (p + 8 + n <= end) ? p + 8 + n : end;
			t->running = 0;
			t->done = 0;
			t->next = vlq(&t->p, t->end);
		}
		if (n > (uint32_t)(end - p - 8))
			break;
		p += 8 + n;
	}
	for (i = 0; i < 16; ++i) {
		level[i] = 0;
		program[i] = 0;
	}
	tick = 0;
	sample_fx = 0;
	set_tempo(500000);
	return ntrk ? 0 : -1;
}

/* the track with the soonest event, or -1 when all are done */
static int soonest(void)
{
	int i, best = -1;
	for (i = 0; i < ntrk; ++i)
		if (!trk[i].done && (best < 0 || trk[i].next < trk[best].next))
			best = i;
	return best;
}

/* one event of track t; sound: send it to the synth */
static void event(track_t *t, int sound)
{
	uint8_t st, a = 0, b = 0;
	int ch;
	if (t->p >= t->end) {
		t->done = 1;
		return;
	}
	st = *t->p;
	if (st & 0x80) {
		t->p++;
		if (st < 0xf0)
			t->running = st;
	} else {
		st = t->running;	/* running status */
		if (!st) {
			t->done = 1;
			return;
		}
	}
	ch = st & 15;
	switch (st & 0xf0) {
	case 0x80: case 0x90: case 0xa0: case 0xb0: case 0xe0:
		if (t->p + 2 > t->end) {
			t->done = 1;
			return;
		}
		a = t->p[0] & 0x7f;
		b = t->p[1] & 0x7f;
		t->p += 2;
		if (!sound && (st & 0xf0) != 0xb0 && (st & 0xf0) != 0xe0)
			break;
		if ((st & 0xf0) == 0x90 && b) {
			tsf_channel_note_on(font, ch, a, b / 127.0f);
			if (b > level[ch])
				level[ch] = b;
		} else if ((st & 0xf0) == 0x80 || (st & 0xf0) == 0x90) {
			tsf_channel_note_off(font, ch, a);
		} else if ((st & 0xf0) == 0xb0) {
			tsf_channel_midi_control(font, ch, a, b);
		} else if ((st & 0xf0) == 0xe0) {
			tsf_channel_set_pitchwheel(font, ch, a | (b << 7));
		}
		break;
	case 0xc0:
		if (t->p >= t->end) {
			t->done = 1;
			return;
		}
		a = *t->p++ & 0x7f;
		program[ch] = a;
		tsf_channel_set_presetnumber(font, ch, a, ch == 9);
		break;
	case 0xd0:
		t->p++;
		break;
	case 0xf0:
		if (st == 0xff) {	/* meta */
			uint8_t type;
			uint32_t n;
			if (t->p >= t->end) {
				t->done = 1;
				return;
			}
			type = *t->p++;
			n = vlq(&t->p, t->end);
			if (n > (uint32_t)(t->end - t->p)) {
				t->done = 1;
				return;
			}
			if (type == 0x51 && n == 3)
				set_tempo((uint32_t)t->p[0] << 16 | (uint32_t)t->p[1] << 8 | t->p[2]);
			else if (type == 0x2f) {
				t->done = 1;
				return;
			}
			t->p += n;
		} else {		/* sysex: skipped */
			uint32_t n = vlq(&t->p, t->end);
			if (n > (uint32_t)(t->end - t->p)) {
				t->done = 1;
				return;
			}
			t->p += n;
		}
		break;
	}
	if (t->p >= t->end) {
		t->done = 1;
		return;
	}
	t->next += vlq(&t->p, t->end);
}

/* when the next event is due (next_fx); 0 if there are none */
static int prime(void)
{
	int i = soonest();
	if (i < 0)
		return 0;
	next_fx = sample_fx + (uint64_t)(trk[i].next - tick) * spt_fx;
	return 1;
}

/* every event due at the next tick (its time has come), then when the
 * one after is due.  Returns 0 when the song has no more events. */
static int step(int sound)
{
	int i = soonest();
	if (i < 0)
		return 0;
	sample_fx += (uint64_t)(trk[i].next - tick) * spt_fx;	/* at the old tempo */
	tick = trk[i].next;
	while ((i = soonest()) >= 0 && trk[i].next == tick)
		event(&trk[i], sound);
	return prime();
}

static void channels_reset(void)
{
	int c;
	tsf_reset(font);
	tsf_channel_set_bank_preset(font, 9, 128, 0);	/* GM drums */
	for (c = 0; c < 16; ++c)
		if (c != 9)
			tsf_channel_set_presetnumber(font, c, 0, 0);
}

/* the song's length: run through the events without sound */
static uint32_t measure(void)
{
	uint64_t s;
	rewind_all();
	if (prime())
		while (step(0))
			;
	s = sample_fx >> 32;
	rewind_all();
	return (uint32_t)(s * 1000 / rate) + 1000;	/* and a second for the last notes */
}

static void title_from_file(void)
{
	/* the first track name (meta 0x03) in the first track */
	const uint8_t *p, *end;
	title[0] = 0;
	if (!ntrk)
		return;
	p = trk[0].p;
	end = trk[0].end;
	while (p + 3 < end && p < trk[0].p + 2048) {
		if (p[0] == 0xff && p[1] == 0x03) {
			const uint8_t *q = p + 2;
			uint32_t n = vlq(&q, end), k, j = 0;
			for (k = 0; k < n && q + k < end && j < sizeof(title) - 1; ++k)
				if (q[k] >= 32 && q[k] < 127)
					title[j++] = (char)q[k];
			title[j] = 0;
			while (j && title[j - 1] == ' ')
				title[--j] = 0;
			return;
		}
		p++;
	}
}

int midiplay_open(const uint8_t *m, uint32_t len, const uint8_t *f, uint32_t flen, uint32_t r)
{
	uint32_t hl;
	midiplay_close();
	if (len < 14 || memcmp(m, "MThd", 4))
		return ZW_EFORMAT;
	hl = be32(m + 4);
	if (hl < 6 || hl > len - 8)
		return ZW_EFORMAT;
	division = (uint32_t)(m[12] << 8 | m[13]);
	if (division & 0x8000) {	/* SMPTE time: frames a second x ticks a frame */
		uint32_t fps = (uint32_t)(256 - m[12]), tpf = m[13];
		division = fps * tpf / 2;	/* as ticks per quarter at tempo 500000 */
	}
	if (!division)
		return ZW_EFORMAT;
	mid = m;
	mid_len = len;
	rate = r;
	if (rewind_all() < 0)
		return ZW_EFORMAT;
	font = tsf_load_memory(f, (int)flen);
	if (!font)
		return ZW_EFORMAT;
	tsf_set_output(font, TSF_STEREO_INTERLEAVED, (int)r, -6.0f);
	if (!tsf_set_max_voices(font, MAX_VOICES)) {
		tsf_close(font);
		font = NULL;
		return ZW_ENOMEM;
	}
	title_from_file();
	length_ms = measure();	/* (sends programs to the synth: reset after) */
	channels_reset();
	frames_played = 0;
	ended = !prime();
	tail = (int)r;
	return ZW_OK;
}

void midiplay_close(void)
{
	if (font)
		tsf_close(font);
	font = NULL;
	mid = NULL;
}

void midiplay_render(void *ctx, int16_t *lr, int frames)
{
	int done = 0, i;
	(void)ctx;
	if (!font) {
		memset(lr, 0, (size_t)frames * 4);
		return;
	}
	while (done < frames) {
		int n = frames - done;
		uint64_t now = (uint64_t)frames_played << 32;
		if (n > BLOCK)
			n = BLOCK;
		if (!ended && next_fx > now) {	/* up to the next event */
			uint64_t gap = (next_fx - now + 0xffffffffull) >> 32;
			if (gap < (uint64_t)n)
				n = (int)gap;
		}
		if (n > 0) {
			tsf_render_float(font, fbuf, n, 0);
			for (i = 0; i < n * 2; ++i) {
				float v = fbuf[i] * 32767.0f;
				lr[2 * done + i] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
			}
			done += n;
			frames_played += (uint32_t)n;
		}
		if (!ended && ((uint64_t)frames_played << 32) >= next_fx) {
			if (!step(1))
				ended = 1;	/* events over: let the last notes ring */
		} else if (ended) {
			tail -= n;
		}
	}
	for (i = 0; i < 16; ++i)	/* meters fall */
		level[i] = (uint8_t)(level[i] > 6 ? level[i] - 6 : 0);
}

void midiplay_seek(uint32_t ms)
{
	uint64_t target = (uint64_t)ms * rate / 1000 << 32;
	if (!font)
		return;
	if (target < ((uint64_t)frames_played << 32)) {	/* back: from the start */
		rewind_all();
		channels_reset();
		frames_played = 0;
		tail = (int)rate;
		ended = !prime();
	}
	tsf_note_off_all(font);
	/* events up to there, without notes (controllers and programs kept) */
	while (!ended && next_fx < target)
		if (!step(0))
			ended = 1;
	frames_played = (uint32_t)(target >> 32);
	if (!ended && next_fx < ((uint64_t)frames_played << 32))
		next_fx = (uint64_t)frames_played << 32;
}

void midiplay_info(midiplay_info_t *mi)
{
	int i;
	memcpy(mi->title, title, sizeof(title));
	mi->played_ms = rate ? (uint32_t)((uint64_t)frames_played * 1000 / rate) : 0;
	mi->length_ms = length_ms;
	mi->ended = ended && (tail <= 0 || (font && tsf_active_voice_count(font) == 0));
	mi->voices = font ? tsf_active_voice_count(font) : 0;
	for (i = 0; i < 16; ++i) {
		mi->level[i] = level[i];
		mi->program[i] = program[i];
	}
}
