/*
 * Oxygen - Erase all games (Settings > Erase all games, after two confirms)
 *
 * The cart's flash as a big storage map; a scan line crosses it from left to
 * right and the games it passes are erased. The list below shows each game
 * as Waiting, Erasing or Erased.
 *
 * install.c does the work: the game table is emptied first, then each game's
 * first block is erased, one per frame.
 */
#include "ui4.h"

#define MAP_X 20
#define MAP_Y 34
#define MAP_W 200
#define MAP_H 34

static int t, done, n, k;
static const char *fail;
static int gm[MAX_INST] __attribute__((section(".sbss"))), st[MAX_INST] __attribute__((section(".sbss"))), bl[MAX_INST] __attribute__((section(".sbss")));

void erase_enter(void) {
	ui4_enter();
	n = inst_count();
	for (int i = 0; i < n; i++) inst_get(i, &gm[i], &st[i], &bl[i]);
	t = 0; done = 0; k = 0;
	fail = nor_erase_all_begin();
}

static void draw(void) {
	int sweep = done ? TOTAL_BLOCKS : fail ? 0 : k < n ? st[k] : TOTAL_BLOCKS;   /* up to the game being erased */
	char buf[40];
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title(fail ? "Couldn't erase" : done ? "All games erased" : "Erasing all games");

	int used = 0;
	for (int i = 0; i < n; i++) {
		int end = st[i] + bl[i], s0 = st[i] > sweep ? st[i] : sweep;
		if (end > s0) used += end - s0;
	}
	ui_cat(ui_int(ui_cat(buf, "Flash \x7f "), TOTAL_BLOCKS / 8), " MB");
	t_text(MAP_X, 22, buf, C_MUTED, 0);
	int x = MAP_X + MAP_W - text_w(" MB free", 0);
	t_text(x, 22, " MB free", C_INK, 0);
	ui_int(buf, (TOTAL_BLOCKS - used) / 8);
	t_right(x - 1, 22, buf, C_TEAL, 0);

	/* the map: hatched empty flash, games still there, the scan line */
	hatch(MAP_X, MAP_Y, MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_BAR, C_HATCH);
	for (int i = 0; i < n; i++) {
		int end = st[i] + bl[i], s0 = st[i] > sweep ? st[i] : sweep;
		if (end <= s0) continue;
		int x0 = MAP_X + s0 * MAP_W / TOTAL_BLOCKS, x1 = MAP_X + end * MAP_W / TOTAL_BLOCKS - 1;
		fill(x0, MAP_Y, x1, MAP_Y + MAP_H - 1, C_GAME_BAR(gm[i]));
		fill(x1, MAP_Y + 1, x1, MAP_Y + MAP_H - 2, C_GAME_SHADE(gm[i]));
	}
	fill(MAP_X, MAP_Y, MAP_X + MAP_W - 1, MAP_Y, C_LINE);
	fill(MAP_X, MAP_Y + MAP_H - 1, MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_LINE);
	fill(MAP_X, MAP_Y, MAP_X, MAP_Y + MAP_H - 1, C_LINE);
	fill(MAP_X + MAP_W - 1, MAP_Y, MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_LINE);
	pset(MAP_X, MAP_Y, C_BG); pset(MAP_X + MAP_W - 1, MAP_Y, C_BG);
	pset(MAP_X, MAP_Y + MAP_H - 1, C_BG); pset(MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_BG);
	if (!done && ((t / 18) & 1) == 0) {
		int sx = MAP_X + sweep * MAP_W / TOTAL_BLOCKS;
		if (sx > MAP_X + MAP_W - 2) sx = MAP_X + MAP_W - 2;
		fill(sx, MAP_Y, sx + 1, MAP_Y + MAP_H - 1, C_SCAN);
	}

	/* the games: 4 rows, following the one being erased */
	int first = 0;
	for (int i = 0; i < n; i++) if (sweep >= st[i]) first = i - 1;
	if (first > n - 4) first = n - 4;
	if (first < 0) first = 0;
	for (int r = 0; r < 4 && first + r < n; r++) {
		int i = first + r, y = 76 + r * 12;
		int gone = sweep >= st[i] + bl[i], now = !gone && sweep >= st[i];
		fill(MAP_X, y + 1, MAP_X + 7, y + 7, gone ? C_LINE : C_GAME_BAR(gm[i]));
		const char *s = gone ? "Erased" : now ? "Erasing" : "Waiting";
		int sw = text_w(s, 0);
		t_fit(MAP_X + 13, y, games[gm[i]].title, gone ? C_FAINT : C_INK, 0, MAP_W - 13 - sw - 6);
		t_right(MAP_X + MAP_W - 1, y, s, gone ? C_GREEN : now ? C_CORAL : C_FAINT, 0);
	}
	if (!n) t_center(90, "No games on the cart", C_MUTED, 0);

	/* progress */
	int pct = done ? 100 : n ? k * 100 / n : 0;
	int bx0 = MAP_X, bx1 = MAP_X + MAP_W - 1, by0 = 126, by1 = 135;
	rbox(bx0, by0, bx1, by1, 3, C_INK);
	rbox(bx0 + 1, by0 + 1, bx1 - 1, by1 - 1, 2, C_BAR);
	int w = (bx1 - bx0 - 1) * pct / 100;
	if (w > 0) {
		rbox(bx0 + 1, by0 + 1, bx0 + w, by1 - 1, 2, C_CORAL);
		int phase = done ? 0 : (t / 6) * 2;
		for (int xx = bx0 + 1; xx <= bx0 + w; xx++)
			if (((xx - phase) & 7) < 4) fill(xx, by0 + 2, xx, by1 - 2, C_STRIPE2);
	}
	if (fail) ui_cat(buf, fail);
	else if (done) ui_cat(buf, "Done");
	else ui_cat(ui_int(ui_cat(ui_int(ui_cat(buf, "Game "), k + 1), " of "), n), "");
	t_text(bx0, 139, buf, fail ? C_CORAL : C_MUTED, 0);
	ui_cat(ui_int(buf, pct), "%");
	t_right(bx1, 139, buf, C_TEAL, 0);

	if (done || fail) ui4_buttons(0, 0, "Done");
	else t_center(149, "Don't turn off the power", C_MUTED, 0);
	ui4_present(0);
}

void erase_vblank(void) { ui4_vblank(); }

void erase_update(u16 keys, u16 pressed) {
	(void)keys;
	t++;
	if (!done && !fail && t > 20) {   /* (a moment to see the map first) */
		if (nor_erase_all_step()) { done = 1; inst_load(); }
		int total;
		k = nor_erase_all_progress(&total);
	} else if ((done || fail) && (pressed & (K_A | K_B))) { inst_load(); switch_tab(TAB_INSTALLED); return; }
	if (!ui4_pending()) draw();
}
