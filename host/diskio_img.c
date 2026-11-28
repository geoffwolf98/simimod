/*
 * simimod - FatFs disk layer for PC tests: a card image file
 * (SM_IMAGE environment variable, default card.img)
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <stdlib.h>
#include "ff.h"
#include "diskio.h"

static FILE *img;

DSTATUS disk_initialize(BYTE pdrv)
{
	const char *p = getenv("SM_IMAGE");
	if (pdrv)
		return STA_NOINIT;
	if (!img)
		img = fopen(p ? p : "card.img", "r+b");
	return img ? 0 : STA_NOINIT;
}

DSTATUS disk_status(BYTE pdrv) { return pdrv || !img ? STA_NOINIT : 0; }

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
	if (pdrv || !img || fseek(img, (long)sector * 512, SEEK_SET))
		return RES_ERROR;
	return fread(buff, 512, count, img) == count ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
	if (pdrv || !img || fseek(img, (long)sector * 512, SEEK_SET))
		return RES_ERROR;
	return fwrite(buff, 512, count, img) == count ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
	(void)buff;
	if (pdrv)
		return RES_PARERR;
	if (cmd == CTRL_SYNC)
		return fflush(img) == 0 ? RES_OK : RES_ERROR;
	return RES_PARERR;
}
