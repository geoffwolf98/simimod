/*
 * simimod - SID tune lengths: HVSC's Songlengths.md5 plus a cache on the
 * card, so a folder's lengths are read from the big list only once.
 *
 * The list is looked for as /SIMIMOD/Songlengths.md5, /Songlengths.md5,
 * /SIMIMOD/SONGLEN.MD5 or /SONGLEN.MD5.  The cache, /SIMIMOD/LENCACHE.BIN,
 * holds each tune looked up (found or not) and is started again when the
 * list changes (its size or date).
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_LENCACHE_H
#define SM_LENCACHE_H
#include <stddef.h>
#include "songlen.h"

#define LENCACHE_PATH "/SIMIMOD/LENCACHE.BIN"
#define LENCACHE_MAX  4000	/* tunes kept; the oldest go first */

/* w[i].md5 set by the caller (songlen_sid_fingerprint); fills w[i].ms
 * and .n for those found.  Returns how many were found, or < 0 (no list:
 * ZW_ENOTFOUND; stopped: ZW_ECANCEL).  note gets a line for the screen. */
int lencache_lookup(sl_want_t *w, int n, sl_progress_fn prog, void *pctx, char *note, size_t notelen);

#endif
