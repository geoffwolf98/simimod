/*
 * simimod - Bluetooth headphones and speakers (A2DP source, SBC) on the
 * Pico 2 W's CYW43439, with BTstack.  BTstack runs on core 0 from the
 * main loop (bt_service, which polls the radio); core 1 keeps rendering
 * as before and its output goes here instead of to the speaker
 * (audio_set_tap).
 *
 * Calls from the main loop only.  Pairing keys are kept in
 * /SIMIMOD/BTKEYS.BIN, never in flash.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_BT_H
#define SM_BT_H
#include <stdint.h>

enum { BT_OFF, BT_STARTING, BT_IDLE, BT_SCANNING, BT_CONNECTING, BT_STREAMING, BT_FAILED };

#define BT_MAX_FOUND 8
#define BT_MAX_KEYS  4
#define BT_NAME_LEN  32

typedef struct {
	uint8_t addr[6];
	char name[BT_NAME_LEN];
	int paired;		/* in the keys file */
} bt_dev_t;

typedef struct {
	uint32_t rate;		/* what the headphones take (44100 or 48000) */
	int bitpool, frames;	/* SBC bitpool, SBC frames per packet */
	int load_pc;		/* core 0 time in the SBC encoder, last second */
	uint32_t buffered_ms;	/* sound waiting to be sent */
	uint32_t gaps;		/* ran out of sound to send (a gap heard) */
	uint32_t skips;		/* sound thrown away: sending fell behind */
	uint32_t packets;
	uint32_t redos;		/* silent streams restarted by simimod */
	uint32_t poll_gap_ms;	/* longest time between radio polls, last second */
	uint32_t wait_ms;	/* longest a full packet waited to be sent, last second */
	uint32_t pk_rate, pk_need;	/* packets sent last second, packets a second needed */
} bt_stats_t;

/* radio on (and the keys read); then connect to `to` if not NULL, or
 * with to_last to the headphones used last.  0 ok */
int bt_start(const uint8_t *to, int to_last);
/* Bluetooth off, back to the speaker.  The radio chip itself stays set
 * up once Bluetooth has run (FTP mode then shares it) */
void bt_stop(void);
int bt_radio_up(void);		/* cyw43_arch is up (set up by Bluetooth) */
void bt_poll(void);		/* service the radio */
void bt_poll_streaming(void);	/* the same while sound goes out (while the screen is sent) */
int bt_state(void);
const char *bt_msg(void);		/* one line for the screen */

void bt_scan(void);			/* look for headphones (about 7 s) */
/* the list: paired first (last used first), then the ones found
 * (works with the radio off too: the paired ones) */
int bt_list(bt_dev_t *out, int max);
int bt_connect(const uint8_t addr[6]);	/* 0 started */
void bt_disconnect(void);		/* back to the speaker, radio stays on */
void bt_forget(const uint8_t addr[6]);	/* drop its key */
const char *bt_peer(void);		/* name of the one connected (or connecting) */

void bt_stats(bt_stats_t *s);
/* the connection dropped by itself since the last call (pause the music) */
int bt_dropped(void);

/* 1: give back the sound buffer while an XM/IT module loads; 0: take it
 * again (and go on sending) */
void bt_hold(int on);

/* event log line i (0 newest); 0 when there is none */
int bt_log(int i, const char **line);

/* main loop, often: saves the keys, timeouts */
void bt_service(void);

/* called at each step of bt_start (to show where it is); step 0, what
 * NULL: stopped */
extern void (*bt_progress)(int step, const char *what);

#endif
