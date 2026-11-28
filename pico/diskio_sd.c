/*
 * simimod - FatFs disk layer for the PicoCalc's SD card (pico/sd.c)
 * Licence: 0BSD (see COPYING).
 */
#include "ff.h"
#include "diskio.h"
#include "sd.h"

static DSTATUS st = STA_NOINIT;

DSTATUS disk_initialize(BYTE pdrv)
{
	if (pdrv)
		return STA_NOINIT;
	if (st & STA_NOINIT)
		st = sd_init() == 0 ? 0 : STA_NOINIT;
	return st;
}

DSTATUS disk_status(BYTE pdrv) { return pdrv ? STA_NOINIT : st; }

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
	if (pdrv || (st & STA_NOINIT))
		return RES_NOTRDY;
	return sd_read((uint32_t)sector, buff, count) == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
	UINT i;
	if (pdrv || (st & STA_NOINIT))
		return RES_NOTRDY;
	for (i = 0; i < count; ++i)	/* sd_write does one sector, and waits until the card has it */
		if (sd_write((uint32_t)sector + i, buff + 512 * i) != 0)
			return RES_ERROR;
	return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
	(void)buff;
	if (pdrv)
		return RES_PARERR;
	return cmd == CTRL_SYNC ? RES_OK : RES_PARERR;
}
