/*
 * Library tab: the Select menu and the date / clock corners.
 *
 * The Library screen is tiled (mode 0), so these are drawn into a small block
 * of 4bpp tiles in RAM and copied to VRAM at the next VBlank. The menu sits on
 * BG3 above everything; while it is open the rest of the screen is darkened
 * with the GBA's brightness effect (BG3 is left out of it).
 *
 * Menu (for the cart in the middle):
 *   Write to NOR clean           the game as it is on the SD card
 *   Write to NOR with add-ons    patched with the add-ons below
 *     > Reset          EN / DIS  soft reset with L+R+Start+Select
 *     > Cheats(n)      EN / DIS  A opens the cheat list from the SD card
 *     > Save states              not on the Air yet (greyed out)
 *   Save type          < Auto >  recorded when the game is written
 *   Remove from Library
 *   Delete from SD card          asks first
 */
#include <gba_base.h>
#include <string.h>
#include "common.h"
#include "draw.h"
#include "libui.h"

/* ---------------------------------------------------------------- tiles */
#define CORNER_TILES   8                        /* 4 x 2 tiles each side */
#define T_LEFT         UI_TILE_COUNT
#define T_RIGHT        (UI_TILE_COUNT + CORNER_TILES)
#define T_MENU         (UI_TILE_COUNT + 2 * CORNER_TILES)
#define MENU_TX 5                               /* menu block: 19 x 16 tiles at tile (5, 2) */
#define MENU_TY 2
#define MENU_TW 19
#define MENU_TH 16
#define PITCH   13
#define MENU_W  (MENU_TW * 8)
#define TILE_ADDR(i) (VRAM_ADDR + LIB_CB_UI * 0x4000 + (i) * 32)

static u8 left_buf[CORNER_TILES * 32] __attribute__((aligned(4), section(".sbss")));
static u8 right_buf[CORNER_TILES * 32] __attribute__((aligned(4), section(".sbss")));
static u8 menu_buf[MENU_TW * MENU_TH * 32] EWRAM_BSS __attribute__((aligned(4)));
static TileCanvas left_tc = { left_buf, 4, 2 }, right_tc = { right_buf, 4, 2 };
static TileCanvas menu_tc = { menu_buf, MENU_TW, MENU_TH };
static int corners_dirty, menu_dirty;
static u32 corners_serial = 0xFFFFFFFF;

/* ---------------------------------------------------------------- small helpers */
static char *cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *fmt_int(char *p, int v) {
	char t[12]; int n = 0;
	if (v == 0) t[n++] = '0';
	while (v > 0) { t[n++] = '0' + v % 10; v /= 10; }
	while (n) *p++ = t[--n];
	*p = 0;
	return p;
}

/* text cut to max_w with "..." when it is too long */
static void tc_text_fit(TileCanvas *t, int x, int y, const char *s, int c, int bold, int max_w) {
	if (text_w(s, bold) <= max_w) { tc_text(t, x, y, s, c, bold, 999); return; }
	char buf[64]; int n = 0;
	int room = max_w - text_w("...", bold);
	while (s[n] && n < 60) {
		buf[n] = s[n]; buf[n + 1] = 0;
		if (text_w(buf, bold) > room) break;
		n++;
	}
	buf[n] = 0;
	tc_text(t, tc_text(t, x, y, buf, c, bold, 999), y, "...", c, bold, 999);
}

/* ---------------------------------------------------------------- date and clock */
static void draw_corner(TileCanvas *t, const char *s, int right) {
	for (int i = 0; i < CORNER_TILES * 32; i++) t->buf[i] = 0;
	tc_fill(t, 0, 0, 31, 12, UIC_BAR);
	tc_fill(t, 0, 13, 31, 13, UIC_LINE);
	int x = right ? 29 - text_w(s, 0) + 1 : 3;   /* clock ends at x 237, date starts at x 3 */
	tc_text(t, x, 2, s, UIC_MUTED, 0, 31);
}

void libui_corners(void) {
	if (corners_serial == clock_serial) return;
	corners_serial = clock_serial;
	char d[8], t[8];
	clock_date(d); clock_time(t);
	draw_corner(&left_tc, d, 0);
	draw_corner(&right_tc, t, 1);
	corners_dirty = 1;
}

void corners_map(void) {
	volatile u16 *map = (volatile u16 *)(VRAM_ADDR + LIB_SB_UI * 2048);
	for (int r = 0; r < 2; r++)
		for (int c = 0; c < 4; c++) {
			map[r * 32 + c] = (T_LEFT + r * 4 + c) | (UI_BANK << 12);
			map[r * 32 + 26 + c] = (T_RIGHT + r * 4 + c) | (UI_BANK << 12);
		}
}

/* ---------------------------------------------------------------- menu state */
enum { V_CLOSED, V_MENU, V_CONFIRM, V_NOROOM, V_INSTALL, V_NOTE, V_EMPTY };
enum { R_CLEAN, R_ADDONS, R_RESET, R_CHEATS, R_SAVE, R_COLOR, R_REMOVE, R_DELETE, R_COUNT };
static int color_changed;
static int view, row, game, hold, hold_timer;

int libui_menu_open(void) { return view != V_CLOSED && view != V_EMPTY; }
int libui_layer_on(void) { return view != V_CLOSED; }

static int row_off(int r) {
	if (r == R_DELETE) return 1;   /* deleting ROMs: later */
	if ((r == R_CLEAN || r == R_ADDONS) && installed_flag[game]) return 1;   /* already on the cart */
	if (r == R_ADDONS && !addon_reset[game] && cheat_count(game) == 0) return 1;   /* nothing to add */
	return 0;
}

/* grey key chip + label, like the bottom bar */
static int tc_button(TileCanvas *t, int x, int y, const char *key, const char *label) {
	int kw = text_w(key, 1) + 4;
	tc_rbox(t, x, y, x + kw - 1, y + 9, 3, UIC_GREYB);
	tc_text(t, x + 2, y, key, UIC_NAVY, 1, 999);
	return tc_text(t, x + kw + 3, y, label, UIC_INK, 0, 999);
}

static void badge(TileCanvas *t, int x1, int y, int on) {
	const char *s = on ? "EN" : "DIS";
	int x0 = x1 - 21;
	tc_rbox(t, x0, y, x1, y + 9, 2, on ? UIC_GREEN : UIC_RED);
	tc_text(t, x0 + (22 - text_w(s, 1)) / 2, y, s, UIC_NAVY, 1, 999);
}

static void frame(int h, int ring) {
	for (u32 i = 0; i < sizeof(menu_buf) / 4; i++) ((u32 *)menu_buf)[i] = 0;
	tc_rbox(&menu_tc, 0, 0, MENU_W - 1, h - 1, 4, ring);
	tc_rbox(&menu_tc, 1, 1, MENU_W - 2, h - 2, 3, UIC_BAR);
}

static void draw_menu(void) {
	frame(4 + 12 + R_COUNT * PITCH + 1, UIC_ACC);
	tc_text_fit(&menu_tc, 6, 3, games[game].title, UIC_MUTED, 0, MENU_W - 12);
	for (int r = 0; r < R_COUNT; r++) {
		int y = 16 + r * PITCH;
		int sub = r == R_RESET || r == R_CHEATS;
		int off = row_off(r);
		int ink = off ? UIC_LINE : r == R_DELETE ? UIC_CORAL : UIC_INK;
		if (r == row) { tc_rbox(&menu_tc, 4, y, MENU_W - 5, y + 11, 2, r == R_DELETE ? UIC_CORAL : UIC_ACC); ink = UIC_NAVY; }
		char buf[32];
		const char *label = buf;
		switch (r) {
		case R_CLEAN:  label = "Write to NOR clean"; break;
		case R_ADDONS: label = "Write to NOR with add-ons"; break;
		case R_RESET:  label = "Reset"; break;
		case R_CHEATS: cat(fmt_int(cat(buf, "Cheats("), cheat_count(game)), ")"); break;
		case R_COLOR:  label = "Cart color"; break;
		case R_SAVE:   label = "Save type"; break;
		case R_REMOVE: label = "Remove from Library"; break;
		case R_DELETE: label = "Delete from SD card"; break;
		}
		int x = 8;
		if (sub) x = tc_text(&menu_tc, 12, y + 1, ">", r == row ? UIC_NAVY : off ? UIC_LINE : UIC_MUTED, 0, 999) + 3;
		tc_text(&menu_tc, x, y + 1, label, ink, 0, sub ? MENU_W - 32 : MENU_W - 6);
		if (r == R_RESET) badge(&menu_tc, MENU_W - 8, y + 1, addon_reset[game]);
		if (r == R_CHEATS) badge(&menu_tc, MENU_W - 8, y + 1, cheat_count(game) > 0);
		if (r == R_SAVE || r == R_COLOR) {
			int c = r == row ? UIC_NAVY : UIC_MUTED;
			int opt = game_shell_opt(game);
			const char *v = r == R_SAVE ? save_override_names[save_override[game]] : opt ? shell_names[opt - 1] : "Auto";
			int x1 = MENU_W - 8, xr = x1 - text_w(">", 0) + 1;
			tc_text(&menu_tc, xr, y + 1, ">", c, 0, 999);
			int xv = xr - 3 - text_w(v, 0);
			tc_text(&menu_tc, xv, y + 1, v, r == row ? UIC_NAVY : UIC_INK, 0, 999);
			tc_text(&menu_tc, xv - 3 - text_w("<", 0), y + 1, "<", c, 0, 999);
		}
	}
}

static void draw_confirm(void) {
	frame(76, UIC_CORAL);
	tc_text(&menu_tc, 6, 4, "Delete from SD card?", UIC_CORAL, 1, 999);
	tc_text_fit(&menu_tc, 6, 16, games[game].title, UIC_INK, 0, MENU_W - 12);
	tc_text(&menu_tc, 6, 28, "The ROM file is deleted.", UIC_INK, 0, 999);
	tc_text(&menu_tc, 6, 38, "Its save file is kept.", UIC_MUTED, 0, 999);
	tc_button(&menu_tc, 6, 60, "B", "Cancel");
	tc_button(&menu_tc, MENU_W - 7 - (text_w("A", 1) + 7 + text_w("Delete", 0)), 60, "A", "Delete");
}

static const char *note_title, *note_a, *note_b;
static void draw_note(void) {
	frame(64, UIC_ACC);
	tc_text(&menu_tc, 6, 4, note_title, UIC_ACC, 1, 999);
	tc_text_fit(&menu_tc, 6, 16, games[game].title, UIC_INK, 0, MENU_W - 12);
	tc_text(&menu_tc, 6, 28, note_a, UIC_MUTED, 0, 999);
	if (note_b) tc_text(&menu_tc, 6, 38, note_b, UIC_MUTED, 0, 999);
	tc_button(&menu_tc, MENU_W - 7 - (text_w("A", 1) + 7 + text_w("OK", 0)), 50, "A", "OK");
}

static void draw_empty(void) {
	frame(92, UIC_ACC);
	tc_text(&menu_tc, 6, 6, "Your Library is empty", UIC_ACC, 1, 999);
	tc_text(&menu_tc, 6, 22, "R opens the Browser.", UIC_INK, 0, 999);
	tc_text(&menu_tc, 6, 32, "There, A on a game adds", UIC_INK, 0, 999);
	tc_text(&menu_tc, 6, 42, "it. Select on a folder", UIC_INK, 0, 999);
	tc_text(&menu_tc, 6, 52, "adds all of its games.", UIC_INK, 0, 999);
	tc_text(&menu_tc, 6, 68, "L: games on the cart", UIC_MUTED, 0, 999);
	tc_text(&menu_tc, 6, 78, "Start: Settings", UIC_MUTED, 0, 999);
}

static void draw_noroom(void) {
	frame(64, UIC_CORAL);
	tc_text(&menu_tc, 6, 4, "Not enough room", UIC_CORAL, 1, 999);
	tc_text_fit(&menu_tc, 6, 16, games[game].title, UIC_INK, 0, MENU_W - 12);
	tc_text(&menu_tc, 6, 28, "No gap in flash is big", UIC_MUTED, 0, 999);
	tc_text(&menu_tc, 6, 38, "enough. Delete a game first.", UIC_MUTED, 0, 999);
	tc_button(&menu_tc, MENU_W - 7 - (text_w("A", 1) + 7 + text_w("OK", 0)), 50, "A", "OK");
}

static void draw_install(void) {
	frame(76, UIC_ACC);
	tc_text(&menu_tc, 6, 4, "Install to the cart?", UIC_INK, 1, 999);
	tc_text_fit(&menu_tc, 6, 16, games[game].title, UIC_ACC, 0, MENU_W - 12);
	tc_text(&menu_tc, 6, 28, "In the first gap it fits.", UIC_INK, 0, 999);
	tc_text(&menu_tc, 6, 38, "Clean, no add-ons.", UIC_MUTED, 0, 999);
	tc_button(&menu_tc, 6, 60, "B", "Cancel");
	tc_button(&menu_tc, MENU_W - 7 - (text_w("A", 1) + 7 + text_w("Install", 0)), 60, "A", "Install");
}

static void redraw(void) {
	switch (view) {
	case V_INSTALL: draw_install(); break;
	case V_MENU: draw_menu(); break;
	case V_CONFIRM: draw_confirm(); break;
	case V_NOROOM: draw_noroom(); break;
	case V_NOTE: draw_note(); break;
	case V_EMPTY: draw_empty(); break;
	}
	menu_dirty = 1;
}

/* ---------------------------------------------------------------- setup / vblank */
void libui_setup(void) {
	volatile u16 *map = (volatile u16 *)(VRAM_ADDR + LIB_SB_MENU * 2048);
	for (int i = 0; i < 1024; i++) map[i] = 0;
	for (int r = 0; r < MENU_TH; r++)
		for (int c = 0; c < MENU_TW; c++)
			map[(MENU_TY + r) * 32 + MENU_TX + c] = (T_MENU + r * MENU_TW + c) | (UI_BANK << 12);
	BGCNT(3) = 0 | (LIB_CB_UI << 2) | (LIB_SB_MENU << 8);
	BGHOFS(3) = (u16)-4; BGVOFS(3) = 0;   /* 152 px box centered: x 44..195 */
	corners_serial = 0xFFFFFFFF;
	libui_corners();
	dma_copy32((void *)TILE_ADDR(T_LEFT), left_buf, sizeof(left_buf));
	dma_copy32((void *)TILE_ADDR(T_RIGHT), right_buf, sizeof(right_buf));
	corners_dirty = 0;
	if (view != V_CLOSED) { redraw(); dma_copy32((void *)TILE_ADDR(T_MENU), menu_buf, sizeof(menu_buf)); menu_dirty = 0; }
	screen_dim = (view != V_CLOSED && view != V_EMPTY) ? 10 : 0;
}

void libui_vblank(void) {
	if (corners_dirty) {
		dma_copy32((void *)TILE_ADDR(T_LEFT), left_buf, sizeof(left_buf));
		dma_copy32((void *)TILE_ADDR(T_RIGHT), right_buf, sizeof(right_buf));
		corners_dirty = 0;
	}
	if (menu_dirty) {
		dma_copy32((void *)TILE_ADDR(T_MENU), menu_buf, sizeof(menu_buf));
		menu_dirty = 0;
	}
}

/* ---------------------------------------------------------------- input */
void libui_empty(void) { view = V_EMPTY; screen_dim = 0; redraw(); }
void libui_leave_empty(void) { if (view == V_EMPTY) { view = V_CLOSED; screen_dim = 0; } }
void libui_noroom(int g) { game = g; view = V_NOROOM; screen_dim = 10; redraw(); }
/* a one-line note too wide for the box goes on two lines, split at the last space that fits */
static char note_wrap[64];
void libui_note(int g, const char *title, const char *a, const char *b) {
	if (a && !b && strchr(a, '\n') && strlen(a) < sizeof note_wrap) {   /* a set break */
		memcpy(note_wrap, a, strlen(a) + 1);
		char *nl = strchr(note_wrap, '\n');
		*nl = 0; a = note_wrap; b = nl + 1;
	} else if (a && !b && text_w(a, 0) > MENU_W - 12 && strlen(a) < sizeof note_wrap) {
		memcpy(note_wrap, a, strlen(a) + 1);
		int cut = -1;
		for (int i = 0; note_wrap[i]; i++) {
			if (note_wrap[i] != ' ') continue;
			note_wrap[i] = 0;
			int fits = text_w(note_wrap, 0) <= MENU_W - 12;
			note_wrap[i] = ' ';
			if (fits) cut = i; else break;
		}
		if (cut > 0) { note_wrap[cut] = 0; a = note_wrap; b = note_wrap + cut + 1; }
	}
	game = g; note_title = title; note_a = a; note_b = b; view = V_NOTE; screen_dim = 10; redraw();
}
void libui_install(int g) { game = g; view = V_INSTALL; screen_dim = 10; redraw(); }

void libui_open(int g, int r) {
	game = g; row = r; view = V_MENU;
	while (row_off(row)) row = (row + 1) % R_COUNT;
	screen_dim = 10;
	redraw();
}

/* the screen comes back from the cheat list with the menu open on Cheats */
static int reopen_row = -1;
void lib_menu_reopen(int r) { reopen_row = r; }
int libui_take_reopen(void) { int r = reopen_row; reopen_row = -1; return r; }

static void close_menu(void) {
	view = V_CLOSED; screen_dim = 0;
	if (color_changed) { color_changed = 0; store_save_library(); }   /* one write, when the menu closes */
}

static int repeat(u16 keys, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if ((keys & key) && hold == key && ++hold_timer >= 18 && (hold_timer - 18) % 5 == 0) return 1;
	return 0;
}

static void remove_from_list(void) {
	lib_remove(game);
	store_save_library();
	close_menu();
	lib_list_changed();
}

void libui_update(u16 keys, u16 pressed) {
	switch (view) {
	case V_MENU: {
		int dir = repeat(keys, pressed, K_DOWN) - repeat(keys, pressed, K_UP);
		if (dir) {
			do row = (row + dir + R_COUNT) % R_COUNT; while (row_off(row));
			redraw();
		}
		if (pressed & (K_B | K_SELECT)) { close_menu(); return; }
		if (row == R_SAVE && (pressed & (K_LEFT | K_RIGHT | K_A))) {
			int d = (pressed & K_LEFT) ? SO_COUNT - 1 : 1;
			save_override[game] = (save_override[game] + d) % SO_COUNT;
			redraw();
			return;
		}
		if (row == R_COLOR && (pressed & (K_LEFT | K_RIGHT | K_A))) {   /* Auto, then the colors */
			int n = SHELL_PICKABLE + 1;
			int d = (pressed & K_LEFT) ? n - 1 : 1;
			game_set_shell_opt(game, (game_shell_opt(game) + d) % n);
			color_changed = 1;
			lib_recolor(game);
			redraw();
			return;
		}
		if (!(pressed & K_A)) return;
		switch (row) {
		case R_CLEAN: case R_ADDONS:   /* off to the Writing to NOR screen */
			if (write_start(game, row == R_ADDONS, TAB_LIBRARY) < 0) libui_note(game, "Install", write_why, 0);
			else close_menu();
			break;
		case R_RESET:
			addon_reset[game] ^= 1; redraw(); break;
		case R_CHEATS:
			cheat_game = game;
			lib_menu_reopen(R_CHEATS);
			switch_tab(SCREEN_CHEATS); break;
		case R_REMOVE:
			remove_from_list(); break;
		case R_DELETE:
			view = V_CONFIRM; redraw(); break;
		}
		break;
	}
	case V_CONFIRM:
		if (pressed & K_B) { view = V_MENU; redraw(); }
		else if (pressed & K_A) remove_from_list();   /* demo: the file "goes"; the cart leaves the Library */
		break;
	case V_NOROOM: case V_NOTE:
		if (pressed & (K_A | K_B)) close_menu();
		break;
	case V_INSTALL:
		if (pressed & K_B) close_menu();
		else if (pressed & K_A) {
			if (write_start(game, 0, TAB_LIBRARY) < 0) libui_note(game, "Install", write_why, 0);
			else close_menu();
		}
		break;
	}
}
