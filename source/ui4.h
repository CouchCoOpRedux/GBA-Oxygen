/* Shared pieces for the bitmap (mode 4) screens: Browser, Settings, Keyboard,
   Writing to NOR. Each change redraws the hidden page in full and shows it at
   the next VBlank; dialogs dim what's behind them by swapping palette halves. */
#ifndef UI4_H
#define UI4_H
#include "common.h"
#include "draw.h"

void ui4_enter(void);                       /* palette, sprites off, page 0 on screen */
void ui4_begin(const u8 *bg);               /* start drawing a frame on the hidden page */
void ui4_present(int dim);                  /* show it at the next VBlank */
void ui4_window(int x0, int y0, int x1, int y1);   /* hide sprites inside this box (dialogs) */
void ui4_vblank(void);
int  ui4_pending(void);                     /* a frame is waiting to be shown */

int  t_text(int x, int y, const char *s, int c, int bold);
void t_right(int x1, int y, const char *s, int c, int bold);
void t_center(int y, const char *s, int c, int bold);
void t_fit(int x, int y, const char *s, int c, int bold, int max_w);
void ring_box(int x0, int y0, int x1, int y1, int ring);
int  ui4_button(int x, int y, const char *key, const char *label);
int  ui4_button_w(const char *key, const char *label);
void ui4_buttons(const char *b, const char *sel, const char *a);   /* on the bottom bar; 0 = none */
void ui4_title(const char *title);          /* centered heading on a plain title bar */
void ui4_clock(void);                       /* date and time in the title bar corners */
void ui4_toast(const char *msg);            /* a message in place of the buttons */

/* 2 px scroll bar: track at (x, y) h tall; the thumb shows the visible share and where it is */
void ui4_scrollbar(int x, int y, int h, int total, int visible, int first);

char *ui_cat(char *p, const char *s);
char *ui_int(char *p, int v);
#endif
