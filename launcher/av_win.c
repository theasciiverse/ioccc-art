/*
 * Asciiverse launcher for IOCCC art: av.h for Windows (av.c is Unix).
 *
 * The console takes the place of the terminal: raw keys (no line editing,
 * no echo, Ctrl+C a key like any other) and VT output, UTF-8, the same
 * escape sequences as on Unix. Windows has no fork(), so a child is this
 * program started again as "<exe> --av-child <token>" (main() hands it to
 * the title's child code, see av_child_wanted()), with pipes for its stdin
 * and stdout as CRT file descriptors, so the titles read and write them as
 * on Unix. A job object that kills its processes when closed takes the
 * children along if the launcher is killed outright.
 *
 * Copyright (c) 2026 Asciiverse. Licensed under CC BY-SA 4.0, like the
 * entries it runs (https://creativecommons.org/licenses/by-sa/4.0/).
 */
#include "av.h"

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif

pid_t av_parent;
static HANDLE con_in, con_out, job;
static DWORD orig_in_mode, orig_out_mode;
static UINT orig_cp;
static int av_started, last_rows, last_cols;
static volatile LONG av_stop;

static BOOL WINAPI
av_onctrl(DWORD type)
{
	(void)type;
	InterlockedExchange(&av_stop, 1);
	return TRUE;
}

void
av_write(const void *buf, size_t len)
{
	const char *p = buf;
	DWORD n;

	while (len > 0) {
		if (!WriteFile(con_out, p, len > 65536 ? 65536 : (DWORD)len, &n,
		    NULL) || n == 0)
			return;
		p += n;
		len -= n;
	}
}

void
av_puts(const char *s)
{
	av_write(s, strlen(s));
}

void
av_term_raw(void)
{
	DWORD out = ENABLE_PROCESSED_OUTPUT |
	    ENABLE_VIRTUAL_TERMINAL_PROCESSING;

	SetConsoleMode(con_in, ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT);
	if (!SetConsoleMode(con_out, out | DISABLE_NEWLINE_AUTO_RETURN))
		SetConsoleMode(con_out, out);
	SetConsoleOutputCP(CP_UTF8);
}

void
av_term_start(void)
{
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;

	con_in = CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE,
	    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	con_out = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
	    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (con_in == INVALID_HANDLE_VALUE || con_out == INVALID_HANDLE_VALUE ||
	    !GetConsoleMode(con_in, &orig_in_mode) ||
	    !GetConsoleMode(con_out, &orig_out_mode)) {
		fprintf(stderr, "needs a terminal\n");
		exit(1);
	}
	orig_cp = GetConsoleOutputCP();
	av_started = 1;
	av_term_raw();
	SetConsoleCtrlHandler(av_onctrl, TRUE);

	job = CreateJobObjectA(NULL, NULL);
	if (job != NULL) {
		memset(&li, 0, sizeof li);
		li.BasicLimitInformation.LimitFlags =
		    JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(job, JobObjectExtendedLimitInformation,
		    &li, sizeof li);
	}
	av_size(&last_rows, &last_cols);

	/* alternate screen, cursor hidden, no line wrap, blank */
	av_puts("\033[?1049h\033[?25l\033[?7l\033[0m\033[2J");
}

void
av_term_end(void)
{
	if (!av_started)
		return;
	av_started = 0;
	/* CAN ends any escape sequence a killed child left half written */
	av_puts("\030\033[0m\033[2J\033[?7h\033[?25h\033[?1l\033>\033[?1049l");
	SetConsoleMode(con_in, orig_in_mode);
	SetConsoleMode(con_out, orig_out_mode);
	SetConsoleOutputCP(orig_cp);
}

void
av_size(int *rows, int *cols)
{
	CONSOLE_SCREEN_BUFFER_INFO ci;

	*rows = 24;
	*cols = 80;
	if (GetConsoleScreenBufferInfo(con_out, &ci)) {
		int r = ci.srWindow.Bottom - ci.srWindow.Top + 1;
		int c = ci.srWindow.Right - ci.srWindow.Left + 1;
		if (r > 0)
			*rows = r;
		if (c > 0)
			*cols = c;
	}
}

/* Windows sends no signal on a resize: the size is compared instead */
int
av_resized(void)
{
	int rows, cols;

	av_size(&rows, &cols);
	if (rows == last_rows && cols == last_cols)
		return 0;
	last_rows = rows;
	last_cols = cols;
	return 1;
}

int
av_stopped(void)
{
	return av_stop != 0;
}

long long
av_now(void)
{
	return (long long)GetTickCount64();
}

/* a key went down since the last look (all other console events dropped) */
static int
av_key(void)
{
	INPUT_RECORD r[64];
	DWORD n, i;
	int key = 0;

	while (GetNumberOfConsoleInputEvents(con_in, &n) && n > 0 &&
	    ReadConsoleInputW(con_in, r, 64, &n) && n > 0)
		for (i = 0; i < n; i++)
			if (r[i].EventType == KEY_EVENT &&
			    r[i].Event.KeyEvent.bKeyDown)
				key = 1;
	return key;
}

/* fd has data, or its writer is gone (read then gives 0) */
static int
av_readable(int fd)
{
	DWORD avail = 0;

	if (!PeekNamedPipe((HANDLE)_get_osfhandle(fd), NULL, 0, NULL, &avail,
	    NULL))
		return 1;
	return avail > 0;
}

int
av_wait(int fd, int ms, int *ready)
{
	long long end = av_now() + (ms < 0 ? 0 : ms);

	*ready = 0;
	for (;;) {
		long long left;
		if (av_key())
			return 1;
		if (fd >= 0 && av_readable(fd)) {
			*ready = 1;
			return 0;
		}
		left = end - av_now();
		if (left <= 0 || av_stopped())
			return 0;
		/* wakes on console input; pipes are looked at every 5 ms */
		WaitForSingleObject(con_in, left < 5 ? (DWORD)left : 5);
	}
}

static int
av_pipe(HANDLE *child_end, int *parent_fd, int child_reads)
{
	SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
	HANDLE r, w, mine;

	if (!CreatePipe(&r, &w, &sa, 65536))
		return -1;
	*child_end = child_reads ? r : w;
	mine = child_reads ? w : r;
	SetHandleInformation(mine, HANDLE_FLAG_INHERIT, 0);
	*parent_fd = _open_osfhandle((intptr_t)mine,
	    (child_reads ? _O_WRONLY : _O_RDONLY) | _O_BINARY);
	return *parent_fd < 0 ? -1 : 0;
}

pid_t
av_spawn(int (*fn)(void *), void *arg, const char *token, int *in, int *out)
{
	SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
	STARTUPINFOW si;
	PROCESS_INFORMATION pi;
	HANDLE cin = NULL, cout = NULL, nul;
	wchar_t exe[MAX_PATH], wtok[MAX_PATH * 2], *cmd;
	size_t len;
	BOOL ok;

	(void)fn;
	(void)arg;
	if (GetModuleFileNameW(NULL, exe, MAX_PATH) == 0 ||
	    MultiByteToWideChar(CP_ACP, 0, token, -1, wtok, MAX_PATH * 2) == 0)
		return -1;
	nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE,
	    FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
	if ((in && av_pipe(&cin, in, 1) < 0) ||
	    (out && av_pipe(&cout, out, 0) < 0))
		return -1;
	len = wcslen(exe) + wcslen(wtok) + 32;
	if ((cmd = malloc(len * sizeof *cmd)) == NULL)
		return -1;
	_snwprintf(cmd, len, L"\"%ls\" " AV_CHILD_W L" \"%ls\"", exe, wtok);

	memset(&si, 0, sizeof si);
	si.cb = sizeof si;
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = in ? cin : nul;
	/* without a pipe the child draws on the console itself (CONOUT$) */
	si.hStdOutput = out ? cout : nul;
	/* the entries' complaints would land on the picture */
	si.hStdError = nul;
	ok = CreateProcessW(exe, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL,
	    NULL, &si, &pi);
	free(cmd);
	if (cin)
		CloseHandle(cin);
	if (cout)
		CloseHandle(cout);
	CloseHandle(nul);
	if (!ok)
		return -1;
	if (job != NULL)
		AssignProcessToJobObject(job, pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	return (pid_t)(intptr_t)pi.hProcess;
}

int
av_exited(pid_t pid)
{
	HANDLE h = (HANDLE)(intptr_t)pid;

	if (pid <= 0 || WaitForSingleObject(h, 0) != WAIT_OBJECT_0)
		return 0;
	CloseHandle(h);
	return 1;
}

void
av_reap(pid_t pid)
{
	HANDLE h = (HANDLE)(intptr_t)pid;

	if (pid <= 0)
		return;
	TerminateProcess(h, 1);
	WaitForSingleObject(h, INFINITE);
	CloseHandle(h);
}

const char *
av_child_wanted(int argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], AV_CHILD) == 0) {
		/* the pipes carry bytes, not text */
		_setmode(0, _O_BINARY);
		_setmode(1, _O_BINARY);
		return argv[2];
	}
	return NULL;
}

int
av_load(struct av_scene *sc, const char *path, int seconds)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf = NULL;
	size_t len = 0, cap = 0, n;

	if (f == NULL)
		return 0;
	for (;;) {
		if (len == cap) {
			unsigned char *nb;
			cap = cap ? cap * 2 : 65536;
			if ((nb = realloc(buf, cap)) == NULL) {
				free(buf);
				fclose(f);
				return 0;
			}
			buf = nb;
		}
		n = fread(buf + len, 1, cap - len, f);
		if (n == 0)
			break;
		len += n;
	}
	fclose(f);
	sc->name = path;
	sc->data = buf;
	sc->len = len;
	sc->seconds = seconds;
	return 1;
}
