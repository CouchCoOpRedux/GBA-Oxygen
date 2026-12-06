/*
 * Oxygen - Writing to NOR
 *
 * Opened from the Library (menu, or A on a game that isn't installed) and
 * from the Browser (Select > Write to NOR clean). The cart sinks into a slot
 * while a striped bar fills, and the storage map shows where it goes: the first
 * place it fits (install.c's inst_room).
 *
 * The writing itself is install.c, a piece at a time between frames.
 *
 * The cart is the half-size Library sprite (two 64x64 8bpp sprites). A
 * window over the slot front hides the bottom of the cart, so it looks like
 * it goes into the slot. The page is redrawn in full every frame.
 */
#include "ui4.h"
static u16 wpal[HALF_PAL_COUNT];

static int w_game, w_addons, w_reset, w_cheats, w_return;
static int w_start, w_gap, w_existing, w_need;
static int w_t, w_done;
static const char *w_fail;
const char *write_why;   /* why write_start said no */

#define CART_X 56          /* left sprite; the cart itself starts 14 px in */
#define CART_Y 18
#define SLOT_X0 58
#define SLOT_Y0 70
#define SLOT_X1 181
#define SLOT_Y1 87
#define BAR_X 4
#define BAR_Y 132
#define BAR_W 232
#define BAR_H 10

int write_start(int game, int addons, int return_tab) {
	inst_load();
	int reset = addons && addon_reset[game], cheats = addons && cheat_count(game) > 0;
	write_why = addons ? inst_begin_addons(game, reset, cheats) : inst_begin(game);
	if (write_why) return -1;
	w_game = game; w_return = return_tab;
	w_addons = addons; w_reset = reset; w_cheats = cheats ? inst_cheats : 0;
	extern u32 inst_addr, inst_need;
	w_start = (inst_addr - 0x800000) >> 17;
	w_need = inst_need >> 17;
	w_gap = TOTAL_BLOCKS - w_start; w_existing = 0;
	w_t = 0; w_done = 0; w_fail = 0;
	switch_tab(SCREEN_WRITE);
	return 0;
}

void write_enter(void) {
	ui4_enter();
	/* the target's dark "still empty" color: its bar color pushed toward the background */
	u16 c = mix15(theme_game_color(w_game), pal4[C_BG], 150);
	pal4[C_TARGET] = c; pal4[128 + C_TARGET] = c;
	BGPAL[C_TARGET] = c;
	dma_copy32((void *)(OBJ_VRAM + 0x4000), games[w_game].half[0], HALF_BYTES);
	game_half((void *)(OBJ_VRAM + 0x4000), 0, w_game, wpal);
	for (int i = 0; i < HALF_PAL_COUNT; i++) OBJPAL[1 + i] = wpal[i];
	OBJPAL[0] = 0;
}

/* tenths of a block -> "5.0" (MB) */
static char *mb(char *p, int blocks_x10) {
	int tenths_mb = blocks_x10 / 8;
	p = ui_int(p, tenths_mb / 10);
	*p++ = '.';
	return ui_int(p, tenths_mb % 10);
}

static void draw(void) {
	int pct = w_done ? 100 : inst_total_bytes ? (int)(inst_done_bytes / (inst_total_bytes / 100 + 1)) : 0;
	if (pct > 100) pct = 100;
	int need = w_need;
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title(w_fail ? "Couldn't write" : w_done ? "Written to NOR" : "Writing to NOR");

	/* the slot the cart goes into; its front is drawn over the cart by the window */
	rbox(SLOT_X0, SLOT_Y0, SLOT_X1, SLOT_Y1, 4, C_LINE);
	rbox(SLOT_X0, SLOT_Y0 + 2, SLOT_X1, SLOT_Y1, 4, C_DEEP);
	fill(SLOT_X0 + 4, SLOT_Y1 + 1, SLOT_X1 - 4, SLOT_Y1 + 1, C_LINE);
	rbox(SLOT_X0 + 8, SLOT_Y0 + 5, SLOT_X1 - 8, SLOT_Y0 + 7, 1, C_SLIT);

	/* progress bar with moving stripes */
	int bx0 = 20, bx1 = 219, by0 = 93, by1 = 102;
	rbox(bx0, by0, bx1, by1, 3, C_INK);
	rbox(bx0 + 1, by0 + 1, bx1 - 1, by1 - 1, 2, C_BAR);
	int w = (bx1 - bx0 - 1) * pct / 100;
	if (w > 0) {
		rbox(bx0 + 1, by0 + 1, bx0 + w, by1 - 1, 2, C_ACC);
		int phase = w_done ? 0 : (w_t / 6) * 2;
		for (int x = bx0 + 1; x <= bx0 + w; x++)
			if (((x - phase) & 7) < 4) fill(x, by0 + 2, x, by1 - 2, C_STRIPE);
	}

	char buf[40], *p;
	ui_cat(mb(ui_cat(mb(buf, need * 10 * pct / 100), " / "), need * 10), " MB \x7f ");
	int xp = t_text(bx0, 106, buf, C_INK, 0);
	ui_cat(ui_int(buf, pct), "%");
	t_text(xp, 106, buf, C_TEAL, 0);
	if (!w_reset && !w_cheats) ui_cat(buf, "Clean, no add-ons");
	else {
		p = buf; *p = 0;
		if (w_reset) p = ui_cat(p, "Reset");
		if (w_reset && w_cheats) p = ui_cat(p, " + ");
		if (w_cheats) p = ui_cat(ui_int(p, w_cheats), w_cheats == 1 ? " cheat" : " cheats");
	}
	t_right(bx1, 106, buf, C_MUTED, 0);

	/* where it goes */
	if (w_fail) t_text(BAR_X, 121, w_fail, C_CORAL, 0);
	else {
		extern u32 inst_addr;
		extern int inst_skipped;
		w_start = (inst_addr - 0x800000) >> 17;   /* (moves when a bad block is stepped over) */
		p = ui_cat(buf, inst_skipped ? "Bad block skipped: at " : "Goes at ");
		ui_cat(ui_int(p, (w_start + 64) / 8), " MB");
		t_text(BAR_X, 121, buf, C_MUTED, 0);
		int spare = inst_spare;   /* free room once it's on (no bad blocks, nothing Avoid memory keeps off) */
		if (spare == 0) ui_cat(buf, "Fills the cart");
		else { p = ui_int(buf, spare / 8); if (spare % 8) { *p++ = '.'; p = ui_int(p, (spare % 8) * 10 / 8); } ui_cat(p, " MB left"); }
		t_right(BAR_X + BAR_W - 1, 121, buf, C_TEAL, 0);
	}

	/* storage map: the other games, then the target filling up */
	rbox(BAR_X, BAR_Y, BAR_X + BAR_W - 1, BAR_Y + BAR_H - 1, 2, C_LINE);
	hatch(BAR_X, BAR_Y + 1, BAR_X + BAR_W - 1, BAR_Y + BAR_H - 2, C_BAR, C_HATCH);
	fill(BAR_X, BAR_Y + 1, BAR_X, BAR_Y + BAR_H - 2, C_LINE);
	fill(BAR_X + BAR_W - 1, BAR_Y + 1, BAR_X + BAR_W - 1, BAR_Y + BAR_H - 2, C_LINE);
	for (int i = 0; i < inst_count(); i++) {
		int g, s, b;
		inst_get(i, &g, &s, &b);
		if (g == w_game) continue;
		int x0 = BAR_X + s * BAR_W / TOTAL_BLOCKS, x1 = BAR_X + (s + b) * BAR_W / TOTAL_BLOCKS - 1;
		fill(x0, BAR_Y, x1, BAR_Y + BAR_H - 1, C_GAME_BAR(g));
		fill(x1, BAR_Y, x1, BAR_Y + BAR_H - 1, C_GAME_SHADE(g));
	}
	int x0 = BAR_X + w_start * BAR_W / TOTAL_BLOCKS, x1 = BAR_X + (w_start + need) * BAR_W / TOTAL_BLOCKS - 1;
	fill(x0, BAR_Y, x1, BAR_Y + BAR_H - 1, C_TARGET);
	int xf = x0 + (x1 - x0 + 1) * pct / 100 - 1;
	if (xf >= x0) fill(x0, BAR_Y, xf, BAR_Y + BAR_H - 1, C_GAME_BAR(w_game));
	if (health_bad_n)   /* bad blocks of the flash (health.c) */
		for (int b = 0; b < TOTAL_BLOCKS; b++)
			if (health_is_bad((u32)(b + NOR_GAME_BASE_PAGE) << 17)) { int x = BAR_X + b * BAR_W / TOTAL_BLOCKS; if (x < BAR_X + 1) x = BAR_X + 1; if (x > BAR_X + BAR_W - 3) x = BAR_X + BAR_W - 3; fill(x, BAR_Y, x + 1, BAR_Y + BAR_H - 1, C_RED); }
	int ring = w_done || ((w_t / 24) & 1) == 0 ? C_INK : C_MUTED;
	fill(x0, BAR_Y, x1, BAR_Y, ring); fill(x0, BAR_Y + BAR_H - 1, x1, BAR_Y + BAR_H - 1, ring);
	fill(x0, BAR_Y, x0, BAR_Y + BAR_H - 1, ring); fill(x1, BAR_Y, x1, BAR_Y + BAR_H - 1, ring);

	if (w_done || w_fail) ui4_buttons(0, 0, "Done");
	else t_center(149, "Don't turn off the power", C_MUTED, 0);

	ui4_window(SLOT_X0, SLOT_Y0, SLOT_X1, SLOT_Y1 + 1);
	ui4_present(0);
}

void write_vblank(void) {
	/* the cart bobs down into the slot and back: 0,1,2,3,2,1 px every 6 frames */
	static const u8 bob[6] = { 0, 1, 2, 3, 2, 1 };
	int y = CART_Y + (w_done ? 3 : bob[(w_t / 6) % 6]);
	volatile u16 *oam = (volatile u16 *)OAM_ADDR;
	oam[0] = (y & 0xFF) | (1 << 13); oam[1] = CART_X | (3 << 14); oam[2] = 512;
	oam[4] = (y & 0xFF) | (1 << 13); oam[5] = (CART_X + 64) | (3 << 14); oam[6] = 640;
	ui4_vblank();
}

void write_update(u16 keys, u16 pressed) {
	(void)keys;
	w_t++;
	if (!w_done && !w_fail) {
		/* write for up to two frames, then show how far it got */
		u32 f0 = vbl_frames;
		int r;
		do r = inst_step(); while (r == 0 && vbl_frames - f0 < 2);
		if (r < 0) w_fail = inst_error();
		else if (r == 1) {
			w_fail = inst_finish();
			if (!w_fail) { w_done = 1; w_t = 0; inst_load(); }
		}
	} else if ((w_done && w_t >= 120) || (pressed & (K_A | K_B))) { switch_tab(w_return); return; }
	if (!ui4_pending()) draw();
}
