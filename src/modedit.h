/*
 * simimod - editing a ProTracker module in place
 *
 * The module is kept as the .MOD file itself, in one buffer with room to
 * grow: micromod plays it as it is, a note typed into a pattern is heard
 * straight away, and saving writes the buffer.  Changes that move data
 * (patterns or samples added or resized) shift what follows; stop the
 * player first and start it again after.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_MODEDIT_H
#define SM_MODEDIT_H
#include <stdint.h>

#define MOD_HDR    1084
#define MOD_ROWS   64
#define MOD_SLOTS  31
#define MOD_NOTES  36		/* C-1 .. B-3 */

typedef struct mod {
	uint8_t *buf;
	uint32_t len, cap;
	int ch;			/* channels */
	int npat;		/* patterns stored */
} mod_t;

typedef struct mod_cell {
	int note;		/* 0..35 (C-1..B-3), -1 none */
	int sample;		/* 0 none, 1..31 */
	int fx, param;		/* effect 0..15 and its 0..255 */
} mod_cell_t;

/* take a loaded file (buf has cap bytes): 0 ok, -1 not a module we edit */
int mod_open(mod_t *m, uint8_t *buf, uint32_t len, uint32_t cap);
/* a new empty 4-channel module in buf: one pattern, sample 1 a square */
int mod_new(mod_t *m, uint8_t *buf, uint32_t cap);

void mod_get(const mod_t *m, int pat, int row, int ch, mod_cell_t *c);
void mod_put(mod_t *m, int pat, int row, int ch, const mod_cell_t *c);

int mod_song_len(const mod_t *m);
int mod_order(const mod_t *m, int pos);
/* these move data: 0 ok, -1 no room or not allowed */
int mod_set_order(mod_t *m, int pos, int pat);	/* pat <= npat: npat makes a new pattern */
int mod_insert_pos(mod_t *m, int pos, int pat);	/* pat == npat: a new pattern */
int mod_delete_pos(mod_t *m, int pos);

/* samples (slot 1..31) */
const char *mod_sample_name(const mod_t *m, int slot, char out[23]);
void mod_set_sample_name(mod_t *m, int slot, const char *name);
uint32_t mod_sample_len(const mod_t *m, int slot);	/* bytes */
int mod_sample_volume(const mod_t *m, int slot);
void mod_set_sample_volume(mod_t *m, int slot, int vol);
const int8_t *mod_sample_data(const mod_t *m, int slot);
void mod_sample_loop(const mod_t *m, int slot, uint32_t *start, uint32_t *len);	/* bytes; len 0: none */
int mod_set_sample(mod_t *m, int slot, const int8_t *data, uint32_t len, int vol, uint32_t loop_start,
		   uint32_t loop_len);

const char *mod_title(const mod_t *m, char out[21]);
void mod_set_title(mod_t *m, const char *t);

/* built-in waveforms for a slot: kind 0 sine, 1 square, 2 saw, 3 triangle,
 * 4 pulse 25%, 5 noise; fills out (len bytes), loops all but noise */
void mod_waveform(int kind, int8_t *out, uint32_t len);
extern const char *const mod_wave_names[6];

/* the note's name ("C#2"), the Amiga period of a note */
const char *mod_note_name(int note, char out[4]);
int mod_period(int note);

/* preview: one sample at one note, as an audio_source_t (ctx: mod_t *) */
void modprev_start(const mod_t *m, int slot, int note, uint32_t rate);
void modprev_stop(void);
void modprev_render(void *ctx, int16_t *lr, int frames);

#endif
