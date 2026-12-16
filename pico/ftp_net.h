/*
 * simimod - FTP mode's network side: Wi-Fi (CYW43) and lwIP raw TCP for
 * the server in src/ftpd.c.  Polled: call ftpnet_poll() often.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_FTP_NET_H
#define SM_FTP_NET_H
#include <stdint.h>

enum { FTPNET_CONNECTING = 0, FTPNET_UP = 1, FTPNET_ERR_INIT = -1, FTPNET_ERR_WIFI = -2,
       FTPNET_ERR_AUTH = -3, FTPNET_ERR_NONET = -4, FTPNET_ERR_LISTEN = -5 };

/* switch Wi-Fi on and start joining; the server starts once there is an
 * address.  country: CYW43_COUNTRY(...) code (CYW43_COUNTRY_WORLDWIDE
 * when not set).  0 ok */
int ftpnet_start(const char *ssid, const char *wpass, const char *user, const char *pass, uint32_t country,
		 int shared);	/* shared: Bluetooth set the radio up already */
int ftpnet_poll(void);		/* FTPNET_* */
const char *ftpnet_ip(void);	/* "a.b.c.d" once up */
void ftpnet_stop(void);		/* close everything, Wi-Fi off */

#endif
