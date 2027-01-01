/* term.h - drawing on the terminal and reading single keys.
 *
 * Two modes: "raw" for menus (keys arrive at once, nothing is echoed) and
 * "plain" for normal questions. Both use the terminal's second
 * screen, so what was there before comes back when we leave. */
#ifndef ECO_CTL_TERM_H
#define ECO_CTL_TERM_H

#define TERM_WIDTH 62 /* everything is drawn in a column this wide */

enum {
	KEY_NONE = 1000, /* nothing was pressed in time */
	KEY_RESIZE,      /* draw again */
	KEY_CLOSED,      /* the terminal is gone */
	KEY_UP, KEY_DOWN, KEY_ENTER, KEY_ESC, KEY_BACKSPACE
};

/* Colours. Each starts with a reset, so they never mix. */
typedef enum { C_TEXT, C_DIM, C_ACCENT, C_SELECTED, C_GOOD, C_BAD, C_ART } color;

int term_start(void); /* 0 on success; begins in raw mode */
void term_stop(void);

/* Empty screens with a heading, for printf. Long lines wrap by themselves, so
 * they can be copied in one piece. */
void term_plain(const char *heading); /* for reading a line of text */
void term_watch(const char *heading); /* for reading single keys */
void term_raw(void);                  /* back to the menus */

int term_key(int timeout_ms); /* -1 waits forever */

/* Build a screen from lines, then show it, centred. */
int draw_rows(void); /* lines that fit */
void draw_begin(void);
void draw_line(void); /* start the next line */
void draw_text(color c, const char *text);          /* trusted text */
void draw_data(color c, const char *data, int max); /* anything, made safe */
void draw_cell(color c, const char *data, int width); /* padded with spaces */
void draw_art(int step, const char *text);          /* step 0-7 of a gradient */
void draw_rule(void);
void draw_show(void);

#endif
