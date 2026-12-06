/* Library tab extras drawn into tiles: the options menu (BG3) and the
   date / clock in the tab bar corners (patched into BG0). */
#ifndef LIBUI_H
#define LIBUI_H
#include <gba_types.h>

#define LIB_CB_UI 2     /* BG0 + BG3 tiles live in char block 2 */
#define LIB_SB_UI 30    /* BG0 map */
#define LIB_SB_MENU 29  /* BG3 map */

void libui_setup(void);
void libui_vblank(void);
void libui_corners(void);          /* redraw the clock when the minute changes */
void corners_map(void);            /* point the BG0 corners at the clock tiles */
int  libui_menu_open(void);
int  libui_layer_on(void);       /* the BG3 layer is showing (a menu, or the empty Library) */
void libui_empty(void);
void libui_leave_empty(void);
void libui_open(int game, int row);
void libui_noroom(int game);
void libui_install(int game);
void libui_note(int game, const char *title, const char *line1, const char *line2);   /* an OK box */    /* A on a game that isn't on the cart: confirm, then a clean write */
void libui_update(u16 keys, u16 pressed);

/* library.c */
int  lib_cur_game(void);
void lib_refresh_buttons(void);
void lib_list_changed(void);
#endif
