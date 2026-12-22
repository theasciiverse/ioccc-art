/*
 * Windows has no curses: this stands in for <curses.h> when chaos.c and
 * launcher/chaos_win.c are built there (asciiverse/build.sh adds
 * -Ilauncher/win). It declares only the calls chaos makes; chaos_win.c
 * draws the picture with the same VT sequences ncurses would send.
 *
 * Copyright (c) 2026 Asciiverse. Licensed under CC BY-SA 4.0, like the
 * entry (https://creativecommons.org/licenses/by-sa/4.0/).
 */
#ifndef AV_WIN_CURSES_H
#define AV_WIN_CURSES_H

typedef struct av_window WINDOW;
#define ERR (-1)

WINDOW *initscr(void);
int refresh(void);
int getch(void);
int erase(void);
int move(int y, int x);
int mvaddch(int y, int x, int ch);
int noecho(void);
int halfdelay(int tenths);
int endwin(void);

#endif
