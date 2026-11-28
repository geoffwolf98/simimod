/*
 * simimod - editing a ProTracker module in place (see modedit.h)
 *
 * Layout: title (20), 31 sample headers (30 each: name 22, length in
 * words, finetune, volume, loop start and loop length in words, all big
 * endian), song length (950), restart (951), 128 orders (952), tag
 * (1080: "M.K." for 4 channels, "6CHN", "8CHN" ...), then the patterns
 * (64 rows x channels x 4 bytes), then the samples one after another.
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include "modedit.h"

static const uint16_t periods[MOD_NOTES] = {
	856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
	428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
	214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113,
};
const char *const mod_wave_names[6] = { "Sine", "Square", "Saw", "Triangle", "Pulse 25%", "Noise" };

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static void wbe16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static uint8_t *shdr(const mod_t *m, int slot) { return m->buf + 20 + 30 * (slot - 1); }
static uint32_t pat_size(const mod_t *m) { return (uint32_t)MOD_ROWS * (uint32_t)m->ch * 4; }
static uint32_t samples_at(const mod_t *m) { return MOD_HDR + (uint32_t)m->npat * pat_size(m); }

static int count_patterns(const mod_t *m)
{
	int i, mx = 0;
	for (i = 0; i < 128; ++i)
		if (m->buf[952 + i] > mx)
			mx = m->buf[952 + i];
	return mx + 1;
}

static int tag_channels(const uint8_t *t)
{
	if (!memcmp(t, "M.K.", 4) || !memcmp(t, "M!K!", 4) || !memcmp(t, "FLT4", 4) || !memcmp(t, "4CHN", 4))
		return 4;
	if (t[1] == 'C' && t[2] == 'H' && t[3] == 'N' && t[0] >= '1' && t[0] <= '9')
		return t[0] - '0';
	if (t[2] == 'C' && (t[3] == 'H' || t[3] == 'N') && t[0] >= '1' && t[0] <= '3' && t[1] >= '0' && t[1] <= '9')
		return (t[0] - '0') * 10 + (t[1] - '0');
	return 0;
}

static uint32_t total_len(const mod_t *m)
{
	uint32_t n = samples_at(m);
	int s;
	for (s = 1; s <= MOD_SLOTS; ++s)
		n += mod_sample_len(m, s);
	return n;
}

int mod_open(mod_t *m, uint8_t *buf, uint32_t len, uint32_t cap)
{
	if (len < MOD_HDR)
		return -1;
	m->buf = buf;
	m->cap = cap;
	m->ch = tag_channels(buf + 1080);
	if (m->ch < 1 || m->ch > 32)
		return -1;
	m->npat = count_patterns(m);
	if (total_len(m) > len)
		return -1;	/* cut short */
	m->len = total_len(m);
	return 0;
}

int mod_new(mod_t *m, uint8_t *buf, uint32_t cap)
{
	int8_t sq[32];
	if (cap < MOD_HDR + 1024 + 64)
		return -1;
	memset(buf, 0, MOD_HDR + 1024);
	memcpy(buf, "untitled", 8);
	buf[950] = 1;
	buf[951] = 127;
	memcpy(buf + 1080, "M.K.", 4);
	m->buf = buf;
	m->cap = cap;
	m->ch = 4;
	m->npat = 1;
	m->len = MOD_HDR + 1024;
	mod_waveform(1, sq, sizeof(sq));
	mod_set_sample(m, 1, sq, sizeof(sq), 48, 0, sizeof(sq));
	mod_set_sample_name(m, 1, "Square");
	return 0;
}

void mod_get(const mod_t *m, int pat, int row, int ch, mod_cell_t *c)
{
	const uint8_t *p = m->buf + MOD_HDR + (uint32_t)pat * pat_size(m) + ((uint32_t)row * (uint32_t)m->ch + (uint32_t)ch) * 4;
	int period = (p[0] & 0x0f) << 8 | p[1], i, best = -1, bd = 1 << 30;
	c->sample = (p[0] & 0xf0) | (p[2] >> 4);
	c->fx = p[2] & 0x0f;
	c->param = p[3];
	if (period) {	/* the nearest note (finetuned periods differ a little) */
		for (i = 0; i < MOD_NOTES; ++i) {
			int d = abs(period - periods[i]);
			if (d < bd) {
				bd = d;
				best = i;
			}
		}
	}
	c->note = best;
}

void mod_put(mod_t *m, int pat, int row, int ch, const mod_cell_t *c)
{
	uint8_t *p = m->buf + MOD_HDR + (uint32_t)pat * pat_size(m) + ((uint32_t)row * (uint32_t)m->ch + (uint32_t)ch) * 4;
	int period = c->note >= 0 && c->note < MOD_NOTES ? periods[c->note] : 0;
	p[0] = (uint8_t)((c->sample & 0xf0) | (period >> 8));
	p[1] = (uint8_t)period;
	p[2] = (uint8_t)(((c->sample & 0x0f) << 4) | (c->fx & 0x0f));
	p[3] = (uint8_t)c->param;
}

int mod_song_len(const mod_t *m) { return m->buf[950] ? m->buf[950] : 1; }
int mod_order(const mod_t *m, int pos) { return m->buf[952 + (pos & 127)]; }

/* open a gap of n bytes at off (n < 0: close one) */
static int shift(mod_t *m, uint32_t off, int32_t n)
{
	if (n > 0 && m->len + (uint32_t)n > m->cap)
		return -1;
	if (n > 0)
		memmove(m->buf + off + n, m->buf + off, m->len - off);
	else if (n < 0)
		memmove(m->buf + off, m->buf + off - n, m->len - off + n);
	m->len = (uint32_t)((int32_t)m->len + n);
	return 0;
}

/* the order table changed: store or drop patterns to match */
static int sync_patterns(mod_t *m, int had)
{
	int want = count_patterns(m);
	if (want > had) {	/* new, empty patterns */
		uint32_t at = MOD_HDR + (uint32_t)had * pat_size(m), n = (uint32_t)(want - had) * pat_size(m);
		if (shift(m, at, (int32_t)n))
			return -1;
		memset(m->buf + at, 0, n);
	} else if (want < had) {	/* patterns no longer used at the end */
		uint32_t at = MOD_HDR + (uint32_t)want * pat_size(m);
		shift(m, at, -(int32_t)((uint32_t)(had - want) * pat_size(m)));
	}
	m->npat = want;
	return 0;
}

int mod_set_order(mod_t *m, int pos, int pat)
{
	int had = m->npat, old;
	uint8_t keep[128];
	if (pos < 0 || pos >= mod_song_len(m) || pat < 0 || pat > m->npat || pat > 127)
		return -1;
	memcpy(keep, m->buf + 952, 128);
	old = m->buf[952 + pos];
	m->buf[952 + pos] = (uint8_t)pat;
	(void)old;
	if (sync_patterns(m, had)) {
		memcpy(m->buf + 952, keep, 128);
		return -1;
	}
	return 0;
}

int mod_insert_pos(mod_t *m, int pos, int pat)
{
	int n = mod_song_len(m), had = m->npat;
	uint8_t keep[128];
	if (n >= 128 || pos < 0 || pos > n || pat < 0 || pat > m->npat || pat > 127)
		return -1;
	memcpy(keep, m->buf + 952, 128);
	memmove(m->buf + 952 + pos + 1, m->buf + 952 + pos, (size_t)(127 - pos));
	m->buf[952 + pos] = (uint8_t)pat;
	m->buf[950] = (uint8_t)(n + 1);
	if (sync_patterns(m, had)) {
		memcpy(m->buf + 952, keep, 128);
		m->buf[950] = (uint8_t)n;
		return -1;
	}
	return 0;
}

int mod_delete_pos(mod_t *m, int pos)
{
	int n = mod_song_len(m), had = m->npat;
	if (n <= 1 || pos < 0 || pos >= n)
		return -1;
	memmove(m->buf + 952 + pos, m->buf + 952 + pos + 1, (size_t)(127 - pos));
	m->buf[952 + 127] = 0;
	m->buf[950] = (uint8_t)(n - 1);
	/* orders past the song length still count for the pattern total in
	 * the format: clear them so unused patterns can go */
	memset(m->buf + 952 + n - 1, 0, (size_t)(128 - (n - 1)));
	return sync_patterns(m, had);
}

const char *mod_sample_name(const mod_t *m, int slot, char out[23])
{
	int i;
	const uint8_t *h = shdr(m, slot);
	for (i = 0; i < 22; ++i)
		out[i] = (h[i] >= 32 && h[i] < 127) ? (char)h[i] : (h[i] ? '?' : 0);
	out[22] = 0;
	return out;
}

void mod_set_sample_name(mod_t *m, int slot, const char *name)
{
	uint8_t *h = shdr(m, slot);
	memset(h, 0, 22);
	memcpy(h, name, strlen(name) > 22 ? 22 : strlen(name));
}

uint32_t mod_sample_len(const mod_t *m, int slot) { return be16(shdr(m, slot) + 22) * 2; }
int mod_sample_volume(const mod_t *m, int slot) { return shdr(m, slot)[25]; }
void mod_set_sample_volume(mod_t *m, int slot, int vol) { shdr(m, slot)[25] = (uint8_t)(vol < 0 ? 0 : vol > 64 ? 64 : vol); }

const int8_t *mod_sample_data(const mod_t *m, int slot)
{
	uint32_t off = samples_at(m);
	int s;
	for (s = 1; s < slot; ++s)
		off += mod_sample_len(m, s);
	return (const int8_t *)(m->buf + off);
}

void mod_sample_loop(const mod_t *m, int slot, uint32_t *start, uint32_t *len)
{
	const uint8_t *h = shdr(m, slot);
	*start = be16(h + 26) * 2;
	*len = be16(h + 28) * 2;
	if (*len <= 2)
		*len = 0;	/* one word means no loop */
}

int mod_set_sample(mod_t *m, int slot, const int8_t *data, uint32_t len, int vol, uint32_t loop_start,
		   uint32_t loop_len)
{
	uint8_t *h = shdr(m, slot);
	uint32_t old = mod_sample_len(m, slot), off = (uint32_t)((const uint8_t *)mod_sample_data(m, slot) - m->buf);
	len &= ~1u;
	if (len > 131070)
		return -1;
	if (len > old && shift(m, off + old, (int32_t)(len - old)))
		return -1;
	if (len < old)
		shift(m, off + len, -(int32_t)(old - len));
	if (len)
		memcpy(m->buf + off, data, len);
	wbe16(h + 22, len / 2);
	h[24] = 0;	/* finetune */
	h[25] = (uint8_t)(vol < 0 ? 0 : vol > 64 ? 64 : vol);
	if (loop_len >= 4 && loop_start + loop_len <= len) {
		wbe16(h + 26, loop_start / 2);
		wbe16(h + 28, loop_len / 2);
	} else {
		wbe16(h + 26, 0);
		wbe16(h + 28, 1);
	}
	return 0;
}

const char *mod_title(const mod_t *m, char out[21])
{
	int i;
	for (i = 0; i < 20; ++i)
		out[i] = (m->buf[i] >= 32 && m->buf[i] < 127) ? (char)m->buf[i] : (m->buf[i] ? '?' : 0);
	out[20] = 0;
	return out;
}

void mod_set_title(mod_t *m, const char *t)
{
	memset(m->buf, 0, 20);
	memcpy(m->buf, t, strlen(t) > 20 ? 20 : strlen(t));
}

void mod_waveform(int kind, int8_t *out, uint32_t len)
{
	uint32_t i, seed = 12345;
	for (i = 0; i < len; ++i) {
		int v;
		uint32_t ph = i * 256 / len;	/* 0..255 through one cycle */
		switch (kind) {
		case 0: {	/* sine from a parabola pair: close enough, no maths library */
			int x = (int)(ph & 127) - 64;
			v = 127 - (x * x * 127) / 4096;
			v = ph < 128 ? v : -v;
			break;
		}
		case 1: v = ph < 128 ? 100 : -100; break;
		case 2: v = (int)ph - 128; break;
		case 3: v = ph < 128 ? (int)ph * 2 - 128 : 383 - (int)ph * 2; break;
		case 4: v = ph < 64 ? 100 : -100; break;
		default:
			seed = seed * 1103515245u + 12345u;
			v = (int)((seed >> 16) & 255) - 128;
			break;
		}
		out[i] = (int8_t)(v > 127 ? 127 : v < -128 ? -128 : v);
	}
}

const char *mod_note_name(int note, char out[4])
{
	static const char *const nm = "C-C#D-D#E-F-F#G-G#A-A#B-";
	if (note < 0 || note >= MOD_NOTES) {
		strcpy(out, "---");
		return out;
	}
	out[0] = nm[(note % 12) * 2];
	out[1] = nm[(note % 12) * 2 + 1];
	out[2] = (char)('1' + note / 12);
	out[3] = 0;
	return out;
}

int mod_period(int note) { return note >= 0 && note < MOD_NOTES ? periods[note] : 0; }

/* ---- note preview ---- */

static const int8_t *pv_data;
static uint32_t pv_len, pv_ls, pv_ll;
static uint64_t pv_pos, pv_step;	/* 32.32 */
static int pv_vol;
static volatile int pv_on;
static uint32_t pv_left;		/* frames left */

void modprev_start(const mod_t *m, int slot, int note, uint32_t rate)
{
	double hz;
	pv_on = 0;
	if (slot < 1 || slot > MOD_SLOTS || !mod_sample_len(m, slot) || note < 0)
		return;
	pv_data = mod_sample_data(m, slot);
	pv_len = mod_sample_len(m, slot);
	mod_sample_loop(m, slot, &pv_ls, &pv_ll);
	hz = 3546894.6 / periods[note];	/* PAL Amiga */
	pv_step = (uint64_t)(hz / rate * 4294967296.0);
	pv_pos = 0;
	pv_vol = mod_sample_volume(m, slot);
	pv_left = rate * 3 / 4;	/* three quarters of a second */
	pv_on = 1;
}

void modprev_stop(void) { pv_on = 0; }

void modprev_render(void *ctx, int16_t *lr, int frames)
{
	int i;
	(void)ctx;
	for (i = 0; i < frames; ++i) {
		int v = 0;
		if (pv_on) {
			uint32_t p = (uint32_t)(pv_pos >> 32);
			if (pv_ll && p >= pv_ls + pv_ll) {
				pv_pos -= (uint64_t)pv_ll << 32;
				p -= pv_ll;
			}
			if (p >= pv_len || !pv_left) {
				pv_on = 0;
			} else {
				int fade = pv_left < 512 ? (int)pv_left : 512;	/* no click at the end */
				v = pv_data[p] * pv_vol * 4 * fade / 512;
				pv_pos += pv_step;
				pv_left--;
			}
		}
		lr[2 * i] = lr[2 * i + 1] = (int16_t)v;
	}
}
