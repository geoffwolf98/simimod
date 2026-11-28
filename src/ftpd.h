/*
 * simimod - a small FTP server over FatFs: one client at a time, passive
 * mode only, binary only (TYPE A is accepted but nothing is converted,
 * so files are never changed in transit).
 *
 * The protocol is here; the network is the caller's (lwIP on the
 * PicoCalc, sockets on a PC), through ftpd_io_t.  Not thread safe: call
 * everything from one place.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_FTPD_H
#define SM_FTPD_H
#include <stdint.h>

typedef struct ftpd_io {
	void (*ctrl_send)(const char *s, int n);	/* queue a reply */
	void (*ctrl_close)(void);			/* after QUIT */
	int (*pasv_listen)(uint16_t *port);		/* listen for one data connection: 0 ok */
	int (*data_space)(void);			/* bytes data_send would take now */
	int (*data_send)(const uint8_t *b, int n);	/* bytes taken */
	void (*data_close)(void);			/* send what is queued, then close */
	uint8_t ip[4];					/* ours, for the PASV reply */
} ftpd_io_t;

void ftpd_init(const ftpd_io_t *io, const char *user, const char *pass);
void ftpd_stop(void);	/* end any transfer, free the buffer */

/* the network tells the server: */
void ftpd_ctrl_connected(void);
void ftpd_ctrl_rx(const uint8_t *b, int n);
void ftpd_ctrl_closed(void);
void ftpd_data_connected(void);
/* data from the client (STOR): 0 ok, < 0 stop (the transfer failed) */
int ftpd_data_rx(const uint8_t *b, int n);
void ftpd_data_closed(void);		/* the client closed the data connection */
void ftpd_pump(void);			/* room to send: go on with LIST / RETR */

/* for the screen */
typedef struct ftpd_stat {
	int connected, logged_in;
	char last[64];			/* the last thing done */
	uint32_t files_in, files_out;
	uint64_t bytes_in, bytes_out;
	int busy;			/* a transfer going on */
	uint32_t activity;		/* goes up with every command and every piece of data */
} ftpd_stat_t;
const ftpd_stat_t *ftpd_status(void);

#endif
