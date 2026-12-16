/*
 * simimod - files from the card in spare flash (see sfflash.h)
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
#include "sm_md5.h"
#include "audio.h"
#include "sfflash.h"

#define FONT_START (2u * 1024 * 1024)		/* physical */
#define FONT_END   (PICO_FLASH_SIZE_BYTES - 112u * 1024)
#define BLOCK      (64u * 1024)			/* erase in blocks where it can */
#define HDR_LEN    FLASH_SECTOR_SIZE		/* the header's sector; the file follows */
#define CHUNK      (32u * 1024)

typedef struct {
	char magic[8];		/* "SMSF0001" */
	uint32_t size, date, len;
	uint8_t md5[16];
	char name[200];
} hdr_t;

extern char __flash_binary_end;

typedef struct {
	uint32_t start, end;	/* physical */
	const uint8_t *xip;	/* start through XIP */
	int verified;		/* the MD5 has been checked this session */
	int ok;
} slot_t;

static uint32_t base;		/* physical offset of XIP address 0 */
static int set_up;
static slot_t slots[2];

static int setup(void)
{
	uint32_t a = qmi_hw->atrans[0], vis, fw_end;
	int i;
	if (set_up)
		return 0;
	set_up = 1;
	base = ((a & QMI_ATRANS0_BASE_BITS) >> QMI_ATRANS0_BASE_LSB) * FLASH_SECTOR_SIZE;
	vis = ((a & QMI_ATRANS0_SIZE_BITS) >> QMI_ATRANS0_SIZE_LSB) * FLASH_SECTOR_SIZE;
	if (!vis || base >= FONT_START || base + vis < FONT_END)
		return -1;
	/* where simimod's firmware ends, physically, rounded up to a block */
	fw_end = base + (uint32_t)((uintptr_t)&__flash_binary_end - XIP_BASE);
	fw_end = (fw_end + BLOCK - 1) & ~(BLOCK - 1);
	slots[FLASH_FONT].start = FONT_START;
	slots[FLASH_FONT].end = FONT_END;
	slots[FLASH_MODULE].start = fw_end;
	slots[FLASH_MODULE].end = FONT_START;
	for (i = 0; i < 2; ++i) {
		slot_t *s = &slots[i];
		s->ok = s->start >= fw_end && s->start >= base && s->end > s->start + HDR_LEN + BLOCK;
		s->xip = (const uint8_t *)(XIP_BASE + (s->start - base));
	}
	return 0;
}

uint32_t flashslot_max(int slot)
{
	if (setup() || slot < 0 || slot > 1 || !slots[slot].ok)
		return 0;
	return slots[slot].end - slots[slot].start - HDR_LEN;
}

static int check_md5(const slot_t *s, const hdr_t *h)
{
	md5_t m;
	uint8_t d[16];
	md5_init(&m);
	md5_add(&m, s->xip + HDR_LEN, h->len);
	md5_done(&m, d);
	return memcmp(d, h->md5, 16) ? -1 : 0;
}

const uint8_t *flashslot_find(int slot, const char *name, uint32_t size, uint32_t date, uint32_t *len)
{
	const hdr_t *h;
	slot_t *s;
	if (!flashslot_max(slot))
		return NULL;
	s = &slots[slot];
	h = (const hdr_t *)s->xip;
	if (memcmp(h->magic, "SMSF0001", 8) || h->size != size || h->date != date || h->len != size ||
	    h->len > flashslot_max(slot) || strncmp(h->name, name, sizeof(h->name)))
		return NULL;
	if (!s->verified) {
		if (check_md5(s, h))
			return NULL;
		s->verified = 1;
	}
	*len = h->len;
	return s->xip + HDR_LEN;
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

const uint8_t *flashslot_copy(int slot, const char *path, const char *name, uint32_t size, uint32_t date,
			      int (*prog)(uint32_t done, uint32_t total), uint32_t *len)
{
	static FIL f;		/* static: keep the stack free */
	uint8_t *buf;
	hdr_t *h;
	md5_t m;
	uint32_t done = 0, e, need;
	UINT got;
	slot_t *s;

	if (!flashslot_max(slot) || size > flashslot_max(slot))
		return NULL;
	s = &slots[slot];
	buf = malloc(CHUNK);
	if (!buf)
		return NULL;
	if (f_open(&f, path, FA_READ) != FR_OK) {
		free(buf);
		return NULL;
	}
	s->verified = 0;
	audio_hold();	/* core 1 is held while the flash is busy */
	/* erase all of it first, in blocks (fast) where it can: the header
	 * goes too, so until the copy is whole there is no valid one */
	need = (HDR_LEN + size + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
	for (e = 0; e < need;) {
		uint32_t at = s->start + e, n = need - e;
		if (!(at & (BLOCK - 1)) && n >= BLOCK)
			n = n / BLOCK * BLOCK > 4 * BLOCK ? 4 * BLOCK : n / BLOCK * BLOCK;
		else
			n = FLASH_SECTOR_SIZE;
		if (run(at, n, NULL))
			goto fail;
		e += n;
		if (prog && prog(e / 8, size + need / 8))	/* erasing counts as an eighth */
			goto fail;
	}
	md5_init(&m);
	while (done < size) {
		uint32_t n = size - done < CHUNK ? size - done : CHUNK, pn;
		if (f_read(&f, buf, n, &got) != FR_OK || got != n)
			goto fail;
		md5_add(&m, buf, n);
		pn = (n + FLASH_PAGE_SIZE - 1) & ~(FLASH_PAGE_SIZE - 1);
		if (pn > n)
			memset(buf + n, 0xff, pn - n);
		if (run(s->start + HDR_LEN + done, pn, buf))
			goto fail;
		if (memcmp(s->xip + HDR_LEN + done, buf, n))
			goto fail;	/* did not take */
		done += n;
		if (prog && prog(need / 8 + done, size + need / 8))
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
	if (run(s->start, FLASH_PAGE_SIZE, buf)) {
		free(buf);
		audio_release();
		return NULL;
	}
	free(buf);
	audio_release();
	return flashslot_find(slot, name, size, date, len);
fail:
	f_close(&f);
	free(buf);
	audio_release();
	return NULL;
}

/* ---- the module area as raw space (libxmp's samples, see xmstore.h) ---- */

const uint8_t *flashslot_area(int slot, uint32_t *cap)
{
	uint32_t m = flashslot_max(slot);
	*cap = m & ~(FLASH_SECTOR_SIZE - 1);
	return m ? slots[slot].xip + HDR_LEN : NULL;
}

/* the first erase also erases the header: the file the area held is
 * then gone, and flashslot_find will not find it */
int flashslot_erase_sector(int slot, uint32_t off)
{
	slot_t *s = &slots[slot];
	if (!flashslot_max(slot))
		return -1;
	if (s->verified >= 0) {
		if (run(s->start, FLASH_SECTOR_SIZE, NULL))
			return -1;
		s->verified = -1;	/* until a copy writes a header again */
	}
	return run(s->start + HDR_LEN + off, FLASH_SECTOR_SIZE, NULL);
}

int flashslot_program_sector(int slot, uint32_t off, const uint8_t *data)
{
	if (!flashslot_max(slot))
		return -1;
	return run(slots[slot].start + HDR_LEN + off, FLASH_SECTOR_SIZE, data);
}
