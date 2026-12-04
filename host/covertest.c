/* simimod host test: cover_load on a file, the result as a PPM.
 * covertest FILE OUT.ppm   Licence: 0BSD (see COPYING). */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <libgen.h>
#include "cover.h"
static FILE *f;
static int o(void *c, const char *p) { (void)c; f = fopen(p, "rb"); return f ? 0 : -1; }
static size_t r(void *c, void *d, size_t n) { (void)c; return fread(d, 1, n, f); }
static int s(void *c, uint32_t off) { (void)c; return fseek(f, (long)off, SEEK_SET); }
static void cl(void *c) { (void)c; fclose(f); }
int main(int argc, char **argv)
{
	static uint8_t px[120 * 120];
	cover_io_t io = { o, r, s, cl, NULL };
	char d[300];
	const char *from, *dot = strrchr(argv[1], '.');
	int w, h, x, y, k = !strcasecmp(dot, ".mp3") ? COVER_MP3 : !strcasecmp(dot, ".flac") ? COVER_FLAC : COVER_OTHER;
	FILE *out;
	strcpy(d, argv[1]);
	if (cover_load(&io, argv[1], dirname(d), k, 120, px, &w, &h, &from)) {
		printf("%s: no cover\n", argv[1]);
		return 1;
	}
	printf("%s: %dx%d, %s\n", argv[1], w, h, from);
	out = fopen(argv[2], "wb");
	fprintf(out, "P6 %d %d 255\n", w, h);
	for (y = 0; y < h; ++y)
		for (x = 0; x < w; ++x) {
			uint8_t c = px[y * 120 + x], rgb[3] = { (uint8_t)((c >> 5) * 255 / 7), (uint8_t)(((c >> 2) & 7) * 255 / 7), (uint8_t)((c & 3) * 255 / 3) };
			fwrite(rgb, 1, 3, out);
		}
	fclose(out);
	return 0;
}
