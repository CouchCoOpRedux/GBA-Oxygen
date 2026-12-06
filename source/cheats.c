/*
 * Oxygen - the cheats for one game (opened from the Library's menu)
 *
 * The game's .cht file (cht.c finds and reads it). The cheats picked here go into
 * the game when it's written with "Write to NOR with add-ons"; in the game,
 * L+R+Select turns them off and on.
 *
 * Up / Down pick a cheat (L / R a page at a time). A turns a plain cheat on or off,
 * or opens the list of values for a cheat that has several; Left turns it off.
 * B returns to the Library menu (the picks are saved to the SD card).
 *
 * Mode 4 bitmap, like the Installed tab: the whole page is redrawn into the
 * hidden page on each change and shown at the next VBlank.
 */
#include <string.h>
#include "ui4.h"
#include "cht.h"
void ui4_scrollbar(int x, int y, int h, int total, int visible, int first);

int cheat_game;

/* ---------------------------------------------------------------- screen */
#define ROW_Y     29
#define ROW_PITCH 14
#define ROWS      7

static int sel, top, page, flip, dirty, hold, hold_timer;
static int state;          /* 0 reading, 1 cheats, 2 one cheat's values, 3 no file */
static int vsel, vtop, vn;  /* the values list */
static u32 drawn_serial;

static u16 *page_addr(int p) { return (u16 *)(VRAM_ADDR + (p ? 0xA000 : 0)); }
static char *fmt_int(char *p, int v) {
	char t[12]; int n = 0;
	if (v == 0) t[n++] = '0';
	while (v > 0) { t[n++] = '0' + v % 10; v /= 10; }
	while (n) *p++ = t[--n];
	*p = 0;
	return p;
}
static int text(int x, int y, const char *s, int c, int bold) { return text_clip(x, y, s, c, bold, 0, 239); }
static void text_right(int x1, int y, const char *s, int c, int bold) { text(x1 - text_w(s, bold) + 1, y, s, c, bold); }
static void text_mid(int y, const char *s, int c) { text((240 - text_w(s, 0)) / 2, y, s, c, 0); }

/* a value chip at the right of a row; returns where the name has to stop */
static int chip(int y, const char *vs, int on, int maxw) {
	char b[40];
	int i = 0;
	while (vs[i] && i < 39) { b[i] = vs[i]; i++; }
	b[i] = 0;
	while (i > 1 && text_w(b, 1) + 6 > maxw) { b[--i] = 0; if (i > 2) { b[i - 1] = '.'; } }
	int w = text_w(b, 1) + 6;
	if (w < 22) w = 22;
	rbox(229 - w + 1, y + 1, 229, y + 10, 2, on ? C_GREEN : C_RED);
	text(229 - w + 1 + (w - text_w(b, 1)) / 2, y + 1, b, C_NAVY, 1);
	return 229 - w - 4;
}

static void draw(void) {
	vpage = page_addr(!page);
	dma_copy32(vpage, cheat_bg, 240 * 160);
	char buf[72];
	clock_date(buf); text(3, 2, buf, C_MUTED, 0);
	clock_time(buf); text_right(237, 2, buf, C_MUTED, 0);
	drawn_serial = clock_serial;

	int g = cheat_game;
	const char *t = games[g].title;
	if (state == 2) { cht_name(sel, buf, sizeof buf); t = buf; }
	char on[16];
	int onw = 0, n = state == 1 ? cht_n() : 0;
	if (state == 1 && n) { fmt_int(on, cht_on_count()); onw = text_w(on, 0) + text_w(" on", 0); }
	text_clip(6, 17, t, C_MUTED, 0, 6, 6 + 232 - (onw ? onw + 8 : 0) - 1);
	if (onw) text(text(236 - onw, 17, on, C_TEAL, 0), 17, " on", C_INK, 0);
	fill(4, 27, 235, 27, C_LINE);

	if (state == 0) text_mid(70, "Reading the cheat file...", C_MUTED);
	else if (state == 3 || (state == 1 && !n)) {
		text_mid(64, state == 3 ? "No cheat file for this game" : "No cheats in its cheat file", C_MUTED);
		text_mid(76, state == 3 ? "on the SD card (SD:/CHEAT)." : "", C_MUTED);
	} else if (state == 1) {
		for (int i = top; i < n && i < top + ROWS; i++) {
			int y = ROW_Y + (i - top) * ROW_PITCH;
			int ink = C_INK;
			if (i == sel) { rbox(4, y, 233, y + 11, 2, C_ACC); ink = C_NAVY; }
			char val[40];
			int v = cht_value(i, val, sizeof val);
			int many = cht_nopts(i) > 1;
			const char *vs = v == 2 ? val : v == 1 ? "ON" : many ? "OFF ..." : "OFF";
			int stop = chip(y, vs, v != 0, 110);
			cht_name(i, buf, 64);
			text_clip(8, y + 1, buf, ink, 0, 8, stop);
		}
		ui4_scrollbar(236, ROW_Y, ROWS * ROW_PITCH - 2, n, ROWS, top);
		text_mid(132, "In game: L+R+Select = cheats on / off", C_MUTED);
	} else {
		int ch = cht_opt_chosen(sel);
		for (int i = vtop; i < vn + 1 && i < vtop + ROWS; i++) {   /* row 0: Off */
			int y = ROW_Y + (i - vtop) * ROW_PITCH;
			int ink = C_INK;
			if (i == vsel) { rbox(4, y, 233, y + 11, 2, C_ACC); ink = C_NAVY; }
			if (i == 0) strcpy(buf, "Off"); else cht_opt_name(i - 1, buf, 64);
			int picked = i == 0 ? ch < 0 : ch == i - 1;
			int stop = 226;
			if (picked) stop = chip(y, i ? "PICKED" : "OFF", i != 0, 60);
			text_clip(8, y + 1, buf, ink, 0, 8, stop);
		}
		ui4_scrollbar(236, ROW_Y, ROWS * ROW_PITCH - 2, vn + 1, ROWS, vtop);
		char m[40];
		fmt_int(ui_cat(m, "Values: "), vn);
		text_mid(132, m, C_MUTED);
	}
	flip = 1;
	dirty = 0;
}

void cheats_enter(void) {
	theme_build();
	theme_load_mode4();
	volatile u16 *oam = (volatile u16 *)OAM_ADDR;
	for (int i = 0; i < 128; i++) oam[i * 4] = 0x0200;
	sel = 0; top = 0; page = 0; state = 0;
	draw();
	dma_copy32(page_addr(0), page_addr(1), 240 * 160);
	flip = 0;
	DISPCNT = 4 | DCNT_BG2;
}

void cheats_vblank(void) {
	if (flip) {
		page ^= 1; flip = 0;
		DISPCNT = 4 | DCNT_BG2 | (page ? DCNT_PAGE : 0);
	}
}

static int repeat(u16 keys, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if ((keys & key) && hold == key && ++hold_timer >= 18 && (hold_timer - 18) % 5 == 0) return 1;
	return 0;
}

/* Up / Down / L / R in a list of n */
static int move(u16 keys, u16 pressed, int *s, int *t, int n) {
	int old = *s;
	if (repeat(keys, pressed, K_UP) && *s > 0) (*s)--;
	if (repeat(keys, pressed, K_DOWN) && *s < n - 1) (*s)++;
	if (repeat(keys, pressed, K_L)) { *s -= ROWS; if (*s < 0) *s = 0; }
	if (repeat(keys, pressed, K_R)) { *s += ROWS; if (*s > n - 1) *s = n - 1; }
	if (*s < *t) *t = *s;
	if (*s >= *t + ROWS) *t = *s - ROWS + 1;
	return *s != old;
}

void cheats_update(u16 keys, u16 pressed) {
	if (state == 0) {   /* the screen says "Reading" first */
		if (flip) return;
		int n = cht_open(cheat_game);
		state = n < 0 ? 3 : 1;
		dirty = 1;
	} else if (state == 2) {
		if (pressed & K_B) { state = 1; dirty = 1; }
		else if (pressed & K_A) {
			if (vsel == 0) cht_off(sel); else cht_choose(sel, vsel - 1);
			state = 1; dirty = 1;
		} else if (move(keys, pressed, &vsel, &vtop, vn + 1)) dirty = 1;
	} else {
		if (pressed & K_B) {
			cht_close();
			lib_menu_reopen(3);        /* back to the menu, on the Cheats row */
			switch_tab(TAB_LIBRARY);
			return;
		}
		int n = state == 1 ? cht_n() : 0;
		if (n) {
			if (move(keys, pressed, &sel, &top, n)) dirty = 1;
			if (pressed & (K_A | K_RIGHT)) {
				if (!cht_toggle(sel)) {   /* several values: pick one */
					vn = cht_load_opts(sel);
					int ch = cht_opt_chosen(sel);
					vsel = ch + 1; vtop = vsel > ROWS - 1 ? vsel - ROWS + 1 : 0;
					state = 2;
				}
				dirty = 1;
			}
			if (pressed & K_LEFT) { cht_off(sel); dirty = 1; }
		}
	}
	if (drawn_serial != clock_serial) dirty = 1;
	if (dirty && !flip) draw();
}
