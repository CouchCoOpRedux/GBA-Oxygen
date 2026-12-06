#ifndef ASSETS_H
#define ASSETS_H
#include <gba_types.h>
#define ART_COUNT 0      /* games with label art; blank-label games follow (common.h) */
#define CART_TILES 400            /* 25 x 16 tiles, 8bpp */
#define CART_PAL_COUNT 215         /* BG palette 1..215 */
#define HALF_PAL_COUNT 62
#define HALF_BYTES 8192            /* two 64x64 8bpp sprites */
#define TITLE_X0 18
#define TITLE_X1 182
#define TITLE_Y 16
typedef struct {
  const char *title;
  int installed;
  const u8 *tiles;             /* CART_TILES * 64 bytes */
  const u16 *bg_pal;           /* CART_PAL_COUNT colors for BG palette 1..215 */
  const u16 *half_pal;         /* HALF_PAL_COUNT colors for an OBJ slot */
  const u8 *half[4];           /* half-size cart, pre-offset for OBJ palette slot 0..3 */
  const u8 *strip;             /* title strip: 6=lit, 2=shadow, 0=none */
  int strip_w, strip_h;
  const u8 *band;              /* original 8 shell rows under the title (200 wide) */
  const u8 *thumb;             /* 64x64 8bpp sprite, cart in rows 0..39 (Installed panel) */
  const u16 *thumb_pal;        /* 255 colors for OBJ palette 1..255 */
  int blocks;                  /* ROM size in 128 KB flash blocks */
  u16 shell;                   /* shell color for the storage bar (BGR555), when it has one */
  int theme_slot;              /* -1: colored shell; else which theme bar color a grey cart takes */
} Game;
extern const Game art_games[ART_COUNT + 1];
/* blank label template (blank.c fills in the label per game) */
extern const u8 blank_tiles[CART_TILES * 64];
extern const u16 blank_bgpal[CART_PAL_COUNT];
extern const u16 blank_halfpal[HALF_PAL_COUNT];
extern const u8 blank_half0[HALF_BYTES], blank_half1[HALF_BYTES], blank_half2[HALF_BYTES], blank_half3[HALF_BYTES];
extern const u8 blank_band[8 * 200];
extern const u8 blank_thumb[4096];
extern const u16 blank_thumbpal[255];
extern const u16 blank_shell;
/* shell colors: 0 grey (the template), 1..SHELL_PICKABLE-1 can be picked, then the game-code ones */
#define SHELL_COUNT 17
#define SHELL_PICKABLE 12
#define SHELL_CODE_COUNT 5
extern const u16 shell_ramps[SHELL_COUNT][64];
extern const u16 shell_base[SHELL_COUNT];
extern const char *const shell_names[SHELL_COUNT];
extern const char shell_codes[SHELL_CODE_COUNT][4];   /* 3 letters of the game code, then the shell */
#define LABEL_X 22
#define LABEL_Y 28
#define LABEL_W 156
#define LABEL_H 81
#define HALF_LABEL_X 25
#define HALF_LABEL_Y 14
#define HALF_LABEL_W 78
#define HALF_LABEL_H 40
#define THUMB_LABEL_X 7
#define THUMB_LABEL_Y 9
#define THUMB_LABEL_W 50
#define THUMB_LABEL_H 26
#define CART_LABEL_BASE 8      /* center cart: label colors 8..215 */
#define HALF_LABEL_BASE 15     /* half size: label colors 15..61 */
#define HALF_LABEL_COLORS 47
#define THUMB_LABEL_BASE 41    /* thumb: label colors 41..254 */
extern const u16 backdrop_color;
extern const u8 ui_tiles[3168];
extern const u16 ui_pal[10];
extern const u16 ui_maps[2][640];   /* [installed ? 0 : 1] */
#define UI_TILE_COUNT 99
#define UI_BANK 15
#define UIC_BAR 1
#define UIC_LINE 2
#define UIC_INK 7
#define UIC_MUTED 4
#define UIC_ACC 3
#define UIC_NAVY 5
#define UIC_GREYB 6
#define UIC_CORAL 8
#define UIC_GREEN 9
#define UIC_RED 10
#define CORNER_W 32
extern const u8 bg_tiles[544];
extern const u16 bg_pal[2];
#define BGC_DOT 1      /* bank 14: dots come first (row 1), then the cart shadow */
#define BGC_SHADOW 2
extern const u16 bg_map[640];
/* Installed tab: mode 4 background (240x160 indices) and its 256-color palette */
#define C_BG 0
#define C_DOT 1
#define C_BAR 2
#define C_LINE 3
#define C_INK 4
#define C_MUTED 5
#define C_ACC 6
#define C_GREYB 7
#define C_CORAL 8
#define C_TEAL 9
#define C_HATCH 10
#define C_GREEN 11
#define C_RED 12
#define C_NAVY 13
#define C_GAME_BAR(g)   (16 + 2 * (g))
#define C_GAME_SHADE(g) (17 + 2 * (g))
#define C_DIM 0x80
#define PANEL_X0 155
#define PANEL_Y0 17
#define PANEL_X1 235
#define PANEL_Y1 120
extern const u8 inst_bg[240 * 160];
extern const u8 cheat_bg[240 * 160];   /* cheat screen, same palette */
extern const u8 browser_bg[240 * 160]; /* Browser tab: tabs, empty button bar */
extern const u8 plain_bg[240 * 160];   /* empty title bar and button bar */
extern const u16 inst_pal[256];
/* Silkscreen 8px: chars 32..126, then 127 = middle dot. 10 rows per glyph, bit x = pixel x;
   draw at y and the capitals land on rows y+2..y+6 */
extern const u8 font_adv[96];
extern const u16 font_rows[960];
extern const u8 font_bold_adv[96];
extern const u16 font_bold_rows[960];
#endif
