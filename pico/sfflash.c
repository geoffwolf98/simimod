/*
 * simimod - a SoundFont from the card in spare flash (see sfflash.h)
 *
 * The flash the program sees is mapped by QMI address window 0: all 4 MB
 * from 0 when flashed by BOOTSEL, or under pelrun's UF2 Loader its app
 * part (from 8 KB).  Places are worked out from the window, as in
 * PicoWikiGuide's dictflash.c.  Writing uses flash_safe_execute, which
 * stops core 1 (the sound) while the flash is busy.
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/structs/qmi.h"
#include "ff.h"
#include "md5.h"
#include "sfflash.h"

#define AREA_START (2u * 1024 * 1024)		/* physical */
#define AREA_END   (PICO_FLASH_SIZE_BYTES - 112u * 1024)
#define HDR_LEN    FLASH_SECTOR_SIZE		/* the header's sector; the font follows */
#define CHUNK      (32u * 1024)

typedef struct {
	char magic[8];		/* "SMSF0001" */
	uint32_t size, date, len;
	uint8_t md5[16];
	char name[200];
} hdr_t;

extern char __flash_binary_end;

static uint32_t base;		/* physical offset of XIP address 0 */
static const uint8_t *area;	/* the area through XIP */
static uint32_t area_len;
static int verified;		/* the MD5 has been checked this session */

static int setup(void)
{
	uint32_t a = qmi_hw->atrans[0], vis;
	if (area)
		return 0;
	base = ((a & QMI_ATRANS0_BASE_BITS) >> QMI_ATRANS0_BASE_LSB) * FLASH_SECTOR_SIZE;
	vis = ((a & QMI_ATRANS0_SIZE_BITS) >> QMI_ATRANS0_SIZE_LSB) * FLASH_SECTOR_SIZE;
	if (!vis || base >= AREA_START || base + vis < AREA_END)
		return -1;
	if ((uintptr_t)&__flash_binary_end > XIP_BASE + (AREA_START - base))
		return -1;	/* the firmware reaches the area */
	area = (const uint8_t *)(XIP_BASE + (AREA_START - base));
	area_len = AREA_END - AREA_START;
	return 0;
}

uint32_t sfflash_max(void)
{
	return setup() ? 0 : area_len - HDR_LEN;
}

static int check_md5(const hdr_t *h)
{
	md5_t m;
	uint8_t d[16];
	md5_init(&m);
	md5_add(&m, area + HDR_LEN, h->len);
	md5_done(&m, d);
	return memcmp(d, h->md5, 16) ? -1 : 0;
}

const uint8_t *sfflash_find(const char *name, uint32_t size, uint32_t date, uint32_t *len)
{
	const hdr_t *h;
	if (setup())
		return NULL;
	h = (const hdr_t *)area;
	if (memcmp(h->magic, "SMSF0001", 8) || h->size != size || h->date != date || h->len != size ||
	    h->len > area_len - HDR_LEN || strncmp(h->name, name, sizeof(h->name)))
		return NULL;
	if (!verified) {
		if (check_md5(h))
			return NULL;
		verified = 1;
	}
	*len = h->len;
	return area + HDR_LEN;
}

/* ---- writing ---- */

typedef struct {
	uint32_t off, len;	/* physical */
	const uint8_t *data;	/* NULL: erase */
} job_t;

static void do_job(void *p)
{
	job_t *j = p;
	if (j->data)
		flash_range_program(j->off, j->data, j->len);
	else
		flash_range_erase(j->off, j->len);
}

static int run(uint32_t off, uint32_t len, const uint8_t *data)
{
	job_t j = { off, len, data };
	return flash_safe_execute(do_job, &j, 1000) == PICO_OK ? 0 : -1;
}

const uint8_t *sfflash_copy(const char *path, const char *name, uint32_t size, uint32_t date,
			    int (*prog)(uint32_t done, uint32_t total), uint32_t *len)
{
	static FIL f;		/* static: keep the stack free */
	uint8_t *buf;
	hdr_t *h;
	md5_t m;
	uint32_t done = 0;
	UINT got;

	if (setup() || size > area_len - HDR_LEN)
		return NULL;
	buf = malloc(CHUNK);
	if (!buf)
		return NULL;
	if (f_open(&f, path, FA_READ) != FR_OK) {
		free(buf);
		return NULL;
	}
	verified = 0;
	/* the header first: until the copy is whole there is no valid one */
	if (run(AREA_START, HDR_LEN, NULL))
		goto fail;
	md5_init(&m);
	while (done < size) {
		uint32_t n = size - done < CHUNK ? size - done : CHUNK, pn;
		if (f_read(&f, buf, n, &got) != FR_OK || got != n)
			goto fail;
		md5_add(&m, buf, n);
		pn = (n + FLASH_PAGE_SIZE - 1) & ~(FLASH_PAGE_SIZE - 1);
		if (pn > n)
			memset(buf + n, 0xff, pn - n);
		/* erase whole sectors, then program pages */
		if (run(AREA_START + HDR_LEN + done, (pn + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1), NULL) ||
		    run(AREA_START + HDR_LEN + done, pn, buf))
			goto fail;
		if (memcmp(area + HDR_LEN + done, buf, n))
			goto fail;	/* did not take */
		done += n;
		if (prog && prog(done, size))
			goto fail;
	}
	f_close(&f);
	/* now the header */
	memset(buf, 0xff, FLASH_PAGE_SIZE);
	h = (hdr_t *)buf;
	memcpy(h->magic, "SMSF0001", 8);
	h->size = size;
	h->date = date;
	h->len = size;
	md5_done(&m, h->md5);
	memset(h->name, 0, sizeof(h->name));
	strncpy(h->name, name, sizeof(h->name) - 1);
	if (run(AREA_START, FLASH_PAGE_SIZE, buf)) {
		free(buf);
		return NULL;
	}
	free(buf);
	return sfflash_find(name, size, date, len);
fail:
	f_close(&f);
	free(buf);
	return NULL;
}
