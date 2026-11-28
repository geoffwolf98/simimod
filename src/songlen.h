/*
 * simimod - SID tune lengths from HVSC's Songlengths.md5
 *
 * The file has a [Database] section of lines
 *     <fingerprint>=<m:ss[.mmm]> <m:ss[.mmm]> ...
 * The fingerprint is not the MD5 of the whole file but libsidplayfp's
 * older one (PSID::createMD5): MD5 of the C64 data, the init and play
 * addresses, the number of songs, each song's speed, and a 2 for NTSC.
 * one time per subtune, and ; comment lines (the HVSC path).  It is a
 * few MB and not sorted, so it is read once from start to end for all
 * the tunes wanted at the same time (the SIDs in one folder).
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_SONGLEN_H
#define SM_SONGLEN_H
#include <stdint.h>

typedef struct sl_want {
	uint8_t md5[16];
	uint32_t *ms;		/* out: malloc'd, one length per subtune (free it) */
	uint16_t n;		/* out: how many */
	int16_t tag;		/* the caller's: which file it is */
} sl_want_t;

/* read len bytes at off into buf: 0 ok */
typedef int (*sl_read_fn)(void *ctx, uint32_t off, void *buf, uint32_t len);
/* now and then; return non-zero to stop */
typedef int (*sl_progress_fn)(void *ctx, uint32_t done, uint32_t total);

/* fills ms / n of the entries found; returns how many were found, or
 * < 0 (read error, stopped) */
int songlen_scan(sl_read_fn rd, void *rctx, uint32_t size, sl_want_t *w, int nw,
		 sl_progress_fn prog, void *pctx);

/* the HVSC fingerprint of a .SID file in memory: 0 ok, -1 not a SID */
int songlen_sid_fingerprint(const uint8_t *d, uint32_t len, uint8_t out[16]);

/* one time "m:ss[.mmm]" at s: ms, and where it ended; -1 if not a time */
int32_t songlen_parse_time(const char *s, const char **end);

#endif
