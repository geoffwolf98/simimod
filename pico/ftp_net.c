/*
 * simimod - FTP mode's network side (see ftp_net.h)
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "lwip/tcp.h"
#include "lwip/netif.h"
#include "ftpd.h"
#include "ftp_net.h"

#define CTRL_PORT 21
#define DATA_PORT0 21000	/* passive data ports 21000..21009, as PicoCalc_FTP */
#define DATA_PORTS 10

static struct tcp_pcb *l_ctrl, *c_ctrl, *l_data, *c_data;
static int state = FTPNET_CONNECTING, wifi_on, server_on, ctrl_closing;
static int data_aborted;		/* c_data aborted inside a callback */
static uint16_t next_port;
static char ipstr[16];
static char s_user[64], s_pass[64];
static ftpd_io_t io;

/* ---- for ftpd ---- */

static void ctrl_send(const char *s, int n)
{
	if (!c_ctrl)
		return;
	if (tcp_write(c_ctrl, s, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK)
		tcp_output(c_ctrl);
}

static void ctrl_close(void) { ctrl_closing = 1; }	/* done in ftpnet_poll */

static void data_close(void)
{
	if (c_data) {
		tcp_arg(c_data, NULL);
		tcp_recv(c_data, NULL);
		tcp_sent(c_data, NULL);
		tcp_err(c_data, NULL);
		tcp_poll(c_data, NULL, 0);
		if (tcp_close(c_data) != ERR_OK) {	/* sends what is queued, then FIN */
			tcp_abort(c_data);
			data_aborted = 1;
		}
		c_data = NULL;
	}
	if (l_data) {
		tcp_accept(l_data, NULL);
		tcp_close(l_data);
		l_data = NULL;
	}
}

static int data_space(void)
{
	if (!c_data || tcp_sndqueuelen(c_data) >= TCP_SND_QUEUELEN - 2)
		return 0;
	return tcp_sndbuf(c_data);
}

static int data_send(const uint8_t *b, int n)
{
	if (!c_data)
		return 0;
	if (tcp_write(c_data, b, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
		return 0;
	tcp_output(c_data);
	return n;
}

/* ---- data connection ---- */

static err_t data_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
	struct pbuf *q;
	u16_t len;
	(void)arg;
	(void)err;
	if (!p) {	/* the client finished sending, or closed */
		if (pcb == c_data) {
			c_data = NULL;
			tcp_arg(pcb, NULL);
			tcp_recv(pcb, NULL);
			tcp_sent(pcb, NULL);
			tcp_err(pcb, NULL);
			tcp_poll(pcb, NULL, 0);
			if (tcp_close(pcb) != ERR_OK) {
				tcp_abort(pcb);
				ftpd_data_closed();
				return ERR_ABRT;
			}
			ftpd_data_closed();
		}
		return ERR_OK;
	}
	len = p->tot_len;
	data_aborted = 0;
	for (q = p; q; q = q->next)
		if (ftpd_data_rx(q->payload, q->len) < 0)
			break;
	pbuf_free(p);
	if (data_aborted)
		return ERR_ABRT;
	if (pcb == c_data)
		tcp_recved(pcb, len);	/* opens the window again: the card has it */
	return ERR_OK;
}

static err_t data_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
	(void)arg;
	(void)pcb;
	(void)len;
	data_aborted = 0;
	ftpd_pump();
	return data_aborted ? ERR_ABRT : ERR_OK;
}

static err_t data_poll(void *arg, struct tcp_pcb *pcb)
{
	(void)arg;
	(void)pcb;
	data_aborted = 0;
	ftpd_pump();
	return data_aborted ? ERR_ABRT : ERR_OK;
}

static void data_err(void *arg, err_t err)
{
	(void)arg;
	(void)err;
	c_data = NULL;	/* lwIP has freed it */
	ftpd_data_closed();
}

static err_t data_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
	(void)arg;
	if (err != ERR_OK || !pcb)
		return ERR_VAL;
	if (c_data) {
		tcp_abort(pcb);
		return ERR_ABRT;
	}
	c_data = pcb;
	if (l_data) {	/* one connection per PASV */
		tcp_accept(l_data, NULL);
		tcp_close(l_data);
		l_data = NULL;
	}
	tcp_setprio(pcb, TCP_PRIO_MAX);
	tcp_recv(pcb, data_recv);
	tcp_sent(pcb, data_sent);
	tcp_err(pcb, data_err);
	tcp_poll(pcb, data_poll, 2);
	data_aborted = 0;
	ftpd_data_connected();
	return data_aborted ? ERR_ABRT : ERR_OK;
}

static int pasv_listen(uint16_t *port)
{
	int k;
	data_close();
	for (k = 0; k < DATA_PORTS; ++k) {
		uint16_t p = (uint16_t)(DATA_PORT0 + next_port);
		struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
		next_port = (uint16_t)((next_port + 1) % DATA_PORTS);
		if (!pcb)
			return -1;
		if (tcp_bind(pcb, IP_ADDR_ANY, p) != ERR_OK) {
			tcp_close(pcb);
			continue;
		}
		l_data = tcp_listen_with_backlog(pcb, 1);
		if (!l_data) {
			tcp_close(pcb);
			return -1;
		}
		tcp_accept(l_data, data_accept);
		*port = p;
		return 0;
	}
	return -1;
}

/* ---- control connection ---- */

static void ctrl_drop(void)
{
	if (!c_ctrl)
		return;
	tcp_arg(c_ctrl, NULL);
	tcp_recv(c_ctrl, NULL);
	tcp_err(c_ctrl, NULL);
	if (tcp_close(c_ctrl) != ERR_OK)
		tcp_abort(c_ctrl);
	c_ctrl = NULL;
}

static err_t ctrl_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
	struct pbuf *q;
	(void)arg;
	(void)err;
	if (!p) {
		if (pcb == c_ctrl) {
			ftpd_ctrl_closed();
			ctrl_drop();
		}
		return ERR_OK;
	}
	for (q = p; q; q = q->next)
		ftpd_ctrl_rx(q->payload, q->len);
	if (pcb == c_ctrl)
		tcp_recved(pcb, p->tot_len);
	pbuf_free(p);
	return ERR_OK;
}

static void ctrl_err(void *arg, err_t err)
{
	(void)arg;
	(void)err;
	c_ctrl = NULL;
	ftpd_ctrl_closed();
}

static err_t ctrl_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
	(void)arg;
	if (err != ERR_OK || !pcb)
		return ERR_VAL;
	if (c_ctrl) {	/* one client at a time */
		tcp_abort(pcb);
		return ERR_ABRT;
	}
	c_ctrl = pcb;
	tcp_recv(pcb, ctrl_recv);
	tcp_err(pcb, ctrl_err);
	ftpd_ctrl_connected();
	return ERR_OK;
}

static int server_start(void)
{
	struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
	const ip4_addr_t *a = netif_ip4_addr(netif_default);
	if (!pcb)
		return -1;
	if (tcp_bind(pcb, IP_ADDR_ANY, CTRL_PORT) != ERR_OK) {
		tcp_close(pcb);
		return -1;
	}
	l_ctrl = tcp_listen_with_backlog(pcb, 1);
	if (!l_ctrl) {
		tcp_close(pcb);
		return -1;
	}
	tcp_accept(l_ctrl, ctrl_accept);
	memset(&io, 0, sizeof(io));
	io.ctrl_send = ctrl_send;
	io.ctrl_close = ctrl_close;
	io.pasv_listen = pasv_listen;
	io.data_space = data_space;
	io.data_send = data_send;
	io.data_close = data_close;
	io.ip[0] = ip4_addr1(a);
	io.ip[1] = ip4_addr2(a);
	io.ip[2] = ip4_addr3(a);
	io.ip[3] = ip4_addr4(a);
	snprintf(ipstr, sizeof(ipstr), "%u.%u.%u.%u", io.ip[0], io.ip[1], io.ip[2], io.ip[3]);
	ftpd_init(&io, s_user, s_pass);
	server_on = 1;
	return 0;
}

/* ---- Wi-Fi ---- */

/* Joining: a first scan often misses the network (a weak signal, or the
 * chip's time shared with Bluetooth), so after a failure or 15 s with no
 * answer it leaves and tries again, for up to 45 s in all (as PicoC64) */
static uint32_t join_start, join_try;
static char j_ssid[64], j_pass[64];
#define JOIN_MS 45000
#define TRY_MS 15000

static int join(void)
{
	join_try = to_ms_since_boot(get_absolute_time());
	return cyw43_arch_wifi_connect_async(j_ssid, j_pass[0] ? j_pass : NULL,
					     j_pass[0] ? CYW43_AUTH_WPA2_MIXED_PSK : CYW43_AUTH_OPEN);
}

static void settle(void)	/* let the chip finish what it was doing (100 ms) */
{
	int i;
	for (i = 0; i < 20; ++i) {
		cyw43_arch_poll();
		sleep_ms(5);
	}
}

static int owns_radio;	/* we set cyw43_arch up (not Bluetooth before us) */

int ftpnet_start(const char *ssid, const char *wpass, const char *user, const char *pass, uint32_t country,
		 int shared)
{
	snprintf(s_user, sizeof(s_user), "%s", user);
	snprintf(s_pass, sizeof(s_pass), "%s", pass);
	snprintf(j_ssid, sizeof(j_ssid), "%s", ssid);
	snprintf(j_pass, sizeof(j_pass), "%s", wpass ? wpass : "");
	ipstr[0] = 0;
	state = FTPNET_CONNECTING;
	join_start = to_ms_since_boot(get_absolute_time());
	owns_radio = !shared;
	if (!shared && cyw43_arch_init_with_country(country)) {
		state = FTPNET_ERR_INIT;
		return -1;
	}
	wifi_on = 1;
	if (shared)	/* the radio was set up by Bluetooth (worldwide): our country here */
		cyw43_wifi_set_up(&cyw43_state, CYW43_ITF_STA, true, country);
	else
		cyw43_arch_enable_sta_mode();
	/* no Wi-Fi power saving while FTP is open: with it, and Bluetooth on
	 * the same chip, joining and transfers suffered (PicoC64 does this) */
	cyw43_wifi_pm(&cyw43_state, CYW43_PERFORMANCE_PM);
	if (join()) {
		state = FTPNET_ERR_WIFI;
		return -1;
	}
	return 0;
}

int ftpnet_poll(void)
{
	if (!wifi_on)
		return state;
	cyw43_arch_poll();
	if (state == FTPNET_CONNECTING) {
		int ls = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
		if (ls == CYW43_LINK_UP)
			state = server_start() == 0 ? FTPNET_UP : FTPNET_ERR_LISTEN;
		else if (ls == CYW43_LINK_BADAUTH)
			state = FTPNET_ERR_AUTH;
		else {
			uint32_t now = to_ms_since_boot(get_absolute_time());
			int failed = ls == CYW43_LINK_FAIL || ls == CYW43_LINK_NONET;
			if (failed || now - join_try >= TRY_MS) {
				if (now - join_start >= JOIN_MS) {
					state = ls == CYW43_LINK_NONET ? FTPNET_ERR_NONET : FTPNET_ERR_WIFI;
				} else {	/* leave, then try again */
					cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
					settle();
					join();
				}
			}
		}
	}
	if (ctrl_closing) {	/* after QUIT, once the reply is on its way */
		ctrl_closing = 0;
		ftpd_ctrl_closed();
		ctrl_drop();
	}
	return state;
}

const char *ftpnet_ip(void) { return ipstr; }

void ftpnet_stop(void)
{
	if (server_on) {
		ftpd_stop();
		data_close();
		ctrl_drop();
		if (l_ctrl) {
			tcp_accept(l_ctrl, NULL);
			tcp_close(l_ctrl);
			l_ctrl = NULL;
		}
		server_on = 0;
	}
	if (wifi_on) {
		settle();
		if (owns_radio) {
			cyw43_arch_deinit();
		} else {	/* Bluetooth keeps the radio: Wi-Fi left, and asleep */
			cyw43_arch_disable_sta_mode();
			cyw43_wifi_pm(&cyw43_state, CYW43_DEFAULT_PM);
			settle();
		}
		wifi_on = 0;
	}
	state = FTPNET_CONNECTING;
}
