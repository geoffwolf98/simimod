/*
 * simimod - files from the card kept in spare flash, so they play from
 * memory (XIP) without using RAM.  Two areas:
 *
 *   FLASH_FONT:   the SoundFont, from 2 MB to 112 KB before the end of the
 *                 4 MB chip: above simimod and PicoWikiGuide (whose own
 *                 data is the last 112 KB).
 *   FLASH_MODULE: a big module, from the end of simimod's firmware to
 *                 2 MB.  Loading PicoWikiGuide (bigger) writes over it;
 *                 that is noticed and the module copied again.
 *
 * Each area starts with a header saying which file it holds and its MD5,
 * checked once a session, so an area written over by another app is
 * noticed.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_SFFLASH_H
#define SM_SFFLASH_H
#include <stdint.h>

enum { FLASH_FONT, FLASH_MODULE };

uint32_t flashslot_max(int slot);	/* largest file that fits, 0 if none */

/* the file in the area if it is this one (and its MD5 checks): its data
 * and length; NULL if not */
const uint8_t *flashslot_find(int slot, const char *name, uint32_t size, uint32_t date, uint32_t *len);

/* copy the file into the area: its data, or NULL (prog may stop it by
 * returning non-zero) */
const uint8_t *flashslot_copy(int slot, const char *path, const char *name, uint32_t size, uint32_t date,
			      int (*prog)(uint32_t done, uint32_t total), uint32_t *len);

/* the area as raw space, after its header sector (whole sectors), for
 * libxmp's samples; erasing any of it first erases the header, so the
 * file it held is no longer found */
const uint8_t *flashslot_area(int slot, uint32_t *cap);
int flashslot_erase_sector(int slot, uint32_t off);
int flashslot_program_sector(int slot, uint32_t off, const uint8_t *data);

/* the SoundFont area, as before */
#define sfflash_max() flashslot_max(FLASH_FONT)
#define sfflash_find(n, s, d, l) flashslot_find(FLASH_FONT, n, s, d, l)
#define sfflash_copy(p, n, s, d, pr, l) flashslot_copy(FLASH_FONT, p, n, s, d, pr, l)

#endif
