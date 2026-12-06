/*
 * Oxygen - Cart health (Settings > Cart health)
 *
 * The cart's flash as a map: the games, and the 128 KB blocks known to be bad (red).
 * A checks the games on the cart (read only: install.c's chk_*): against their install
 * records, or their ROMs on the SD card for games written before alpha 6.4. Blocks that
 * differ (the same way twice) are marked bad, and writing steps over them from then on;
 * blocks that read unsteadily are only shown. After a check, A repairs them: each block
 * is erased and written again where it is (rep_*). Select forgets the bad-block list
 * (after a confirm). B goes back to Settings (stops a check first).
 */
#include "ui4.h"

#define MAP_X 20
#define MAP_Y 34
#define MAP_W 200
#define MAP_H 30
#define ROWS  4

static int t, phase, confirm, scroll;   /* phase 0 ready, 1 checking, 2 done, 3 repairing, 4 repaired; confirm 1 forget, 2 repair */
static int ng, gnor[MAX_NOR] __attribute__((section(".sbss"))), gst[MAX_NOR] __attribute__((section(".sbss"))), gbl[MAX_NOR] __attribute__((section(".sbss")));

static void list(void) {
	ng = 0;
	for (int i = 0; i < nor_count && ng < MAX_NOR; i++) {
		gnor[ng] = i;
		gst[ng] = nor_table[i].rompage - NOR_GAME_BASE_PAGE;
		gbl[ng] = (nor_table[i].filesize + 0x1FFFF) >> 17;
		ng++;
	}
}

static const char *name_of(int i) {
	for (int k = 0; k < game_n; k++) if (game_nor(k) == gnor[i]) return games[k].title;
	return nor_table[gnor[i]].filename;
}
static int game_of(int i) {
	for (int k = 0; k < game_n; k++) if (game_nor(k) == gnor[i]) return k;
	return -1;
}

void check_enter(void) {
	ui4_enter();
	list();
	t = 0; phase = 0; confirm = 0; scroll = 0;
}

static void draw(void) {
	char buf[48];
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title(phase == 1 ? "Checking the games" : phase == 2 ? "Check done" : phase == 3 ? "Repairing" : phase == 4 ? "Repair done" : "Cart health");

	/* the summary line */
	ui_cat(ui_int(ui_cat(buf, "Flash \x7f "), TOTAL_BLOCKS / 8), " MB");
	t_text(MAP_X, 22, buf, C_MUTED, 0);
	if (health_bad_n) ui_cat(ui_int(buf, health_bad_n), health_bad_n == 1 ? " bad block" : " bad blocks");
	else ui_cat(buf, "No bad blocks known");
	t_right(MAP_X + MAP_W - 1, 22, buf, health_bad_n ? C_CORAL : C_GREEN, 0);

	/* the map: free flash hatched, the games, the bad blocks */
	hatch(MAP_X, MAP_Y, MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_BAR, C_HATCH);
	for (int i = 0; i < ng; i++) {
		int g = game_of(i);
		int x0 = MAP_X + gst[i] * MAP_W / TOTAL_BLOCKS, x1 = MAP_X + (gst[i] + gbl[i]) * MAP_W / TOTAL_BLOCKS - 1;
		if (x1 < x0) x1 = x0;
		fill(x0, MAP_Y, x1, MAP_Y + MAP_H - 1, g >= 0 ? C_GAME_BAR(g) : C_FAINT);
		fill(x1, MAP_Y, x1, MAP_Y + MAP_H - 1, g >= 0 ? C_GAME_SHADE(g) : C_LINE);
	}
	fill(MAP_X, MAP_Y, MAP_X + MAP_W - 1, MAP_Y, C_LINE);
	fill(MAP_X, MAP_Y + MAP_H - 1, MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_LINE);
	fill(MAP_X, MAP_Y, MAP_X, MAP_Y + MAP_H - 1, C_LINE);
	fill(MAP_X + MAP_W - 1, MAP_Y, MAP_X + MAP_W - 1, MAP_Y + MAP_H - 1, C_LINE);
	/* bad blocks: a red bar inside the edge, with a tick under the map so one block can't hide */
	fill(MAP_X, MAP_Y + MAP_H, MAP_X + MAP_W - 1, MAP_Y + MAP_H + 3, C_BG);
	for (int b = 0; b < TOTAL_BLOCKS; b++)
		if (health_is_bad(((u32)(b + NOR_GAME_BASE_PAGE)) << 17)) {
			int x = MAP_X + b * MAP_W / TOTAL_BLOCKS;
			if (x < MAP_X + 1) x = MAP_X + 1;
			if (x > MAP_X + MAP_W - 3) x = MAP_X + MAP_W - 3;
			fill(x, MAP_Y + 1, x + 1, MAP_Y + MAP_H - 2, C_RED);
			fill(x, MAP_Y + MAP_H + 1, x + 1, MAP_Y + MAP_H + 3, C_RED);
		}
	/* where it is: a line that moves along the game being checked (or the block being repaired) */
	{
		int at = -1;
		if (phase == 1) {
			int c = chk_current();
			if (c < ng) { int k = chk_block(); if (k >= gbl[c]) k = gbl[c] - 1; at = gst[c] + k; }
		} else if (phase == 3) {
			int n, k;
			if (rep_where(&n, &k)) for (int i = 0; i < ng; i++) if (gnor[i] == n) at = gst[i] + k;
		}
		if (at >= 0) {   /* always shown; it pulses between two colors */
			int sx = MAP_X + at * MAP_W / TOTAL_BLOCKS;
			if (sx < MAP_X + 1) sx = MAP_X + 1;
			if (sx > MAP_X + MAP_W - 3) sx = MAP_X + MAP_W - 3;
			fill(sx, MAP_Y + 1, sx + 1, MAP_Y + MAP_H - 2, ((t / 8) & 1) ? C_INK : C_SCAN);
		}
	}

	/* the games and how they checked */
	if (phase == 0 && !confirm) {
		t_text(MAP_X, 72, "Check the games on the cart against", C_MUTED, 0);
		t_text(MAP_X, 82, "their ROMs on the SD card. It only reads.", C_MUTED, 0);
		t_text(MAP_X, 96, "Bad blocks are skipped when writing.", C_MUTED, 0);
		if (!ng) t_text(MAP_X, 110, "No games on the cart to check.", C_FAINT, 0);
	} else if (confirm == 1) {
		t_text(MAP_X, 72, "Forget the bad-block list?", C_CORAL, 1);
		t_text(MAP_X, 84, "Writing will use those blocks again.", C_MUTED, 0);
		t_text(MAP_X, 94, "Blocks that fail again are marked again.", C_MUTED, 0);
	} else if (confirm == 2) {
		int n = chk_repairable();
		ui_cat(ui_int(ui_cat(buf, "Repair "), n), n == 1 ? " block?" : " blocks?");
		t_text(MAP_X, 72, buf, C_CORAL, 1);
		t_text(MAP_X, 84, "Each is erased and written again where", C_MUTED, 0);
		t_text(MAP_X, 94, "it is, from the game's ROM on the SD.", C_MUTED, 0);
		t_text(MAP_X, 104, "It's rebuilt and compared first.", C_MUTED, 0);
	} else {
		int first = scroll;
		for (int r = 0; r < ROWS && first + r < ng; r++) {
			int i = first + r, y = 70 + r * 12, bad = 0;
			int st = chk_state(gnor[i], &bad);
			const char *s; int c;
			switch (st) {
			case CK_WAITING: s = "Waiting"; c = C_FAINT; break;
			case CK_CHECKING: s = "Checking"; c = C_CORAL; break;
			case CK_OK: s = "Good"; c = C_GREEN; break;
			case CK_BAD: s = 0; c = C_RED; break;
			case CK_NO_ROM: s = "No ROM on SD"; c = C_FAINT; break;
			case CK_OTHER_ROM: s = "Not the SD's ROM"; c = C_CORAL; break;
			default: s = "Stopped"; c = C_FAINT; break;
			}
			if (st == CK_SHAKY) { s = "Reads unsteadily"; c = C_CORAL; }
			if (!s) { ui_cat(ui_int(buf, bad), bad == 1 ? " bad block" : " bad blocks"); s = buf; }
			int rs = rep_state(gnor[i]);
			if (rs == 2) { s = "Repaired"; c = C_GREEN; }
			else if (rs == 3) { s = "Not repaired"; c = C_RED; }
			else if (rs == 1 && phase == 3) { s = "To repair"; c = C_CORAL; }
			int g = game_of(i);
			fill(MAP_X, y + 1, MAP_X + 7, y + 7, g >= 0 ? C_GAME_BAR(g) : C_FAINT);
			int sw = text_w(s, 0);
			t_fit(MAP_X + 13, y, name_of(i), C_INK, 0, MAP_W - 13 - sw - 6);
			t_right(MAP_X + MAP_W - 1, y, s, c, 0);
		}
	}

	/* progress */
	if (phase) {
		u32 tot = chk_total_bytes ? chk_total_bytes : 1, dn = chk_done_bytes > tot ? tot : chk_done_bytes;
		int pct = phase != 1 ? 100 : (int)((dn >> 10) * 100 / ((tot >> 10) + 1));
		if (phase == 3) pct = rep_done * 100 / (chk_repairable() ? chk_repairable() : 1);
		int bx0 = MAP_X, bx1 = MAP_X + MAP_W - 1, by0 = 120, by1 = 129;
		rbox(bx0, by0, bx1, by1, 3, C_INK);
		rbox(bx0 + 1, by0 + 1, bx1 - 1, by1 - 1, 2, C_BAR);
		int w = (bx1 - bx0 - 1) * pct / 100;
		if (w > 0) rbox(bx0 + 1, by0 + 1, bx0 + w, by1 - 1, 2, C_TEAL);
		ui_cat(ui_int(buf, pct), "%");
		if (phase != 4) t_right(bx1, 133, buf, C_TEAL, 0);
		int c = chk_current();
		if (phase == 1 && c < ng) { ui_cat(ui_int(ui_cat(ui_int(ui_cat(buf, "Game "), c + 1), " of "), ng), ""); t_text(bx0, 133, buf, C_MUTED, 0); }
		else if (phase == 2) t_text(bx0, 133, "Up / Down: the list", C_FAINT, 0);
		else if (phase == 3) { ui_cat(ui_int(ui_cat(ui_int(ui_cat(buf, "Block "), rep_done + 1), " of "), chk_repairable()), ""); t_text(bx0, 133, buf, C_MUTED, 0); }
		else if (phase == 4) {
			ui_cat(ui_int(ui_cat(ui_int(buf, rep_ok), " of "), chk_repairable()), " repaired");
			int w = text_w(buf, 0);
			t_right(bx1, 133, buf, rep_ok == chk_repairable() ? C_GREEN : C_CORAL, 0);
			if (rep_why) t_fit(bx0, 133, rep_why, C_CORAL, 0, MAP_W - w - 8);
		}
	}

	if (confirm == 1) ui4_buttons("Cancel", 0, "Forget");
	else if (confirm == 2) ui4_buttons("Cancel", 0, "Repair");
	else if (phase == 1) ui4_buttons("Stop", 0, 0);
	else if (phase == 3) ui4_buttons(0, 0, 0);
	else if (phase == 2) ui4_buttons("Back", 0, chk_repairable() ? "Repair" : 0);
	else if (phase == 4) ui4_buttons("Back", 0, 0);
	else ui4_buttons("Back", health_bad_n ? "Forget list" : 0, ng ? "Check" : 0);
	ui4_present(0);
}

void check_vblank(void) { ui4_vblank(); }

void check_update(u16 keys, u16 pressed) {
	(void)keys;
	t++;
	if (confirm) {
		if (pressed & K_A) {
			if (confirm == 1) health_forget();
			else { rep_begin(); phase = 3; scroll = 0; }
			confirm = 0;
		}
		else if (pressed & K_B) confirm = 0;
	} else if (phase == 3) {
		u32 f0 = vbl_frames;   /* repair for up to two frames, then show how far it got */
		int r;
		do r = rep_step(); while (!r && vbl_frames - f0 < 2);
		if (r) { phase = 4; diag_save(); }
	} else if (phase == 1) {
		if (pressed & K_B) { chk_cancel(); phase = 2; }
		else {
			u32 f0 = vbl_frames;   /* check for up to two frames, then show how far it got */
			int r;
			do r = chk_step(); while (!r && vbl_frames - f0 < 2);
			int c = chk_current();
			if (c >= scroll + ROWS) scroll = c - ROWS + 1;
			if (r) { phase = 2; scroll = 0; diag_save(); }
		}
	} else {
		if (pressed & K_B) { switch_tab(SCREEN_SETTINGS); return; }
		if (phase == 0 && (pressed & K_A) && ng) { chk_begin(); phase = 1; scroll = 0; }
		if (phase == 0 && (pressed & K_SELECT) && health_bad_n) confirm = 1;
		if (phase == 2 && (pressed & K_A) && chk_repairable()) confirm = 2;
		if (phase == 2 || phase == 4) {
			if ((pressed & K_DOWN) && scroll + ROWS < ng) scroll++;
			if ((pressed & K_UP) && scroll > 0) scroll--;
		}
	}
	if (!ui4_pending()) draw();
}
