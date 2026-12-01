/*
 * simimod host test: .WAV/.MP3/.FLAC through strmplay to a WAV file.
 *
 *   strmtest IN out.wav            straight
 *   strmtest IN out.wav starve     through a fake ring that is often short
 *   strmtest IN out.wav seek MS    seek to MS first
 *
 * With starve, only the frames each render call really gave are kept, so
 * the output should match the straight one exactly.
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "strmplay.h"

static FILE *f;
static int64_t fsize;
static int starve_mode;
static int64_t fed;	/* fake ring: file bytes "fed" so far */
static int ringmode;

static size_t rd(void *ud, void *d, size_t n)
{
	(void)ud;
	if (ringmode) {
		int64_t pos = ftell(f), avail = fed - pos;
		if (avail < 0)
			avail = 0;
		if ((int64_t)n > avail)
			n = (size_t)avail;
	}
	return fread(d, 1, n, f);
}
static int sk(void *ud, int64_t o, int w) { (void)ud; return fseek(f, (long)o, w); }
static int64_t tl(void *ud) { (void)ud; return ftell(f); }
static int ready(void *ud, size_t need)
{
	int64_t pos = ftell(f);
	(void)ud;
	if (!ringmode)
		return 1;
	if (fed >= fsize)
		return 1;
	return need != (size_t)-1 && fed - pos >= (int64_t)need;
}

int main(int argc, char **argv)
{
	strm_io_t io;
	strm_info_t si;
	const char *dot = strrchr(argv[1], '.');
	int t = !strcasecmp(dot, ".mp3") ? STRM_MP3 : !strcasecmp(dot, ".flac") ? STRM_FLAC : STRM_WAV;
	int r;
	FILE *o;
	uint32_t frames = 0, rate;
	int16_t buf[1024 * 2];

	f = fopen(argv[1], "rb");
	fseek(f, 0, SEEK_END);
	fsize = ftell(f);
	fseek(f, 0, SEEK_SET);
	starve_mode = argc > 3 && !strcmp(argv[3], "starve");
	io.read = rd;
	io.seek = sk;
	io.tell = tl;
	io.ready = ready;
	io.size = fsize;
	io.ud = NULL;
	r = strm_open(t, &io);
	if (r) {
		printf("%s: open %d\n", argv[1], r);
		return 1;
	}
	if (argc > 4 && !strcmp(argv[3], "seek"))
		printf("seek %d\n", strm_seek_ms((uint32_t)atoi(argv[4])));
	rate = strm_rate();
	strm_info(&si);
	printf("%s: %s, title \"%s\", artist \"%s\", %u.%03u s\n", argv[1], si.format, si.title, si.artist,
	       si.length_ms / 1000, si.length_ms % 1000);
	o = fopen(argv[2], "wb");
	fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, o);
	{
		uint8_t h[16] = { 16, 0, 0, 0, 1, 0, 2, 0 };
		uint32_t br = rate * 4;
		memcpy(h + 8, &rate, 4);
		memcpy(h + 12, &br, 4);
		fwrite(h, 1, 16, o);
		fwrite("\4\0\20\0data\0\0\0\0", 1, 12, o);
	}
	if (starve_mode) {
		ringmode = 1;
		fed = ftell(f);
	}
	uint64_t last = strm_played_frames();
	for (;;) {
		uint64_t p, k;
		if (starve_mode)	/* the card gives 0 to 40 KB between calls */
			fed += rand() % 3 == 0 ? 0 : rand() % 40000;
		strm_render(NULL, buf, 1024);
		p = strm_played_frames();	/* frames really given: the step */
		k = p - last;
		last = p;
		fwrite(buf, 4, (size_t)k, o);
		frames += (uint32_t)k;
		strm_info(&si);
		if (si.ended)
			break;
	}
	strm_info(&si);
	printf("  %u frames, starved %u\n", frames, si.starved);
	{
		uint32_t d = frames * 4, rr = d + 36;
		fseek(o, 4, SEEK_SET);
		fwrite(&rr, 4, 1, o);
		fseek(o, 40, SEEK_SET);
		fwrite(&d, 4, 1, o);
	}
	fclose(o);
	strm_close();
	return 0;
}
