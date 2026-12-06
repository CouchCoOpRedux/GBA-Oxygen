/*
 * Oxygen - getting the Library's games ready
 *
 * Before the Library shows, each game gets, once:
 *   - its game code, read from its ROM header (4 bytes at 0xAC), which picks its cart
 *     color (Pokemon Ruby is red, and so on) and is saved in library.txt;
 *   - its half-size label for the side carts, made from the full one
 *     (gamedb.iwram.c) and saved in SD:/OxygenUI/cache.
 * Games already done are only checked. If it takes more than a moment, a progress
 * screen fades in, and fades out again before the Library fades in.
 */
#include "ui4.h"
#include "fatfs/ff.h"
#include <gba_systemcalls.h>

extern volatile u32 vbl_frames;
static int level;    /* BLDY: 16 black, 0 full brightness */
static int screen_up;   /* the progress screen is showing */

static void fade_to(int to) {
	BLDCNT = 0x3F | (3 << 6);
	while (level != to) {
		if (level < to) { level += 2; if (level > to) level = to; }
		else { level -= 2; if (level < to) level = to; }
		VBlankIntrWait();
		BLDY = level;
	}
}

static void show(int done, int total, int g) {
	char b[40];
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title("Oxygen");
	t_center(44, "Preparing your Library", C_INK, 1);
	t_center(58, "New games, once each", C_MUTED, 0);
	int x0 = 30, x1 = 209, y0 = 78, y1 = 87;
	rbox(x0, y0, x1, y1, 3, C_INK);
	rbox(x0 + 1, y0 + 1, x1 - 1, y1 - 1, 2, C_BAR);
	int w = total ? (x1 - x0 - 1) * done / total : 0;
	if (w > 0) rbox(x0 + 1, y0 + 1, x0 + w, y1 - 1, 2, C_ACC);
	ui_cat(ui_int(ui_cat(ui_int(b, done), " of "), total), "");
	t_center(94, b, C_MUTED, 0);
	if (g >= 0) t_fit(30, 110, games[g].title, C_MUTED, 0, 180);
#ifdef READ_COUNT
	{ extern u32 fake_cmds; char c[40]; char *p = ui_cat(c, "reads "); p = ui_int(p, fake_cmds); p = ui_cat(p, " frames "); ui_int(p, vbl_frames); t_center(124, c, C_MUTED, 0); }
#endif
	ui4_present(0);
	VBlankIntrWait(); ui4_vblank();
}

static FIL rom EWRAM_BSS;
static int read_code(int g) {   /* 1 = read now */
	const char *p = game_path(g);
	if (!p || game_id_known(g)) return 0;
	u8 h[0x11];   /* 0xAC..0xBC: code ... version */
	for (int i = 0; i < 4; i++) h[i] = '_';
	h[0x10] = 0xFF;
	UINT n = 0;
	if (f_open(&rom, p, FA_READ) == FR_OK) {
		if (f_lseek(&rom, 0xAC) == FR_OK) f_read(&rom, h, 0x11, &n);
		f_close(&rom);
	}
	char c[4];
	for (int i = 0; i < 4; i++) c[i] = (h[i] <= ' ' || h[i] >= 127) ? '_' : h[i];
	game_set_code(g, c);
	game_set_ver(g, n == 0x11 ? h[0x10] : 0xFF);
	return 1;
}

/* a frame of the progress screen; the first one fades in, once things have taken a moment */
static void step(u32 t0, int done, int total, int g) {
	if (!screen_up) {
		if (vbl_frames - t0 < 12) return;
		ui4_enter(); theme_load_mode4();
		BLDCNT = 0x3F | (3 << 6); BLDY = 16; level = 16;
		show(done, total, g);
		screen_up = 1;
		fade_to(0);
		return;
	}
	show(done, total, g);
}

void lib_prepare(void) {
	if (safe_mode) return;
	cache_index_load();
	extern int store_codes_new;
	int total = 0, codes = 0;
	for (int i = 0; i < lib_n; i++) {
		int g = lib_list[i];
		if (game_path(g) && !game_id_known(g)) total++;
		if (!game_prepared(g)) total++;
	}
	if (total) diag("prepare: games needing work, library size", 0, total, lib_n);
	u32 t0 = vbl_frames;
	int done = 0;
	screen_up = 0;
	for (int i = 0; i < lib_n; i++) {
		int g = lib_list[i];
		if (!game_path(g) || game_id_known(g)) continue;
		step(t0, done, total, g);
		codes += read_code(g);
		done++;
	}
	for (int i = 0; i < lib_n; i++) {
		int g = lib_list[i];
		if (game_prepared(g)) continue;
		step(t0, done, total, g);
		game_prepare(g);
		done++;
	}
	if (screen_up) show(total, total, -1);
	cache_index_save();
	if (codes || store_codes_new) {   /* the codes, so they're read only once */
		store_codes_new = 0;
		store_save_library();
		diag("library.txt saved", 0, -1, -1);
		diag_save();
	}
#ifdef IDX_TEST
	{ extern int cache_index_selftest(void); diag("IDX_TEST: the index vouches for", 0, cache_index_selftest(), -1); }
#endif
	if (screen_up) fade_to(16);   /* fade back out: the Library then fades in, as switch_tab left it */
	BLDCNT = 0x3F | (3 << 6); BLDY = 16;
}
