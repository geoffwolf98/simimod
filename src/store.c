/*
 * simimod - small helpers over FatFs for whole files (see store.h)
 * Licence: 0BSD (see COPYING).
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "zw.h"
#include "store.h"

/* FatFs objects are static: core 0 only, and they keep the 4 KB main
 * stack free (a FIL is over 500 bytes, a FILINFO with a long name 300) */
static FIL f;
static FILINFO fi;

int store_read_into(const char *path, uint8_t *buf, uint32_t max, uint32_t *size)
{
	UINT got;
	FSIZE_t n;
	if (f_open(&f, path, FA_READ) != FR_OK)
		return ZW_ENOTFOUND;
	n = f_size(&f);
	if (n > max) {
		f_close(&f);
		return ZW_ERANGE;
	}
	if (f_read(&f, buf, (UINT)n, &got) != FR_OK || got != n) {
		f_close(&f);
		return ZW_EIO;
	}
	f_close(&f);
	*size = (uint32_t)n;
	return ZW_OK;
}

int store_read_alloc(const char *path, uint32_t max, uint8_t **out, uint32_t *size)
{
	uint8_t *b;
	int r;
	*out = NULL;
	if (f_stat(path, &fi) != FR_OK)
		return ZW_ENOTFOUND;
	if (fi.fsize > max)
		return ZW_ERANGE;
	b = malloc(fi.fsize ? (size_t)fi.fsize : 1);
	if (!b)
		return ZW_ENOMEM;
	r = store_read_into(path, b, max, size);
	if (r < 0) {
		free(b);
		return r;
	}
	*out = b;
	return ZW_OK;
}

int store_write(const char *path, const void *data, uint32_t len)
{
	static char tmp[280];
	UINT put;
	FRESULT r;
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	if (f_open(&f, tmp, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
		return ZW_EIO;
	r = f_write(&f, data, len, &put);
	if (f_close(&f) != FR_OK || r != FR_OK || put != len) {
		f_unlink(tmp);
		return ZW_EIO;
	}
	f_unlink(path);		/* FatFs rename does not replace */
	return f_rename(tmp, path) == FR_OK ? ZW_OK : ZW_EIO;
}
