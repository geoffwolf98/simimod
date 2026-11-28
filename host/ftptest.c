/*
 * simimod - PC test of the FTP server (src/ftpd.c) over sockets, on a
 * card image:  host/ftptest card.img [port]   then use any FTP client
 * (passive mode) on 127.0.0.1.  Stops when the client disconnects.
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "ff.h"
#include "ftpd.h"

static int ls_ctrl = -1, s_ctrl = -1, ls_data = -1, s_data = -1, quit;
static uint16_t next_port = 21000;

static int listen_on(uint16_t port)
{
	struct sockaddr_in a;
	int one = 1, s = socket(AF_INET, SOCK_STREAM, 0);
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) || listen(s, 1)) {
		close(s);
		return -1;
	}
	return s;
}

static void ctrl_send(const char *s, int n) { if (s_ctrl >= 0 && write(s_ctrl, s, (size_t)n) < 0) perror("write"); }
static void ctrl_close(void) { quit = 1; }
static int pasv_listen(uint16_t *port)
{
	int k;
	for (k = 0; k < 10; ++k) {
		uint16_t p = next_port;
		next_port = next_port == 21009 ? 21000 : next_port + 1;
		ls_data = listen_on(p);
		if (ls_data >= 0) {
			*port = p;
			return 0;
		}
	}
	return -1;
}
static int data_space(void) { return s_data >= 0 ? 65536 : 0; }
static int data_send(const uint8_t *b, int n)
{
	ssize_t r = send(s_data, b, (size_t)n, MSG_DONTWAIT | MSG_NOSIGNAL);
	return r < 0 ? 0 : (int)r;
}
static void data_close(void)
{
	if (s_data >= 0)
		close(s_data);
	if (ls_data >= 0)
		close(ls_data);
	s_data = ls_data = -1;
}

int main(int argc, char **argv)
{
	static FATFS fs;
	ftpd_io_t io = { ctrl_send, ctrl_close, pasv_listen, data_space, data_send, data_close, { 127, 0, 0, 1 } };
	uint16_t port = argc > 2 ? (uint16_t)atoi(argv[2]) : 2121;
	if (argc > 1)
		setenv("SM_IMAGE", argv[1], 1);
	if (f_mount(&fs, "", 1) != FR_OK) {
		fprintf(stderr, "mount failed\n");
		return 1;
	}
	ftpd_init(&io, "pico", "calc");
	ls_ctrl = listen_on(port);
	if (ls_ctrl < 0) {
		perror("listen");
		return 1;
	}
	printf("listening on %u\n", port);
	fflush(stdout);
	while (!quit) {
		fd_set r, w;
		int mx = ls_ctrl;
		uint8_t b[8192];
		FD_ZERO(&r);
		FD_ZERO(&w);
		FD_SET(ls_ctrl, &r);
#define ADD(fd, set) do { if ((fd) >= 0) { FD_SET(fd, set); if ((fd) > mx) mx = (fd); } } while (0)
		ADD(s_ctrl, &r);
		ADD(ls_data, &r);
		ADD(s_data, &r);
		if (ftpd_status()->busy)
			ADD(s_data, &w);
		if (select(mx + 1, &r, &w, NULL, NULL) < 0)
			break;
		if (FD_ISSET(ls_ctrl, &r)) {
			int s = accept(ls_ctrl, NULL, NULL);
			if (s_ctrl >= 0) {
				close(s);
			} else {
				s_ctrl = s;
				ftpd_ctrl_connected();
			}
		}
		if (s_ctrl >= 0 && FD_ISSET(s_ctrl, &r)) {
			ssize_t n = read(s_ctrl, b, sizeof(b));
			if (n <= 0) {
				ftpd_ctrl_closed();
				close(s_ctrl);
				s_ctrl = -1;
				quit = 1;
			} else {
				ftpd_ctrl_rx(b, (int)n);
			}
		}
		if (ls_data >= 0 && FD_ISSET(ls_data, &r)) {
			s_data = accept(ls_data, NULL, NULL);
			close(ls_data);
			ls_data = -1;
			ftpd_data_connected();
		}
		if (s_data >= 0 && FD_ISSET(s_data, &r)) {
			ssize_t n = read(s_data, b, sizeof(b));
			if (n > 0) {
				if (ftpd_data_rx(b, (int)n) < 0)
					data_close();
			} else {
				close(s_data);
				s_data = -1;
				ftpd_data_closed();
			}
		}
		if (s_data >= 0 && FD_ISSET(s_data, &w))
			ftpd_pump();
	}
	ftpd_stop();
	f_unmount("");
	{
		const ftpd_stat_t *st = ftpd_status();
		printf("files in %lu, out %lu, bytes in %llu, out %llu\n", (unsigned long)st->files_in,
		       (unsigned long)st->files_out, (unsigned long long)st->bytes_in, (unsigned long long)st->bytes_out);
	}
	return 0;
}
