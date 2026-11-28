/*
 * simimod - a small FTP server over FatFs (see ftpd.h)
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "ff.h"
#include "ftpd.h"

#define LINE_MAX 512
#define PATH_MAX_LEN 300
#define CHUNK 4096
#define ZW_MIN_INT(a, b) ((a) < (b) ? (a) : (b))

enum { X_NONE, X_LIST, X_NLST, X_MLSD, X_RETR, X_STOR };

static const ftpd_io_t *io;
static char user[64], pass[64];
static ftpd_stat_t st;

static char line[LINE_MAX];
static int line_len, line_skip;
static int got_user;			/* USER given, waiting for PASS */
static char cwd[PATH_MAX_LEN] = "/";
static char rnfr[PATH_MAX_LEN];		/* RNFR given */
static uint32_t rest;			/* REST offset for the next transfer */

/* data connection and transfer */
static int pasv;			/* listening for a data connection */
static int data_up;			/* data connection made */
static int xfer;			/* X_*: what is wanted / going on */
static int xfer_started;		/* 150 sent, moving data */
static FIL f;				/* static: big (over 500 bytes) */
static DIR d;
static FILINFO fi;
static uint8_t *buf;			/* CHUNK: what is waiting to go out */
static int buf_len, buf_off;
static int src_done;			/* nothing more to read */
static int xfer_failed;

static void reply(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void reply(const char *fmt, ...)
{
	char b[LINE_MAX + 64];
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(b, sizeof(b) - 2, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n > (int)sizeof(b) - 3)
		n = (int)sizeof(b) - 3;
	b[n++] = '\r';
	b[n++] = '\n';
	io->ctrl_send(b, n);
}

static void note(const char *what, const char *arg)
{
	snprintf(st.last, sizeof(st.last), "%s %s", what, arg ? arg : "");
}

/* ---- paths ---- */

/* arg (absolute, or relative to cwd) to a clean absolute path */
static int resolve(const char *arg, char *out)
{
	char tmp[PATH_MAX_LEN * 2];
	char *parts[64];
	int np = 0, i;
	char *p, *save;
	if (!arg || !*arg)
		arg = ".";
	if (arg[0] == '/')
		snprintf(tmp, sizeof(tmp), "%s", arg);
	else
		snprintf(tmp, sizeof(tmp), "%s/%s", cwd, arg);
	for (p = strtok_r(tmp, "/", &save); p; p = strtok_r(NULL, "/", &save)) {
		if (!strcmp(p, ".") || !*p)
			continue;
		if (!strcmp(p, "..")) {
			if (np)
				np--;
			continue;
		}
		if (np == 64)
			return -1;
		parts[np++] = p;
	}
	out[0] = 0;
	if (!np) {
		strcpy(out, "/");
		return 0;
	}
	for (i = 0; i < np; ++i) {
		size_t l = strlen(out);
		if (l + 1 + strlen(parts[i]) >= PATH_MAX_LEN)
			return -1;
		out[l] = '/';
		strcpy(out + l + 1, parts[i]);
	}
	return 0;
}

static int is_dir(const char *path)
{
	if (!strcmp(path, "/"))
		return 1;
	return f_stat(path, &fi) == FR_OK && (fi.fattrib & AM_DIR);
}

/* "PWD" style: the path in quotes, quotes inside doubled */
static void reply_path(int code, const char *path, const char *tail)
{
	char q[PATH_MAX_LEN * 2 + 2];
	int k = 0;
	const char *s;
	q[k++] = '"';
	for (s = path; *s && k < (int)sizeof(q) - 3; ++s) {
		if (*s == '"')
			q[k++] = '"';
		q[k++] = *s;
	}
	q[k++] = '"';
	q[k] = 0;
	reply("%d %s%s", code, q, tail);
}

/* ---- transfers ---- */

static void xfer_end(int ok, const char *msg)
{
	if (xfer == X_RETR || xfer == X_STOR)
		f_close(&f);
	if (xfer == X_LIST || xfer == X_NLST || xfer == X_MLSD)
		f_closedir(&d);
	if (data_up || pasv)
		io->data_close();
	data_up = pasv = 0;
	if (xfer_started)
		reply("%s", ok ? "226 Transfer complete" : msg);
	xfer = X_NONE;
	xfer_started = 0;
	buf_len = buf_off = 0;
	src_done = 0;
	xfer_failed = 0;
	st.busy = 0;
}

static const char *const mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
				   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

/* the next listing line(s) into buf */
static void fill_list(void)
{
	while (buf_len < CHUNK - 400) {
		int m, n = 0;
		if (f_readdir(&d, &fi) != FR_OK || !fi.fname[0]) {
			src_done = 1;
			return;
		}
		if (fi.fattrib & (AM_HID | AM_SYS))
			continue;
		m = (fi.fdate >> 5) & 15;
		if (m < 1 || m > 12)
			m = 1;
		if (xfer == X_NLST)
			n = snprintf((char *)buf + buf_len, CHUNK - (size_t)buf_len, "%s\r\n", fi.fname);
		else if (xfer == X_MLSD)
			n = snprintf((char *)buf + buf_len, CHUNK - (size_t)buf_len,
				     "type=%s;size=%lu;modify=%04u%02u%02u%02u%02u%02u; %s\r\n",
				     (fi.fattrib & AM_DIR) ? "dir" : "file", (unsigned long)fi.fsize,
				     1980 + (fi.fdate >> 9), (fi.fdate >> 5) & 15, fi.fdate & 31, fi.ftime >> 11,
				     (fi.ftime >> 5) & 63, (fi.ftime & 31) * 2, fi.fname);
		else
			n = snprintf((char *)buf + buf_len, CHUNK - (size_t)buf_len,
				     "%crw-r--r-- 1 pico pico %10lu %s %2u %5u %s\r\n",
				     (fi.fattrib & AM_DIR) ? 'd' : '-', (unsigned long)fi.fsize, mon[m - 1],
				     fi.fdate & 31, 1980 + (fi.fdate >> 9), fi.fname);
		if (n > 0 && buf_len + n < CHUNK)
			buf_len += n;
	}
}

/* move what can be moved now */
void ftpd_pump(void)
{
	if (xfer == X_NONE || !xfer_started || xfer == X_STOR)
		return;
	for (;;) {
		int room, n;
		if (buf_off == buf_len) {
			buf_off = buf_len = 0;
			if (!src_done) {
				if (xfer == X_RETR) {
					UINT got = 0;
					if (f_read(&f, buf, CHUNK, &got) != FR_OK) {
						xfer_end(0, "451 Read error");
						return;
					}
					buf_len = (int)got;
					if (got < CHUNK)
						src_done = 1;
				} else {
					fill_list();
				}
			}
			if (buf_len == 0 && src_done) {
				if (xfer == X_RETR)
					st.files_out++;
				xfer_end(1, NULL);
				return;
			}
		}
		room = io->data_space();
		if (room <= 0)
			return;
		n = io->data_send(buf + buf_off, ZW_MIN_INT(room, buf_len - buf_off));
		if (n <= 0)
			return;
		buf_off += n;
		st.activity++;
		if (xfer == X_RETR)
			st.bytes_out += (uint64_t)n;
	}
}

/* both the command and the connection are there: go */
static void xfer_try_start(void)
{
	if (xfer == X_NONE || xfer_started || !data_up)
		return;
	xfer_started = 1;
	st.busy = 1;
	reply("150 Here it comes");
	if (xfer == X_STOR)
		return;	/* the client sends */
	ftpd_pump();
}

/* a transfer command: needs PASV first */
static int need_pasv(void)
{
	if (!pasv && !data_up) {
		reply("425 Use PASV or EPSV first");
		return 0;
	}
	return 1;
}

static void cmd_list(int kind, const char *arg)
{
	char path[PATH_MAX_LEN];
	/* "LIST -la" and the like: options, not a path */
	while (arg && *arg == '-') {
		while (*arg && *arg != ' ')
			++arg;
		while (*arg == ' ')
			++arg;
	}
	if (!need_pasv())
		return;
	if (resolve(arg, path) || f_opendir(&d, path) != FR_OK) {
		reply("550 No such folder");
		return;
	}
	xfer = kind;
	note("List", path);
	xfer_try_start();
}

static void cmd_retr(const char *arg)
{
	char path[PATH_MAX_LEN];
	if (!need_pasv())
		return;
	if (resolve(arg, path) || f_open(&f, path, FA_READ) != FR_OK) {
		reply("550 Cannot open %s", arg);
		rest = 0;
		return;
	}
	if (rest && f_lseek(&f, rest) != FR_OK) {
		f_close(&f);
		reply("550 Cannot seek");
		rest = 0;
		return;
	}
	rest = 0;
	xfer = X_RETR;
	note("Sending", path);
	xfer_try_start();
}

static void cmd_stor(const char *arg, int append)
{
	char path[PATH_MAX_LEN];
	BYTE mode = FA_WRITE;
	if (!need_pasv())
		return;
	if (resolve(arg, path) || !strcmp(path, "/")) {
		reply("553 Bad file name");
		return;
	}
	mode |= (append || rest) ? FA_OPEN_ALWAYS : FA_CREATE_ALWAYS;
	if (f_open(&f, path, mode) != FR_OK) {
		reply("553 Cannot create %s", arg);
		rest = 0;
		return;
	}
	if (append)
		f_lseek(&f, f_size(&f));
	else if (rest) {
		if (f_lseek(&f, rest) != FR_OK || f_truncate(&f) != FR_OK) {
			f_close(&f);
			reply("553 Cannot seek");
			rest = 0;
			return;
		}
	}
	rest = 0;
	xfer = X_STOR;
	note("Receiving", path);
	xfer_try_start();
}

int ftpd_data_rx(const uint8_t *b, int n)
{
	UINT put;
	if (xfer != X_STOR || !xfer_started || xfer_failed)
		return -1;
	if (f_write(&f, b, (UINT)n, &put) != FR_OK || (int)put != n) {
		xfer_failed = 1;	/* card full or a write error */
		xfer_end(0, "452 Write failed (card full?)");
		return -1;
	}
	st.bytes_in += (uint64_t)n;
	st.activity++;
	return 0;
}

void ftpd_data_closed(void)
{
	data_up = 0;
	if (xfer == X_STOR && xfer_started) {	/* the end of an upload */
		FRESULT r = f_close(&f);
		if (r == FR_OK)
			st.files_in++;
		xfer = X_NONE;
		xfer_started = 0;
		st.busy = 0;
		pasv = 0;
		io->data_close();
		reply("%s", r == FR_OK ? "226 Transfer complete" : "451 Could not finish the file");
		return;
	}
	if (xfer != X_NONE && xfer_started)
		xfer_end(0, "426 Connection closed; transfer aborted");
}

void ftpd_data_connected(void)
{
	data_up = 1;
	pasv = 0;
	xfer_try_start();
}

/* ---- commands ---- */

static void cmd_pasv(int extended)
{
	uint16_t port;
	if (xfer != X_NONE) {
		reply("425 A transfer is going on");
		return;
	}
	if (data_up || pasv)
		io->data_close();
	data_up = pasv = 0;
	if (io->pasv_listen(&port)) {
		reply("425 Cannot open a data port");
		return;
	}
	pasv = 1;
	if (extended)
		reply("229 Entering Extended Passive Mode (|||%u|)", port);
	else
		reply("227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)", io->ip[0], io->ip[1], io->ip[2], io->ip[3],
		      port >> 8, port & 255);
}

static void command(char *s)
{
	char *arg = s;
	char cmd[8];
	char path[PATH_MAX_LEN];
	int k = 0;

	st.activity++;
	while (*arg && *arg != ' ' && k < 7)
		cmd[k++] = (char)toupper((unsigned char)*arg++);
	cmd[k] = 0;
	while (*arg && *arg != ' ')
		++arg;
	while (*arg == ' ')
		++arg;

	/* before logging in */
	if (!strcmp(cmd, "USER")) {
		got_user = !strcmp(arg, user);
		st.logged_in = 0;
		reply("331 Password please");
		return;
	}
	if (!strcmp(cmd, "PASS")) {
		if (got_user && !strcmp(arg, pass)) {
			st.logged_in = 1;
			note("Logged in", user);
			reply("230 Logged in");
		} else {
			st.logged_in = 0;
			reply("530 Login incorrect");
		}
		got_user = 0;
		return;
	}
	if (!strcmp(cmd, "QUIT")) {
		reply("221 Bye");
		if (xfer != X_NONE)
			xfer_end(0, "426 Aborted");
		io->ctrl_close();
		return;
	}
	if (!strcmp(cmd, "SYST")) {
		reply("215 UNIX Type: L8");
		return;
	}
	if (!strcmp(cmd, "FEAT")) {
		io->ctrl_send("211-Features:\r\n UTF8\r\n MLSD\r\n SIZE\r\n MDTM\r\n REST STREAM\r\n EPSV\r\n211 End\r\n",
			      (int)strlen("211-Features:\r\n UTF8\r\n MLSD\r\n SIZE\r\n MDTM\r\n REST STREAM\r\n EPSV\r\n211 End\r\n"));
		return;
	}
	if (!strcmp(cmd, "OPTS")) {
		reply("200 OK");
		return;
	}
	if (!strcmp(cmd, "NOOP")) {
		reply("200 OK");
		return;
	}
	if (!st.logged_in) {
		reply("530 Log in first");
		return;
	}

	if (!strcmp(cmd, "PWD") || !strcmp(cmd, "XPWD")) {
		reply_path(257, cwd, " is the current folder");
	} else if (!strcmp(cmd, "CWD") || !strcmp(cmd, "XCWD") || !strcmp(cmd, "CDUP") || !strcmp(cmd, "XCUP")) {
		if (cmd[0] == 'C' && cmd[1] == 'D')
			arg = "..";
		if (cmd[0] == 'X' && cmd[1] == 'C' && cmd[2] == 'U')
			arg = "..";
		if (resolve(arg, path) || !is_dir(path)) {
			reply("550 No such folder");
		} else {
			strcpy(cwd, path);
			reply("250 OK");
		}
	} else if (!strcmp(cmd, "TYPE") || !strcmp(cmd, "MODE") || !strcmp(cmd, "STRU")) {
		reply("200 OK (always binary)");
	} else if (!strcmp(cmd, "PASV")) {
		cmd_pasv(0);
	} else if (!strcmp(cmd, "EPSV")) {
		cmd_pasv(1);
	} else if (!strcmp(cmd, "PORT") || !strcmp(cmd, "EPRT")) {
		reply("502 Active mode is not supported: use passive mode");
	} else if (!strcmp(cmd, "LIST")) {
		cmd_list(X_LIST, arg);
	} else if (!strcmp(cmd, "NLST")) {
		cmd_list(X_NLST, arg);
	} else if (!strcmp(cmd, "MLSD")) {
		cmd_list(X_MLSD, arg);
	} else if (!strcmp(cmd, "RETR")) {
		cmd_retr(arg);
	} else if (!strcmp(cmd, "STOR")) {
		cmd_stor(arg, 0);
	} else if (!strcmp(cmd, "APPE")) {
		cmd_stor(arg, 1);
	} else if (!strcmp(cmd, "REST")) {
		rest = (uint32_t)strtoul(arg, NULL, 10);
		reply("350 Restarting at %lu", (unsigned long)rest);
	} else if (!strcmp(cmd, "SIZE") || !strcmp(cmd, "MDTM")) {
		if (resolve(arg, path) || f_stat(path, &fi) != FR_OK || (fi.fattrib & AM_DIR))
			reply("550 No such file");
		else if (cmd[0] == 'S')
			reply("213 %lu", (unsigned long)fi.fsize);
		else
			reply("213 %04u%02u%02u%02u%02u%02u", 1980 + (fi.fdate >> 9), (fi.fdate >> 5) & 15,
			      fi.fdate & 31, fi.ftime >> 11, (fi.ftime >> 5) & 63, (fi.ftime & 31) * 2);
	} else if (!strcmp(cmd, "DELE")) {
		if (resolve(arg, path) || is_dir(path) || f_unlink(path) != FR_OK) {
			reply("550 Cannot delete %s", arg);
		} else {
			note("Deleted", path);
			reply("250 Deleted");
		}
	} else if (!strcmp(cmd, "MKD") || !strcmp(cmd, "XMKD")) {
		if (resolve(arg, path) || f_mkdir(path) != FR_OK) {
			reply("550 Cannot make %s", arg);
		} else {
			note("Made", path);
			reply_path(257, path, " made");
		}
	} else if (!strcmp(cmd, "RMD") || !strcmp(cmd, "XRMD")) {
		/* f_unlink removes only an empty folder */
		if (resolve(arg, path) || !strcmp(path, "/") || !is_dir(path) || f_unlink(path) != FR_OK) {
			reply("550 Cannot remove %s (not empty?)", arg);
		} else {
			if (!strncmp(cwd, path, strlen(path)))
				strcpy(cwd, "/");
			note("Removed", path);
			reply("250 Removed");
		}
	} else if (!strcmp(cmd, "RNFR")) {
		if (resolve(arg, rnfr) || f_stat(rnfr, &fi) != FR_OK) {
			rnfr[0] = 0;
			reply("550 No such file");
		} else {
			reply("350 Now RNTO");
		}
	} else if (!strcmp(cmd, "RNTO")) {
		if (!rnfr[0]) {
			reply("503 RNFR first");
		} else if (resolve(arg, path) || f_rename(rnfr, path) != FR_OK) {
			reply("553 Cannot rename (does %s exist?)", arg);
		} else {
			note("Renamed", path);
			reply("250 Renamed");
		}
		rnfr[0] = 0;
	} else if (!strcmp(cmd, "ABOR")) {
		if (xfer != X_NONE) {
			xfer_started = 1;
			xfer_end(0, "426 Aborted");
		}
		reply("226 OK");
	} else if (!strcmp(cmd, "ALLO")) {
		reply("202 No need");
	} else {
		reply("502 %s is not supported", cmd);
	}
}

void ftpd_ctrl_rx(const uint8_t *b, int n)
{
	int i;
	for (i = 0; i < n; ++i) {
		char c = (char)b[i];
		if (c == '\n') {
			if (line_len && line[line_len - 1] == '\r')
				line_len--;
			line[line_len] = 0;
			if (!line_skip && line_len)
				command(line);
			else if (line_skip)
				reply("500 Line too long");
			line_len = 0;
			line_skip = 0;
		} else if (line_len < LINE_MAX - 1) {
			line[line_len++] = c;
		} else {
			line_skip = 1;
		}
	}
}

void ftpd_ctrl_connected(void)
{
	line_len = line_skip = got_user = 0;
	strcpy(cwd, "/");
	rnfr[0] = 0;
	rest = 0;
	st.connected = 1;
	st.logged_in = 0;
	note("Connected", "");
	reply("220 simimod FTP on the PicoCalc");
}

void ftpd_ctrl_closed(void)
{
	if (xfer != X_NONE)
		xfer_end(0, "426 Aborted");
	if (pasv || data_up)
		io->data_close();
	pasv = data_up = 0;
	st.connected = 0;
	st.logged_in = 0;
	note("Disconnected", "");
}

void ftpd_init(const ftpd_io_t *i, const char *u, const char *p)
{
	io = i;
	snprintf(user, sizeof(user), "%s", u);
	snprintf(pass, sizeof(pass), "%s", p);
	memset(&st, 0, sizeof(st));
	xfer = X_NONE;
	pasv = data_up = 0;
	if (!buf)
		buf = malloc(CHUNK);
	strcpy(st.last, "Waiting");
}

void ftpd_stop(void)
{
	if (xfer != X_NONE)
		xfer_end(0, "426 Stopped");
	free(buf);
	buf = NULL;
}

const ftpd_stat_t *ftpd_status(void) { return &st; }
