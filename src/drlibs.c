/*
 * simimod - the dr_libs implementations (dr_wav, dr_flac, dr_mp3 by
 * David Reid; dr_mp3 is based on minimp3 by lieff), public domain or
 * MIT-0: see third_party/dr_libs/LICENSE.  Built with warnings off.
 */
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#define DR_WAV_NO_WCHAR
#include "dr_wav.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_WCHAR
#include "dr_flac.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#define DRMP3_DATA_CHUNK_SIZE 16384	/* not 64 KB: RAM is short */
#include "dr_mp3.h"

/* simimod: start decoding at a byte offset the caller has already
 * seeked to, counting from PCM frame frame (drmp3_reset is static) */
void sm_drmp3_reposition(drmp3 *p, drmp3_uint64 byte, drmp3_uint64 frame)
{
	drmp3_reset(p);
	p->streamCursor = byte;
	p->currentPCMFrame = frame + p->delayInPCMFrames;
}
