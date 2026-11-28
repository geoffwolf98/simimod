/*
 * simimod - PC test: play a .MOD or .SID through the same code as the
 * PicoCalc and write a WAV file, with what the screen would show.
 *
 *   make -C host && host/smwav SONG.MOD out.wav [rate] [seconds]
 *                   host/smwav TUNE.SID out.wav [rate] [seconds] [subtune]
 * (a SID has no end: 60 s unless seconds is given)
 */
#include <stdio.h>
#include <stdlib.h>
#include "zw.h"
#include <string.h>
#include <strings.h>
#include "modplay.h"
#include "sidplay.h"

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
	int is_sid;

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
	}
	if (is_sid) {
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
		if (is_sid)
			sidplay_render(NULL, buf, 512);
		else
			modplay_render(NULL, buf, 512);
		for (n = 0; n < 1024; ++n) {
			uint32_t a = (uint32_t)(buf[n] < 0 ? -buf[n] : buf[n]);
			if (a > peak) peak = a;
			wr16(f, (uint16_t)buf[n]);
		}
		frames += 512;
		if (!is_sid)
			modplay_info(&mi);
		if (secs ? frames >= secs * rate : mi.ended)
			break;
	}
	fseek(f, 4, SEEK_SET); wr32(f, 36 + frames * 4);
	fseek(f, 40, SEEK_SET); wr32(f, frames * 4);
	fclose(f);
	printf("wrote %lu frames (%lu s), peak %lu, ended at position %d row %d, time shown %lu s\n",
	       (unsigned long)frames, (unsigned long)(frames / rate), (unsigned long)peak, mi.seq_pos, mi.row,
	       (unsigned long)(mi.played_ms / 1000));
	return 0;
}
