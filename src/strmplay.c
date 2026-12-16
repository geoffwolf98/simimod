/*
 * simimod - .WAV, .MP3 and .FLAC playback (see strmplay.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "zw.h"
#include "strmplay.h"
#include "dr_wav.h"
#include "dr_flac.h"
#include "dr_mp3.h"

void sm_drmp3_reposition(drmp3 *p, drmp3_uint64 byte, drmp3_uint64 frame);

#define MAX_RATE  48000
#define MAX_HALF  96000			/* 48001..96000 Hz: halved (see halve) */
#define MAX_CH    8
#define TMP_F     512			/* frames decoded at a time */
#define NEED_WAV  16384			/* bytes waiting before a decode */
#define NEED_MP3  16384
#define NEED_FLAC 32768			/* the largest FLAC frame, about */

static strm_io_t io;
static int type = -1;
static drwav *wav;
static drflac *flac;
static drmp3 *mp3;
static int16_t *tmp;			/* TMP_F frames, up to MAX_CH channels */
static int tmp_n, tmp_at;		/* frames in tmp, and used */
static int chans;
static uint32_t rate;
static uint64_t total;			/* frames, 0 unknown */
static volatile uint64_t played;	/* frames given out */
static volatile uint32_t starved;
static volatile int ended;
static size_t need;
static char title[96], artist[96], format[64];

/* ---- 88.2/96 kHz: halved to 44.1/48 kHz ----
 * A 39-tap half-band low-pass (Kaiser windowed sinc, beta 6; designed
 * with scipy.signal.firwin), then every other frame kept.  Flat to
 * 0.1 dB up to 20 kHz, down 38 dB at 28 kHz and 65 dB past 30 kHz.
 * Half-band: every other tap is 0, and the middle one is 1/2, so 10
 * multiplies per channel per frame out.  Q15, the taps sum to 1. */
#define HB_TAPS 39
#define HB_HIST (HB_TAPS - 1)		/* frames kept from the last call */
static const int16_t hb[10] = {		/* taps 0, 2, .. 18 (= 38, 36, .. 20) */
	-8, 35, -89, 187, -349, 606, -1015, 1721, -3246, 10350
};
static int dec = 1;			/* 2: halving */
static int16_t *hw;			/* stereo: HB_HIST + TMP_F frames */
static int16_t *hout;			/* stereo: TMP_F / 2 + 1 frames */
static int hph;				/* 1: the next frame in makes one out */

/* ---- the io as each library wants it (same shapes for all three) ---- */

static size_t cb_read(void *ud, void *dst, size_t n)
{
	(void)ud;
	return io.read(io.ud, dst, n);
}

static drwav_bool32 cb_seek(void *ud, int off, int origin)
{
	/* the three libraries' origins are SET, CUR, END in that order */
	(void)ud;
	return io.seek(io.ud, off, origin == 0 ? SEEK_SET : origin == 1 ? SEEK_CUR : SEEK_END) == 0;
}

static drwav_bool32 cb_tell(void *ud, drwav_int64 *pos)
{
	(void)ud;
	*pos = io.tell(io.ud);
	return *pos >= 0;
}

/* ---- tags ---- */

/* Latin-1, UTF-16 (with or without BOM) or UTF-8 into UTF-8 */
static void tag_text(char *d, size_t dn, const uint8_t *s, size_t n, int enc)
{
	size_t o = 0, i = 0;
	int be = enc == 2;
	if (enc == 1 && n >= 2) {
		be = s[0] == 0xfe;
		i = 2;
	}
	while (i < n && o + 4 < dn) {
		uint32_t c;
		if (enc == 1 || enc == 2) {
			if (i + 1 >= n)
				break;
			c = be ? (uint32_t)s[i] << 8 | s[i + 1] : (uint32_t)s[i + 1] << 8 | s[i];
			i += 2;
		} else if (enc == 3) {
			d[o++] = (char)s[i++];	/* already UTF-8 */
			if (!d[o - 1])
				break;
			continue;
		} else {
			c = s[i++];
		}
		if (!c)
			break;
		if (c < 0x80) {
			d[o++] = (char)c;
		} else if (c < 0x800) {
			d[o++] = (char)(0xc0 | c >> 6);
			d[o++] = (char)(0x80 | (c & 0x3f));
		} else {
			d[o++] = (char)(0xe0 | c >> 12);
			d[o++] = (char)(0x80 | (c >> 6 & 0x3f));
			d[o++] = (char)(0x80 | (c & 0x3f));
		}
	}
	d[o] = 0;
	while (o && d[o - 1] == ' ')
		d[--o] = 0;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t syncsafe(const uint8_t *p) { return (uint32_t)p[0] << 21 | p[1] << 14 | p[2] << 7 | p[3]; }

static void id3v2(const uint8_t *t, size_t n)
{
	int ver;
	size_t at = 10;
	if (n < 10 || memcmp(t, "ID3", 3))
		return;
	ver = t[3];
	if (t[5] & 0x40 && ver >= 3)	/* extended header */
		at += ver == 4 ? syncsafe(t + 10) : be32(t + 10) + 4;
	while (at + (ver == 2 ? 6 : 10) <= n) {
		const uint8_t *f = t + at;
		size_t len, h = ver == 2 ? 6 : 10;
		char *dst = NULL;
		if (!f[0])
			break;
		len = ver == 2 ? (size_t)(f[3] << 16 | f[4] << 8 | f[5]) : ver == 4 ? syncsafe(f + 4) : be32(f + 4);
		if (at + h + len > n)
			break;
		if (ver == 2 ? !memcmp(f, "TT2", 3) : !memcmp(f, "TIT2", 4))
			dst = title;
		else if (ver == 2 ? !memcmp(f, "TP1", 3) : !memcmp(f, "TPE1", 4))
			dst = artist;
		if (dst && len > 1 && !dst[0])
			tag_text(dst, sizeof(title), f + h + 1, len - 1, f[h]);
		at += h + len;
	}
}

static void on_mp3_meta(void *ud, const drmp3_metadata *m)
{
	const uint8_t *p = m->pRawData;
	(void)ud;
	if (m->type == DRMP3_METADATA_TYPE_ID3V2) {
		id3v2(p, m->rawDataSize);
	} else if (m->type == DRMP3_METADATA_TYPE_ID3V1 && m->rawDataSize >= 128) {
		if (!title[0])
			tag_text(title, sizeof(title), p + 3, 30, 0);
		if (!artist[0])
			tag_text(artist, sizeof(artist), p + 33, 30, 0);
	}
}

static void on_flac_meta(void *ud, drflac_metadata *m)
{
	drflac_vorbis_comment_iterator it;
	const char *c;
	drflac_uint32 len;
	(void)ud;
	if (m->type != DRFLAC_METADATA_BLOCK_TYPE_VORBIS_COMMENT)
		return;
	drflac_init_vorbis_comment_iterator(&it, m->data.vorbis_comment.commentCount, m->data.vorbis_comment.pComments);
	while ((c = drflac_next_vorbis_comment(&it, &len)) != NULL) {
		char *dst = NULL;
		size_t k = 0;
		if (len > 6 && !strncasecmp(c, "TITLE=", 6))
			dst = title, k = 6;
		else if (len > 7 && !strncasecmp(c, "ARTIST=", 7))
			dst = artist, k = 7;
		if (dst && !dst[0])
			tag_text(dst, sizeof(title), (const uint8_t *)c + k, len - k, 3);
	}
}

/* ---- the MP3 header: bit rate, for CBR length and seeking ---- */

static int mp3_kbps(void)
{
	static const uint16_t v1[16] = { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0 };
	static const uint16_t v2[16] = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0 };
	uint8_t b[2048];
	int64_t was = io.tell(io.ud);
	size_t n, i;
	int k = 0;
	if (was < 0 || io.seek(io.ud, (int64_t)mp3->streamStartOffset, SEEK_SET))
		return 0;
	n = io.read(io.ud, b, sizeof(b));
	for (i = 0; i + 3 < n; ++i)
		if (b[i] == 0xff && (b[i + 1] & 0xe6) == 0xe2) {	/* sync, layer III */
			int v = b[i + 1] >> 3 & 3, x = b[i + 2] >> 4;
			k = v == 3 ? v1[x] : v2[x];
			break;
		}
	io.seek(io.ud, was, SEEK_SET);
	return k;
}

static int kbps;

/* ---- open, close ---- */

void strm_close(void)
{
	if (wav) {
		drwav_uninit(wav);
		free(wav);
		wav = NULL;
	}
	if (flac) {
		drflac_close(flac);
		flac = NULL;
	}
	if (mp3) {
		drmp3_uninit(mp3);
		free(mp3);
		mp3 = NULL;
	}
	free(tmp);
	tmp = NULL;
	free(hw);
	hw = NULL;
	free(hout);
	hout = NULL;
	dec = 1;
	type = -1;
}

static const char *chan_name(int c)
{
	return c == 1 ? "mono" : c == 2 ? "stereo" : "multichannel";
}

static void khz(char *d, size_t n, uint32_t r)
{
	if (r % 100)
		snprintf(d, n, "%lu.%02lu kHz", (unsigned long)(r / 1000), (unsigned long)(r % 1000 / 10));
	else if (r % 1000)
		snprintf(d, n, "%lu.%lu kHz", (unsigned long)(r / 1000), (unsigned long)(r % 1000 / 100));
	else
		snprintf(d, n, "%lu kHz", (unsigned long)(r / 1000));
}

int strm_open(int t, const strm_io_t *i)
{
	char k[16];
	strm_close();
	io = *i;
	title[0] = artist[0] = format[0] = 0;
	total = 0;
	played = 0;
	starved = 0;
	ended = 0;
	tmp_n = tmp_at = 0;
	kbps = 0;
	if (t == STRM_WAV) {
		wav = malloc(sizeof(*wav));
		if (!wav)
			return ZW_ENOMEM;
		if (!drwav_init(wav, cb_read, (drwav_seek_proc)cb_seek, (drwav_tell_proc)cb_tell, NULL, NULL)) {
			free(wav);
			wav = NULL;
			return ZW_EFORMAT;
		}
		chans = wav->channels;
		rate = wav->sampleRate;
		total = wav->totalPCMFrameCount;
		need = NEED_WAV;
		khz(k, sizeof(k), rate);
		snprintf(format, sizeof(format), "WAV %s, %u bit, %s %s",
			 wav->translatedFormatTag == DR_WAVE_FORMAT_PCM ? "PCM" :
			 wav->translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT ? "float" :
			 wav->translatedFormatTag == DR_WAVE_FORMAT_ADPCM ? "MS ADPCM" :
			 wav->translatedFormatTag == DR_WAVE_FORMAT_DVI_ADPCM ? "IMA ADPCM" :
			 wav->translatedFormatTag == DR_WAVE_FORMAT_ALAW ? "A-law" :
			 wav->translatedFormatTag == DR_WAVE_FORMAT_MULAW ? "u-law" : "?",
			 wav->bitsPerSample, k, chan_name(chans));
	} else if (t == STRM_FLAC) {
		flac = drflac_open_with_metadata(cb_read, (drflac_seek_proc)cb_seek, (drflac_tell_proc)cb_tell, on_flac_meta, NULL, NULL);
		if (!flac)
			return ZW_EFORMAT;
		chans = flac->channels;
		rate = flac->sampleRate;
		total = flac->totalPCMFrameCount;
		need = NEED_FLAC;
		khz(k, sizeof(k), rate);
		snprintf(format, sizeof(format), "FLAC %u bit, %s %s", flac->bitsPerSample, k, chan_name(chans));
	} else {
		mp3 = malloc(sizeof(*mp3));
		if (!mp3)
			return ZW_ENOMEM;
		if (!drmp3_init(mp3, cb_read, (drmp3_seek_proc)cb_seek, (drmp3_tell_proc)cb_tell, on_mp3_meta, NULL, NULL)) {
			free(mp3);
			mp3 = NULL;
			return ZW_EFORMAT;
		}
		chans = mp3->channels;
		rate = mp3->sampleRate;
		need = NEED_MP3;
		kbps = mp3_kbps();
		if (mp3->totalPCMFrameCount != DRMP3_UINT64_MAX)
			total = mp3->totalPCMFrameCount - mp3->delayInPCMFrames - mp3->paddingInPCMFrames;
		else if (kbps)	/* constant bit rate: from the size */
			total = (mp3->streamLength - mp3->streamStartOffset) * 8 / (uint64_t)kbps * rate / 1000;
		khz(k, sizeof(k), rate);
		if (mp3->isVBR || !kbps)
			snprintf(format, sizeof(format), "MP3 VBR, %s %s", k, chan_name(chans));
		else
			snprintf(format, sizeof(format), "MP3 %d kbps, %s %s", kbps, k, chan_name(chans));
	}
	type = t;
	if (chans < 1 || chans > MAX_CH || rate < 4000) {
		strm_close();
		return ZW_EFORMAT;
	}
	if (rate > MAX_RATE) {
		if (rate > MAX_HALF || t == STRM_MP3) {
			strm_close();
			return ZW_EUNSUPPORTED;
		}
		dec = 2;
		khz(k, sizeof(k), rate / 2);
		snprintf(format + strlen(format), sizeof(format) - strlen(format), ", to %s", k);
	}
	tmp = malloc((size_t)TMP_F * chans * sizeof(int16_t));
	if (dec == 2) {
		hw = calloc((size_t)(HB_HIST + TMP_F) * 2, sizeof(int16_t));
		hout = malloc((size_t)(TMP_F / 2 + 1) * 2 * sizeof(int16_t));
		hph = 0;
	}
	if (!tmp || (dec == 2 && (!hw || !hout))) {
		strm_close();
		return ZW_ENOMEM;
	}
	return ZW_OK;
}

uint32_t strm_rate(void) { return rate / dec; }	/* what it plays at */
int strm_halved(void) { return dec == 2; }

/* ---- playing (core 1) ---- */

static int read_frames(int16_t *d)
{
	uint64_t n = 0;
	if (type == STRM_WAV)
		n = drwav_read_pcm_frames_s16(wav, TMP_F, d);
	else if (type == STRM_FLAC)
		n = drflac_read_pcm_frames_s16(flac, TMP_F, d);
	else if (type == STRM_MP3)
		n = drmp3_read_pcm_frames_s16(mp3, TMP_F, d);
	return (int)n;
}

/* n new stereo frames at hw + HB_HIST into hout; the frames out */
#ifdef SIMIMOD_PICO
__attribute__((section(".time_critical.strmh"), noinline))
#endif
static int halve(int n)
{
	const int16_t *x = hw;		/* x[0] is the oldest frame the taps reach */
	int16_t *o = hout;
	int i, m = 0;
	for (i = 0; i < n; ++i, x += 2) {
		int c;
		if (!(hph ^= 1))
			continue;
		for (c = 0; c < 2; ++c) {
			const int16_t *a = x + c, *b = x + c + 2 * HB_HIST;
			int32_t acc = (int32_t)a[2 * 19] << 14;	/* the middle: 1/2 */
			int j;
			for (j = 0; j < 10; ++j, a += 4, b -= 4)
				acc += hb[j] * ((int32_t)*a + *b);
			acc = (acc + 16384) >> 15;
			o[c] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
		}
		o += 2;
		++m;
	}
	memmove(hw, hw + 2 * n, (size_t)HB_HIST * 4);	/* the newest are the history */
	return m;
}

/* frames into tmp (or hout, halving); 0 or less at the end or dry */
static int decode(void)
{
	int n, m;
	if (dec == 1)
		return read_frames(tmp);
	do {
		int16_t *w = hw + 2 * HB_HIST;
		n = read_frames(chans == 2 ? w : tmp);
		if (n <= 0)
			return n;
		if (chans != 2) {
			const int16_t *s = tmp;
			int j;
			for (j = 0; j < n; ++j, s += chans, w += 2) {
				w[0] = s[0];
				w[1] = chans == 1 ? s[0] : s[1];
			}
		}
		m = halve(n);
	} while (!m);
	return m;
}

#ifdef SIMIMOD_PICO	/* from RAM, as the other players' inner loops */
__attribute__((section(".time_critical.strm"), noinline))
#endif
void strm_render(void *ctx, int16_t *lr, int frames)
{
	(void)ctx;
	while (frames > 0) {
		int n, j, ch;
		const int16_t *s;
		if (tmp_at == tmp_n) {
			if (type < 0 || ended) {
				memset(lr, 0, (size_t)frames * 4);
				return;
			}
			if (!io.ready(io.ud, need)) {	/* the card is behind */
				memset(lr, 0, (size_t)frames * 4);
				starved++;
				return;
			}
			tmp_n = decode();
			tmp_at = 0;
			if (tmp_n <= 0) {
				tmp_n = 0;
				if (io.ready(io.ud, (size_t)-1)) {	/* all of the file read */
					ended = 1;
				} else {
					if (mp3)
						mp3->atEnd = DRMP3_FALSE;	/* it ran dry: carry on */
					starved++;
				}
				memset(lr, 0, (size_t)frames * 4);
				return;
			}
		}
		n = tmp_n - tmp_at < frames ? tmp_n - tmp_at : frames;
		ch = dec == 2 ? 2 : chans;
		s = (dec == 2 ? hout : tmp) + (size_t)tmp_at * ch;
		if (ch == 1) {
			for (j = 0; j < n; ++j) {
				lr[0] = lr[1] = s[j];
				lr += 2;
			}
		} else if (ch == 2) {
			memcpy(lr, s, (size_t)n * 4);
			lr += 2 * n;
		} else {
			for (j = 0; j < n; ++j, s += ch) {	/* the front pair */
				lr[0] = s[0];
				lr[1] = s[1];
				lr += 2;
			}
		}
		tmp_at += n;
		frames -= n;
		played += (uint64_t)n;
	}
}

/* ---- seeking (core 0, stopped) ---- */

int strm_seek_ms(uint32_t ms)
{
	uint64_t f = (uint64_t)ms * rate / 1000;
	int ok = 0;
	if (type < 0)
		return -1;
	if (total && f >= total)
		f = total ? total - 1 : 0;
	if (type == STRM_WAV) {
		ok = drwav_seek_to_pcm_frame(wav, f);
	} else if (type == STRM_FLAC) {
		ok = drflac_seek_to_pcm_frame(flac, f);
	} else {
		/* by bytes: exact for CBR, near enough for VBR; minimp3 finds
		 * the next frame from there */
		uint64_t start = mp3->streamStartOffset, len = mp3->streamLength - start, at;
		if (!total)
			return -1;
		at = start + len * f / total;
		ok = io.seek(io.ud, (int64_t)at, SEEK_SET) == 0;
		if (ok)
			sm_drmp3_reposition(mp3, at, f);
	}
	if (!ok)
		return -1;
	played = f / dec;
	tmp_n = tmp_at = 0;
	ended = 0;
	if (dec == 2) {	/* the history is from elsewhere in the file */
		memset(hw, 0, (size_t)HB_HIST * 4);
		hph = 0;
	}
	return 0;
}

uint64_t strm_played_frames(void) { return played; }

void strm_info(strm_info_t *si)
{
	memset(si, 0, sizeof(*si));
	if (type < 0)
		return;
	strcpy(si->title, title);
	strcpy(si->artist, artist);
	strcpy(si->format, format);
	si->played_ms = rate ? (uint32_t)(played * dec * 1000 / rate) : 0;
	si->length_ms = rate ? (uint32_t)(total * 1000 / rate) : 0;
	si->starved = starved;
	si->ended = ended;
}
