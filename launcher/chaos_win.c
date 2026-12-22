/*
 * chaos_curses.c for Windows: what chaos_hooks.h points chaos.c at there.
 *
 * chaos draws on a 79x24 field with erase(), mvaddch() and refresh(), and
 * reads its keys with getch() after halfdelay(). Here the field is kept
 * in memory and refresh() draws it centred in the console with VT
 * sequences (the launcher has the console in VT mode), all of it each
 * time, after blanking the screen when the console's size changed. The
 * keys come from stdin, the launcher's pipe; when the launcher is gone
 * the pipe ends and so does chaos. The data file comes from the built-in
 * scene through a temporary file, Windows having no fmemopen().
 *
 * Copyright (c) 2026 Asciiverse. Licensed under CC BY-SA 4.0, like the
 * entry (https://creativecommons.org/licenses/by-sa/4.0/).
 */
#include <windows.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "av.h"
#include <curses.h>	/* launcher/win/curses.h */

/* what chaos_hooks.h points chaos.c at (not included here: it renames
   fopen, which this file needs as it is) */
FILE *av_fopen(const char *name, const char *mode);
WINDOW *av_initscr(void);
int av_refresh(void);
int av_getch(void);

#define PIC_H 24
#define PIC_W 79

struct av_window {
	int unused;
};

/* set by the launcher before the child runs chaos_main() */
const struct av_scene *av_chaos_scene;

static char field[PIC_H][PIC_W];
static HANDLE out = INVALID_HANDLE_VALUE;
static struct av_window the_window;
static int delay_ms = 3000, shown_rows = -1, shown_cols = -1;

FILE *
av_fopen(const char *name, const char *mode)
{
	char dir[MAX_PATH], path[MAX_PATH];
	FILE *f;

	(void)mode;
	/* a file of the player's own, named on the command line */
	if (av_chaos_scene == NULL || av_chaos_scene->data == NULL)
		return fopen(name, "r");
	/* chaos opens only its data file; D: deleted when closed */
	if (GetTempPathA(sizeof dir, dir) == 0 ||
	    GetTempFileNameA(dir, "chs", 0, path) == 0 ||
	    (f = fopen(path, "w+bD")) == NULL)
		return NULL;
	fwrite(av_chaos_scene->data, 1, av_chaos_scene->len, f);
	rewind(f);
	return f;
}

WINDOW *
av_initscr(void)
{
	out = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
	    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (out == INVALID_HANDLE_VALUE)
		return NULL;
	erase();
	return &the_window;
}

int
erase(void)
{
	memset(field, ' ', sizeof field);
	return 0;
}

int
move(int y, int x)
{
	(void)y;
	(void)x;
	return 0;
}

int
mvaddch(int y, int x, int ch)
{
	if (y < 0 || y >= PIC_H || x < 0 || x >= PIC_W)
		return ERR;
	field[y][x] = (char)ch;
	return 0;
}

int
noecho(void)
{
	return 0;
}

int
halfdelay(int tenths)
{
	delay_ms = tenths * 100;
	return 0;
}

int
endwin(void)
{
	return 0;
}

int
av_refresh(void)
{
	CONSOLE_SCREEN_BUFFER_INFO ci;
	char buf[PIC_H * (PIC_W + 16) + 64];
	int rows = 24, cols = 80, oy, ox, h, w, n = 0;
	DWORD done;

	if (out == INVALID_HANDLE_VALUE)
		return ERR;
	if (GetConsoleScreenBufferInfo(out, &ci)) {
		rows = ci.srWindow.Bottom - ci.srWindow.Top + 1;
		cols = ci.srWindow.Right - ci.srWindow.Left + 1;
	}
	if (rows != shown_rows || cols != shown_cols) {
		/* moved: blank the whole screen first */
		n += sprintf(buf + n, "\033[0m\033[2J");
		shown_rows = rows;
		shown_cols = cols;
	}
	oy = rows > PIC_H ? (rows - PIC_H) / 2 : 0;
	ox = cols > PIC_W ? (cols - PIC_W) / 2 : 0;
	h = PIC_H < rows ? PIC_H : rows;
	w = PIC_W < cols ? PIC_W : cols;
	for (int y = 0; y < h; y++) {
		n += sprintf(buf + n, "\033[%d;%dH", oy + y + 1, ox + 1);
		memcpy(buf + n, field[y], (size_t)w);
		n += w;
	}
	return WriteFile(out, buf, (DWORD)n, &done, NULL) ? 0 : ERR;
}

int
av_getch(void)
{
	HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
	DWORD avail, got;
	ULONGLONG end = GetTickCount64() + (ULONGLONG)delay_ms;
	unsigned char c;

	for (;;) {
		if (!PeekNamedPipe(in, NULL, 0, NULL, &avail, NULL)) {
			/* the launcher is gone: stop, rather than turn for ever */
			exit(0);
		}
		if (avail > 0) {
			if (!ReadFile(in, &c, 1, &got, NULL) || got == 0)
				exit(0);
			return c;
		}
		if (GetTickCount64() >= end)
			return ERR;
		/* a resize shows at once, as KEY_RESIZE does with ncurses */
		{
			CONSOLE_SCREEN_BUFFER_INFO ci;
			if (GetConsoleScreenBufferInfo(out, &ci) &&
			    (ci.srWindow.Bottom - ci.srWindow.Top + 1 != shown_rows ||
			    ci.srWindow.Right - ci.srWindow.Left + 1 != shown_cols))
				av_refresh();
		}
		Sleep(5);
	}
}
