/*
 * simimod - PC test: play a .MOD or .SID through the same code as the
 * PicoCalc and write a WAV file, with what the screen would show.
 *
 *   make -C host && host/smwav SONG.MOD out.wav [rate] [seconds]
 *                   host/smwav TUNE.SID out.wav [rate] [seconds] [subtune]
 *                   host/smwav SONG.XM out.wav [rate] [seconds]   (.XM .IT .S3M)
 *                   host/smwav SONG.MID out.wav [rate] [seconds] [font.sf2]
 * (a SID has no end: 60 s unless seconds is given)
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <stdlib.h>
#include "zw.h"
#include <string.h>
#include <strings.h>
#include "modplay.h"
#include "sidplay.h"
#include "midiplay.h"
#include "xmplay.h"
#include "xmstore.h"
#include "psstore.h"
#include <sys/mman.h>

extern void *(*libxmp_sample_store)(const void *, int);
extern int (*libxmp_sample_owns)(const void *);
extern void *(*libxmp_stream_open)(int len);
extern int (*libxmp_stream_write)(const void *p, int len);
extern int (*libxmp_stream_close)(void);
static uint8_t *arena;
extern int (*libxmp_sample_external)(const void *p);
extern void (*libxmp_sample_fetch)(const void *src, void *dst, int n);
/* a fake PSRAM: its pointers are a reserved range nothing may touch */
static uint8_t *ps_mem;
static void ps_w(uint32_t a, const void *s, uint32_t n) { memcpy(ps_mem + a, s, n); }
static unsigned long long ps_bytes, ps_calls;
static void ps_r(uint32_t a, void *d, uint32_t n) { memcpy(d, ps_mem + a, n); ps_bytes += n; ps_calls++; }
static int fake_erase(uint32_t off) { memset(arena + off, 0xff, XMS_SECTOR); return 0; }
static int fake_program(uint32_t off, const uint8_t *b)
{
	uint32_t i;
	for (i = 0; i < XMS_SECTOR; ++i)
		arena[off + i] &= b[i];	/* as flash: bits only go to 0 */
	return 0;
}
static unsigned long cb_read(void *d, unsigned long sz, unsigned long n, void *f) { return fread(d, sz, n, f); }
static int cb_seek(void *f, long o, int w) { return fseek(f, o, w); }
static long cb_tell(void *f) { return ftell(f); }

static void wr32(FILE *f, uint32_t v) { fputc(v, f); fputc(v >> 8, f); fputc(v >> 16, f); fputc(v >> 24, f); }
static void wr16(FILE *f, uint16_t v) { fputc(v, f); fputc(v >> 8, f); }

int main(int argc, char **argv)
{
	FILE *f;
	uint8_t *data;
	long len;
	uint32_t rate = 32000, secs = 0, frames = 0, n, peak = 0;
	int16_t buf[512 * 2];
	modplay_info_t mi;
	int is_sid, is_mid, is_xm;
	uint8_t *fontdata = NULL;

	memset(&mi, 0, sizeof(mi));
	if (argc < 3) {
		fprintf(stderr, "usage: smwav SONG.MOD out.wav [rate] [seconds]\n");
		return 2;
	}
	if (argc > 3) rate = (uint32_t)atoi(argv[3]);
	if (argc > 4) secs = (uint32_t)atoi(argv[4]);
	f = fopen(argv[1], "rb");
	if (!f) { perror(argv[1]); return 1; }
	fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
	data = malloc((size_t)len);
	if (fread(data, 1, (size_t)len, f) != (size_t)len) return 1;
	fclose(f);
	{
		const char *dot = strrchr(argv[1], '.');
		is_sid = dot && !strcasecmp(dot, ".sid");
		is_mid = dot && (!strcasecmp(dot, ".mid") || !strcasecmp(dot, ".midi"));
		is_xm = dot && (!strcasecmp(dot, ".xm") || !strcasecmp(dot, ".it") || !strcasecmp(dot, ".s3m"));
	}
	if (is_xm) {
		free(data);	/* read through callbacks instead */
		data = NULL;
		/* as on the PicoCalc: read through callbacks, samples into a
		 * flash-like store; loaded twice, so the second time finds the
		 * samples already there and writes nothing */
		xmplay_info_t xi;
		int pass, r = 0;
		static xms_dev_t d;
		static FILE *xf;
		d.cap = 1536u * 1024u;
		arena = malloc(d.cap);
		memset(arena, 0xff, d.cap);
		d.base = arena;
		d.erase = fake_erase;
		d.program = fake_program;
		libxmp_sample_owns = xmstore_owns;
		for (pass = 0; pass < 2; ++pass) {
			static const xmplay_io_t io = { cb_read, cb_seek, cb_tell };
			xf = fopen(argv[1], "rb");
			xmstore_begin(&d);
			if (getenv("SM_PSRAM")) {	/* as the PicoCalc with its PSRAM */
				static ps_dev_t pd;
				if (!ps_mem) {
					ps_mem = malloc(8u << 20);
					pd.base = (uintptr_t)mmap(NULL, 8u << 20, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
					pd.size = 8u << 20;
					pd.write = ps_w;
					pd.read = ps_r;
					pd.keep_small = getenv("SM_KEEP") ? (uint32_t)atoi(getenv("SM_KEEP")) : 0;
					pd.ram_budget = 96 * 1024;
				}
				psstore_begin(&pd);
				libxmp_sample_store = psstore_put;
				libxmp_stream_open = psstore_open;
				libxmp_stream_write = psstore_write;
				libxmp_stream_close = psstore_close;
				libxmp_sample_owns = psstore_owns;
				libxmp_sample_external = psstore_owns;
				libxmp_sample_fetch = psstore_fetch;
			} else if (!getenv("SM_NOSTORE")) {
				libxmp_sample_store = xmstore_put;
				libxmp_stream_open = xmstore_open;
				libxmp_stream_write = xmstore_write;
				libxmp_stream_close = xmstore_close;
			}
			r = xmplay_open_cb(xf, &io, rate);
			libxmp_sample_store = NULL;
			libxmp_stream_open = NULL;
			if (xmstore_end())
				r = -99;
			fclose(xf);
			if (getenv("SM_PSRAM"))
				printf("load %d: %d, %lu KB of samples in PSRAM, %lu KB kept in RAM\n", pass + 1, r,
				       (unsigned long)(psstore_used() / 1024), (unsigned long)(psstore_in_ram() / 1024));
			else
				printf("load %d: %d, %lu KB of samples in the store, %lu KB written\n", pass + 1, r,
				       (unsigned long)(xmstore_used() / 1024), (unsigned long)(xmstore_written() / 1024));
			if (r < 0) {
				fprintf(stderr, "%s: cannot play (%d)\n", argv[1], r);
				return 1;
			}
		}
		xmplay_info(&xi);
		printf("%s \"%s\", %d channels, %d positions, %lu.%03lu s\n",
		       xi.format, xi.title, xi.channels, xi.seq_len, (unsigned long)(xi.length_ms / 1000),
		       (unsigned long)(xi.length_ms % 1000));
	} else if (is_mid) {
		extern const uint8_t basicfont[];
		extern const uint32_t basicfont_len;
		const uint8_t *fp = basicfont;
		uint32_t fl = basicfont_len;
		midiplay_info_t mf;
		if (argc > 5) {
			FILE *ff = fopen(argv[5], "rb");
			long n;
			if (!ff) { perror(argv[5]); return 1; }
			fseek(ff, 0, SEEK_END); n = ftell(ff); fseek(ff, 0, SEEK_SET);
			fontdata = malloc((size_t)n);
			if (fread(fontdata, 1, (size_t)n, ff) != (size_t)n) return 1;
			fclose(ff);
			fp = fontdata;
			fl = (uint32_t)n;
		}
		if (midiplay_open(data, (uint32_t)len, fp, fl, rate) < 0) {
			fprintf(stderr, "%s: cannot play (bad file or font)\n", argv[1]);
			return 1;
		}
		midiplay_info(&mf);
		printf("MIDI \"%s\", %lu.%03lu s\n", mf.title, (unsigned long)(mf.length_ms / 1000), (unsigned long)(mf.length_ms % 1000));
	} else if (is_sid) {
		sidplay_info_t si;
		if (sidplay_open(data, (uint32_t)len, rate, argc > 5 ? atoi(argv[5]) : 0) < 0) {
			fprintf(stderr, "%s: not a SID file\n", argv[1]);
			return 1;
		}
		sidplay_info(&si);
		printf("\"%s\" by %s (%s), subtune %d of %d, %d x %d%s\n", si.title, si.author, si.released,
		       si.subtune, si.subtunes, si.chips, si.model, si.rsid ? ", RSID" : "");
		if (!secs)
			secs = 60;
	} else {
		if (modplay_open(data, (uint32_t)len, rate) < 0) {
			fprintf(stderr, "%s: not a module\n", argv[1]);
			return 1;
		}
		modplay_info(&mi);
		printf("title \"%s\", %d channels, %d positions, %lu.%03lu s\n", mi.title, mi.channels, mi.seq_len,
		       (unsigned long)(mi.length_ms / 1000), (unsigned long)(mi.length_ms % 1000));
	}
	f = fopen(argv[2], "wb");
	fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, f);
	wr32(f, 16); wr16(f, 1); wr16(f, 2); wr32(f, rate); wr32(f, rate * 4); wr16(f, 4); wr16(f, 16);
	fwrite("data\0\0\0\0", 1, 8, f);
	for (;;) {
		if (is_xm)
			xmplay_render(NULL, buf, 512);
		else if (is_mid)
			midiplay_render(NULL, buf, 512);
		else if (is_sid)
			sidplay_render(NULL, buf, 512);
		else
			modplay_render(NULL, buf, 512);
		for (n = 0; n < 1024; ++n) {
			uint32_t a = (uint32_t)(buf[n] < 0 ? -buf[n] : buf[n]);
			if (a > peak) peak = a;
			wr16(f, (uint16_t)buf[n]);
		}
		frames += 512;
		if (is_xm) {
			xmplay_info_t xi;
			xmplay_info(&xi);
			mi.ended = xi.ended;
			mi.seq_pos = xi.seq_pos;
			mi.row = xi.row;
			mi.played_ms = xi.played_ms;
		} else if (is_mid) {
			midiplay_info_t mf;
			midiplay_info(&mf);
			mi.ended = mf.ended;
		} else if (!is_sid)
			modplay_info(&mi);
		if (secs ? frames >= secs * rate : mi.ended)
			break;
	}
	if (ps_calls)
		printf("PSRAM: %llu KB read in %llu fetches: %llu KB/s, %llu fetches/s\n", ps_bytes / 1024, ps_calls,
		       ps_bytes / 1024 * rate / (frames ? frames : 1), ps_calls * rate / (frames ? frames : 1));
	fseek(f, 4, SEEK_SET); wr32(f, 36 + frames * 4);
	fseek(f, 40, SEEK_SET); wr32(f, frames * 4);
	fclose(f);
	printf("wrote %lu frames (%lu s), peak %lu, ended at position %d row %d, time shown %lu s\n",
	       (unsigned long)frames, (unsigned long)(frames / rate), (unsigned long)peak, mi.seq_pos, mi.row,
	       (unsigned long)(mi.played_ms / 1000));
	return 0;
}
