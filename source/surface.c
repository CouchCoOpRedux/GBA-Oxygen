/*
 * Oxygen - Surface test (Settings > Surface test)
 *
 * For a new cart, or to see how a cart's flash is doing. Every empty 128 KB block of the
 * game area (not part of a game, not already known bad) is:
 *   1. erased (twice if it isn't blank after the first),
 *   2. written with a test pattern (a different pseudo-random one per piece, so about half
 *      the bits go to 0), 8 KB at a time, with the second pulse for words that don't take,
 *   3. read back at the cart's default speed and at the speed games read it.
 * When every block is written, they're all read once more (a cell that loses its charge in
 * those minutes shows). Each block gets a grade:
 *   clean · needed a second pulse · reads unsteadily · failed (marked bad, games skip it)
 * Costs one erase per block (a NOR flash is good for many thousands). The games, the game
 * list and the save note are never touched. It doesn't make the flash stronger; it finds
 * the weak places before a game lands on them.
 *
 * Results: the grid on the screen, SD:/OxygenUI/surface.txt (a map and the blocks that
 * weren't clean) and a summary in boot.txt.
 */
#include <gba_base.h>
#include "ui4.h"

int  nor_erase_block(u32 addr);
int  nor_program_ex(u32 addr, const u16 *buf, u32 bytes, int fix);
int  nor_read_game(u32 addr, u16 *dst, u32 bytes, int fast);
void health_mark(u32 addr, int by_check);
void *gamedb_scratch(void);
int  store_put_text(const char *path, const char *data, int n);

enum { SV_NONE, SV_CLEAN, SV_PULSE, SV_SHAKY, SV_FAILED, SV_GAME, SV_BAD, SV_NOW };
static u8 grade4[TOTAL_BLOCKS / 2] EWRAM_BSS;   /* 4 bits a block */
static int grade(int b) { return (grade4[b >> 1] >> ((b & 1) * 4)) & 15; }
static void set_grade(int b, int g) { grade4[b >> 1] = (grade4[b >> 1] & ~(15 << ((b & 1) * 4))) | (g << ((b & 1) * 4)); }
static void raise_grade(int b, int g) { if (grade(b) == SV_NONE || g > grade(b)) set_grade(b, g); }

#define BASE 0x800000
#define PIECE 0x2000
static int phase, confirm, t, dirty;   /* 0 intro, 1 writing, 2 reading again, 3 done */
static int blk, step, todo, done, stopped, counts[8];
static u32 t0;

/* the pattern for the 8 KB at addr, into buf */
static void pattern(u32 addr, u32 *w) {
	u32 x = addr ^ 0x9E3779B9;
	for (int i = 0; i < PIECE / 4; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; w[i] = x; }
}

static void classify(void) {
	todo = 0;
	for (int b = 0; b < TOTAL_BLOCKS; b++) {
		u32 a = BASE + ((u32)b << 17);
		if (nor_game_at(a) >= 0) set_grade(b, SV_GAME);
		else if (health_is_bad(a)) set_grade(b, SV_BAD);
		else { set_grade(b, SV_NONE); todo++; }
	}
}

void surface_enter(void) {
	ui4_enter();
	classify();
	phase = 0; confirm = 0; t = 0; dirty = 1; stopped = 0;
}

/* the next empty block from b (or TOTAL_BLOCKS) */
static int next_free(int b) {
	while (b < TOTAL_BLOCKS && grade(b) != SV_NONE) b++;
	return b;
}
static int next_tested(int b) {
	while (b < TOTAL_BLOCKS && !(grade(b) >= SV_CLEAN && grade(b) <= SV_SHAKY)) b++;
	return b;
}

/* compares the block's 4 KB at off with the pattern: 0 same, 1 differs */
static int same_piece(u32 a, int fast) {
	u32 *pat = (u32 *)gamedb_scratch(), *nb = pat + PIECE / 4;
	pattern(a & ~(PIECE - 1), pat);
	u32 at = a & (PIECE - 1);
	nor_read_game(a, (u16 *)nb, 0x1000, fast);
#ifdef SD_FAKE   /* the emulator has no flash: it reads the pattern back */
	for (int i = 0; i < 0x400; i++) nb[i] = pat[at / 4 + i];
#ifdef FAKE_SURF
	if ((a >> 17) % 37 == 5 && !fast) nb[3] ^= 1;   /* some shaky blocks */
#endif
#endif
	for (int i = 0; i < 0x400; i++) if (nb[i] != pat[at / 4 + i]) return 1;
	return 0;
}

/* reads the whole block back: 0 right, else the grade it earns */
static int read_block(int b, int again) {
	u32 a = BASE + ((u32)b << 17);
	for (u32 o = 0; o < 0x20000; o += 0x1000) {
		if (same_piece(a + o, 0)) {
			if (!same_piece(a + o, 0)) return SV_SHAKY;   /* right the second time */
			return again ? SV_FAILED : SV_SHAKY;       /* (wrong twice after minutes: it lost its charge) */
		}
		if (!again && same_piece(a + o, 1)) return SV_SHAKY;   /* wrong at game speed */
	}
	return 0;
}

static void fail(int b, const char *why) {
	set_grade(b, SV_FAILED);
	health_mark(BASE + ((u32)b << 17), 0);
	diag("surface: block failed:", why, b + 64, -1);
}

/* a piece of the work: the erase, an 8 KB piece, or the read-back. 1 = this phase is done */
static int work(void) {
	if (phase == 1) {
		if (step == 0) {
			blk = next_free(blk);
			if (blk >= TOTAL_BLOCKS || stopped) return 1;
			set_grade(blk, SV_NOW);
			u32 a = BASE + ((u32)blk << 17);
			int e = nor_erase_block(a);
			if (e == 4) e = nor_erase_block(a);
			if (e) { fail(blk, e == 4 ? "not blank after erasing" : "erase didn't finish"); blk++; done++; return 0; }
			set_grade(blk, SV_CLEAN);
			step = 1;
			return 0;
		}
		if (step <= 16) {
			u32 a = BASE + ((u32)blk << 17) + (u32)(step - 1) * PIECE;
			u32 *buf = (u32 *)gamedb_scratch();
			pattern(a, buf);
			int e = nor_program_ex(a, (const u16 *)buf, PIECE, 0);
			if (e == 1) {
				for (int k = 0; k < 3 && e == 1; k++) e = nor_program_ex(a, (const u16 *)buf, PIECE, 1);
				if (!e) raise_grade(blk, SV_PULSE);
			}
			if (e) { fail(blk, "a write didn't take"); step = 0; blk++; done++; return 0; }
			step++;
			return 0;
		}
		int g = read_block(blk, 0);
		if (g) raise_grade(blk, g);
		if (grade(blk) >= SV_SHAKY) diag("surface: block reads unsteadily", 0, blk + 64, -1);
		step = 0; blk++; done++;
		return 0;
	}
	if (phase == 2) {   /* every written block, read once more */
		blk = next_tested(blk);
		if (blk >= TOTAL_BLOCKS || stopped) return 1;
		int g = read_block(blk, 1);
		if (g == SV_FAILED) fail(blk, "lost what was written");
		else if (g) raise_grade(blk, g);
		blk++; done++;
		return 0;
	}
	return 1;
}

static void count(void) {
	for (int i = 0; i < 8; i++) counts[i] = 0;
	for (int b = 0; b < TOTAL_BLOCKS; b++) counts[grade(b)]++;
}

static void save_report(void) {
	char *t = (char *)gamedb_scratch(), *p = t;
	static const char mark[8] = { ' ', '.', '+', '~', 'X', 'G', 'B', '?' };
	count();
	p = ui_cat(p, "Oxygen surface test: the empty 128 KB blocks of the game area, erased, written, read back\r\n");
	p = ui_cat(p, ". clean  + needed a second pulse  ~ reads unsteadily  X failed (now marked bad)  G a game  B known bad\r\n");
	p = ui_cat(ui_int(ui_cat(p, "clean "), counts[SV_CLEAN]), ", second pulse ");
	p = ui_cat(ui_int(p, counts[SV_PULSE]), ", unsteady ");
	p = ui_cat(ui_int(p, counts[SV_SHAKY]), ", failed ");
	p = ui_cat(ui_int(p, counts[SV_FAILED]), stopped ? " (stopped early)\r\n" : "\r\n");
	for (int r = 0; r < TOTAL_BLOCKS / 64; r++) {   /* 64 blocks (8 MB) a line */
		int mb = 8 + r * 8;
		if (mb < 100) *p++ = ' ';
		p = ui_cat(ui_int(p, mb), " MB  ");
		for (int c = 0; c < 64; c++) *p++ = mark[grade(r * 64 + c) & 7];
		p = ui_cat(p, "\r\n");
	}
	int r = store_put_text(HOME "/surface.txt", t, p - t);
	diag("surface: report saved: 0 = ok", 0, r, -1);
	diag("surface: clean, second pulse, unsteady, failed", 0, counts[SV_CLEAN], counts[SV_PULSE]);
	diag("  ", 0, counts[SV_SHAKY], counts[SV_FAILED]);
	diag_save();
}

/* ---------------------------------------------------------------- the screen */
#define GX 20       /* the grid: 40 blocks (5 MB) a row, 24 rows */
#define GY 30
#define CW 4
#define CH 3
#define PX 5
#define PY 4

static int color_of(int g) {
	switch (g) {
	case SV_CLEAN: return C_GREEN;
	case SV_PULSE: return C_TEAL;
	case SV_SHAKY: return C_CORAL;
	case SV_FAILED: case SV_BAD: return C_RED;
	case SV_GAME: return C_MUTED;
	case SV_NOW: return (t / 8) & 1 ? C_INK : C_ACC;
	default: return C_LINE;
	}
}

static void draw(void) {
	char buf[48];
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title(phase == 1 ? "Surface test: writing" : phase == 2 ? "Surface test: reading again" : "Surface test");
	if (phase == 0) {
		ui_cat(ui_int(ui_cat(buf, "Empty: "), todo / 8), " MB");
		t_text(GX, 18, buf, C_MUTED, 0);
	} else {
		count();
		ui_cat(ui_int(ui_cat(ui_int(buf, done), " of "), phase == 2 ? counts[SV_CLEAN] + counts[SV_PULSE] + counts[SV_SHAKY] : todo), " blocks");
		t_text(GX, 18, buf, C_MUTED, 0);
		if (phase == 3) {
			ui_cat(ui_int(ui_cat(ui_int(buf, counts[SV_PULSE] + counts[SV_SHAKY]), " weak, "), counts[SV_FAILED]), " bad");
			t_right(GX + 40 * PX - 2, 18, buf, counts[SV_FAILED] ? C_RED : counts[SV_PULSE] + counts[SV_SHAKY] ? C_CORAL : C_GREEN, 0);
		}
		if (phase == 1 && done > 2) {   /* time left */
			u32 per = (vbl_frames - t0) / done, left = per * (todo - done) / 60;
			ui_cat(ui_int(ui_cat(buf, "About "), (int)(left / 60) + 1), " min left");
			t_right(GX + 40 * PX - 2, 18, buf, C_MUTED, 0);
		}
	}
	for (int b = 0; b < TOTAL_BLOCKS; b++) {
		int x = GX + (b % 40) * PX, y = GY + (b / 40) * PY;
		fill(x, y, x + CW - 1, y + CH - 1, color_of(grade(b)));
	}
	/* 64 MB: where the second chip starts */
	{ int b = (0x4000000 - BASE) >> 17, y = GY + (b / 40) * PY - 1; fill(GX - 4, y, GX - 2, y, C_ACC); t_right(GX - 5, y - 4, "64", C_FAINT, 0); }
	if (phase == 0) ink_ofs = 0x80;   /* the dialog stays bright; the grid behind it is dimmed */
	if (phase == 0 && !confirm) {
		int x0 = 26, y0 = 44, x1 = 213, y1 = 118;
		ring_box(x0, y0, x1, y1, C_ACC);
		ui4_window(x0, y0, x1, y1);
		t_text(x0 + 6, y0 + 5, "Test the empty flash?", C_ACC, 1);
		t_text(x0 + 6, y0 + 17, "Each empty block is erased once,", C_INK, 0);
		t_text(x0 + 6, y0 + 27, "written and read back.", C_INK, 0);
		t_text(x0 + 6, y0 + 37, "Your games aren't touched.", C_INK, 0);
		t_text(x0 + 6, y0 + 47, "Best for a new cart.", C_MUTED, 0);
		ui_cat(ui_int(ui_cat(buf, "About "), todo * 13 / 10 / 60 + 1), " minutes");
		t_text(x0 + 6, y0 + 59, buf, C_TEAL, 0);
	} else if (confirm) {
		int x0 = 26, y0 = 56, x1 = 213, y1 = 104;
		ring_box(x0, y0, x1, y1, C_CORAL);
		ui4_window(x0, y0, x1, y1);
		t_text(x0 + 6, y0 + 5, "Start it?", C_CORAL, 1);
		t_text(x0 + 6, y0 + 17, "Keep the power on. B stops it", C_INK, 0);
		t_text(x0 + 6, y0 + 27, "after the block it's on.", C_INK, 0);
	} else {   /* the key */
		static const int g[5] = { SV_CLEAN, SV_PULSE, SV_SHAKY, SV_FAILED, SV_GAME };
		static const char *const n[5] = { "Clean", "Pulse", "Shaky", "Bad", "Game" };
		int x = GX;
		for (int i = 0; i < 5; i++) {
			fill(x, 131, x + CW - 1, 131 + CH - 1, color_of(g[i]));
			x = t_text(x + 6, 128, n[i], C_MUTED, 0) + 8;
		}
		if (phase == 3) t_text(GX, 140, stopped ? "Stopped. The report: OxygenUI/surface.txt" : "Done. The report: OxygenUI/surface.txt", C_MUTED, 0);
	}
	if (phase == 0) ui4_buttons(confirm ? "Cancel" : "Back", 0, todo ? "Start" : 0);
	else if (phase == 3) ui4_buttons("Back", 0, 0);
	else ui4_buttons(stopped ? 0 : "Stop", 0, 0);
	ui4_present(phase == 0);
	dirty = 0;
}

void surface_vblank(void) { ui4_vblank(); }

void surface_update(u16 keys, u16 pressed) {
	(void)keys;
	t++;
	if (phase == 0) {
		if (pressed & K_B) { if (confirm) { confirm = 0; dirty = 1; } else { switch_tab(SCREEN_SETTINGS); return; } }
		else if ((pressed & K_A) && todo) {
			if (!confirm) { confirm = 1; dirty = 1; }
			else {
				confirm = 0; phase = 1; blk = 0; step = 0; done = 0; stopped = 0; t0 = vbl_frames;
				diag("surface: started, empty blocks", 0, todo, -1);
				diag_save();
			}
		}
	} else if (phase == 1 || phase == 2) {
		if (pressed & K_B) { stopped = 1; diag("surface: stopped", 0, done, -1); }
		u32 f0 = vbl_frames;
		int r;
		do r = work(); while (!r && vbl_frames - f0 < 2 && step != 1);
		if (r) {
			if (phase == 1 && !stopped) { phase = 2; blk = 0; done = 0; }
			else { phase = 3; save_report(); }
		}
		dirty = 1;
	} else {
		if (pressed & K_B) { switch_tab(SCREEN_SETTINGS); return; }
	}
	if ((dirty || (t & 7) == 0) && !ui4_pending()) draw();
}
