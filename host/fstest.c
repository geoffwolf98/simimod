/*
 * simimod - PC test of the card code (FatFs, song length cache) on a
 * card image:  make -C host fstest && host/fstest card.img
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zw.h"
#include "ff.h"
#include "store.h"
#include "sm_md5.h"
#include "songlen.h"
#include "lencache.h"

static int prog(void *c, uint32_t d, uint32_t t) { (void)c; (void)d; (void)t; return 0; }

int main(int argc, char **argv)
{
	static FATFS fs;
	DIR d;
	FILINFO fi;
	char note[80], path[300];
	sl_want_t w[64];
	int n = 0, i, r, pass;
	if (argc > 1)
		setenv("SM_IMAGE", argv[1], 1);
	if (f_mount(&fs, "", 1) != FR_OK) {
		printf("mount failed\n");
		return 1;
	}
	if (f_opendir(&d, "/SIMIMOD") != FR_OK) {
		printf("no /SIMIMOD\n");
		return 1;
	}
	while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
		uint8_t *b;
		uint32_t sz;
		const char *dot = strrchr(fi.fname, '.');
		printf("  %-40s %8lu %s\n", fi.fname, (unsigned long)fi.fsize, (fi.fattrib & AM_DIR) ? "<DIR>" : "");
		if (!dot || strcasecmp(dot, ".sid"))
			continue;
		snprintf(path, sizeof(path), "/SIMIMOD/%s", fi.fname);
		if (store_read_alloc(path, 70000, &b, &sz) == 0) {
			if (songlen_sid_fingerprint(b, sz, w[n].md5) == 0)
				w[n].tag = (int16_t)n, n++;
			free(b);
		}
	}
	f_closedir(&d);
	for (pass = 1; pass <= 2; ++pass) {
		r = lencache_lookup(w, n, prog, NULL, note, sizeof(note));
		printf("pass %d: %d, \"%s\"\n", pass, r, note);
		for (i = 0; i < n; ++i) {
			char hx[33];
			md5_hex(w[i].md5, hx);
			printf("    %s n=%u%s", hx, w[i].n, w[i].n ? " :" : "\n");
			if (w[i].n) {
				int k;
				for (k = 0; k < w[i].n; ++k)
					printf(" %u", w[i].ms[k]);
				printf("\n");
			}
			free(w[i].ms);
		}
	}
	r = store_write("/SIMIMOD/SIMIMOD.CFG", "vol=8\n", 6);
	printf("settings write %d\n", r);
	r = store_write("/SIMIMOD/SIMIMOD.CFG", "vol=9\nlimit=600\n", 16);
	printf("settings rewrite %d\n", r);
	f_unmount("");
	return 0;
}
