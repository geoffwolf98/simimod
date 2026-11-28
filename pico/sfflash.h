/*
 * simimod - a SoundFont from the card, kept in spare flash so it plays
 * from memory (XIP) without using RAM.
 *
 * The area is from 2 MB to 112 KB before the end of the 4 MB chip: above
 * simimod and PicoWikiGuide (whose own data is the last 112 KB).  A header
 * at its start records which file it holds and an MD5 of it, checked once
 * a session, so another app that wrote over the area is noticed and the
 * font copied again.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_SFFLASH_H
#define SM_SFFLASH_H
#include <stdint.h>

uint32_t sfflash_max(void);	/* largest font that fits, 0 if no area */

/* the font in flash if it is this file (and its MD5 checks): its data
 * and length; NULL if not */
const uint8_t *sfflash_find(const char *name, uint32_t size, uint32_t date, uint32_t *len);

/* copy the file into flash: its data, or NULL (prog may stop it by
 * returning non-zero) */
const uint8_t *sfflash_copy(const char *path, const char *name, uint32_t size, uint32_t date,
			    int (*prog)(uint32_t done, uint32_t total), uint32_t *len);

#endif
