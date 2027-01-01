#ifndef ECO_CTL_TUI_H
#define ECO_CTL_TUI_H

int tui_possible(void); /* are we on a real terminal? */
int tui_run(void);      /* returns the exit status */

#endif
