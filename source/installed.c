/*
 * Oxygen - Installed tab
 *
 * The games that are written to the cart's flash right now, with details for
 * the selected one and a map of the 120 MB of flash at the bottom.
 *
 * The screen is a mode 4 bitmap (240x160, 8 bits per pixel, two pages). Each
 * change is drawn into a buffer in EWRAM, copied to the hidden page and shown
 * at the next VBlank, so nothing ever tears. The cart picture in the details
 * panel is a sprite, so it can float like the carts on the Library tab.
 *
 * Palette: the screen is drawn with colors 0..127 and dialogs with 128..255.
 * Normally only the lower half is used; while a dialog is open the halves are
 * swapped in the palette, so everything behind the dialog dims for free.
 *
 * Controls: Up / Down pick a game, A plays it, Select opens its options,
 *           B or R go back to the Library.
 *
 * The list is the official kernel's game table, read from flash at power-on.
 * Alpha 1 changes nothing: starting games and the Select actions show a note.
 */
#include <gba_base.h>
#include "common.h"
#include "draw.h"
void ui4_scrollbar(int x, int y, int h, int total, int visible, int first);

/* ---------------------------------------------------------------- data */

enum { SAVE_NONE, SAVE_SRAM, SAVE_EEPROM, SAVE_EEPROM8K, SAVE_FLASH, SAVE_FLASH128 };
/* the details panel has room for the type only; the size is set in the Library's Save type */
static const char *const save_name[] = { "None", "SRAM", "EEPROM", "EEPROM", "Flash", "Flash" };

typedef struct {
	int game;          /* index into games[] */
	int start, blocks; /* where it sits in flash, in 128 KB blocks */
	u8 save;           /* save type, as the kernel's save table reports it */
	u8 reset, cheat;   /* patched in when the game was written */
	const char *played;
} Inst;

static Inst inst[MAX_INST] EWRAM_BSS;
static int inst_n;
static u16 thumb_pal[255] EWRAM_BSS;

/* the official kernel's save codes (ezkernelnew.c) */
static u8 save_of(u8 code) {
	switch (code) {
	case 0x11: case 0x10: return SAVE_SRAM;   /* 0x10: not in the kernel's list, 64 KB like SRAM */
	case 0x21: return SAVE_EEPROM;
	case 0x22: case 0x23: return SAVE_EEPROM8K;
	case 0x32: return SAVE_FLASH;
	case 0x31: return SAVE_FLASH128;
	}
	return SAVE_NONE;
}

/* the cart's table -> the list, in flash order */
void inst_load(void) {
	inst_n = 0;
	for (int i = 0; i < nor_count && inst_n < MAX_INST; i++) {
		int g = -1;
		for (int k = 0; k < game_n; k++) if (game_nor(k) == i) { g = k; break; }
		if (g < 0) continue;
		const NorGame *e = &nor_table[i];
		Inst *in = &inst[inst_n++];
		in->game = g;
		in->start = e->rompage - NOR_GAME_BASE_PAGE;
		in->blocks = (e->filesize + 0x1FFFF) >> 17;
		in->save = save_of(e->savemode);
		if ((e->reserved2 & 0xFF00) == 0x4100) {   /* written by the Oxygen: its note of which add-ons */
			in->reset = e->have_patch && (e->reserved2 & 1);
			in->cheat = e->have_patch && (e->reserved2 & 2) != 0;
		} else {
			in->reset = e->have_patch && nor_settings[1] == 1;   /* the kernel's Reset and Cheat settings */
			in->cheat = e->have_patch && nor_settings[4] == 1;   /* apply to games written with add-ons */
		}
		in->played = "-";
	}
	for (int i = 1; i < inst_n; i++)   /* by place in flash */
		for (int j = i; j > 0 && inst[j - 1].start > inst[j].start; j--) { Inst t = inst[j]; inst[j] = inst[j - 1]; inst[j - 1] = t; }
}

/* ---------------------------------------------------------------- layout */
#define LIST_X0   4
#define LIST_X1   150
#define LIST_Y    28
#define ROW_H     14
#define ROW_PITCH 16
#define ROWS      6
#define TEXT_X    16
#define TEXT_X1   148
#define THUMB_X   163
#define THUMB_Y   21
#define VAL_X     231          /* right edge of the detail values */
#define BAR_X     4
#define BAR_Y     134
#define BAR_W     232
#define BAR_H     10

/* ---------------------------------------------------------------- state */
static int sel, top;
/* What needs redrawing. Only the changed parts are restored from the
   background and redrawn, and only the changed rows are copied to VRAM. */
enum { D_FULL = 1, D_LIST = 2, D_ROW = 4, D_DETAILS = 8, D_STORAGE = 16, D_BAR = 32, D_DIALOG = 64, D_CLOCK = 128 };
static int dirty;
static int py0 = 160, py1 = -1;   /* rows changed in the page on screen: the hidden page lacks them */
static int cy0 = 160, cy1 = -1;   /* rows changed while drawing this frame */
static int drawn_ov, drawn_kind;  /* dialog that is on screen */
static u32 drawn_serial;          /* clock shown */
static int page;             /* page being shown */
static int flip;             /* a new page is ready */
static int shown_dim, frame_dim;   /* palette: dialog open on screen / in the frame being drawn */
static int win_on, win_x0, win_y0, win_x1, win_y1;
static int thumb_game = -1, want_thumb = -1;
static u16 oam_thumb[4];
static int marquee, marquee_timer, marquee_phase;
static int hold, hold_timer;

enum { OV_NONE, OV_MENU, OV_TWEAK, OV_CONFIRM, OV_PROGRESS };
static int overlay, menu_sel;
enum { M_PLAY, M_FULLBOOT, M_BACKUP, M_LOAD, M_TWEAK, M_DELETE, M_COUNT };
static const char *const menu_text[M_COUNT] = {
	"Play", "Play (full boot)", "Back up save to SD", "Load save from SD", "Reset & cheats", "Delete from cart"
};
enum { CF_DELETE, CF_LOAD };
static int confirm_kind;
static int tweak_sel, tweak_reset, tweak_cheat;
static int progress;
static char toast[48];
static int toast_timer;

/* ---------------------------------------------------------------- drawing */
#define px pset

static inline int glyph(char ch) {
	int i = (u8)ch - 32;
	return (i < 0 || i > 95) ? 0 : i;
}

/* box with a 1 px ring, like the mockup's dialogs */
static void ring_box(int x0, int y0, int x1, int y1, int ring) {
	rbox(x0, y0, x1, y1, 4, ring);
	rbox(x0 + 1, y0 + 1, x1 - 1, y1 - 1, 3, C_BAR);
}

static int text(int x, int y, const char *s, int c, int bold) {
	return text_clip(x, y, s, c, bold, 0, 239);
}

static void text_right(int x1, int y, const char *s, int c, int bold) {
	text(x1 - text_w(s, bold) + 1, y, s, c, bold);
}

/* text that must fit in max_w: cut and finished with "..." when it does not */
static void text_fit(int x, int y, const char *s, int c, int bold, int max_w) {
	if (text_w(s, bold) <= max_w) { text(x, y, s, c, bold); return; }
	const u8 *adv = bold ? font_bold_adv : font_adv;
	int room = max_w - text_w("...", bold), w = 0, n = 0;
	while (s[n] && w + adv[glyph(s[n])] <= room) w += adv[glyph(s[n++])];
	char buf[64];
	for (int i = 0; i < n && i < 60; i++) buf[i] = s[i];
	buf[n < 60 ? n : 60] = 0;
	text(text(x, y, buf, c, bold), y, "...", c, bold);
}

static char *fmt_int(char *p, int v) {
	char t[12]; int n = 0;
	if (v == 0) t[n++] = '0';
	while (v > 0) { t[n++] = '0' + v % 10; v /= 10; }
	while (n) *p++ = t[--n];
	*p = 0;
	return p;
}

static char *cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }

/* grey button chip + label, as on the bottom bar */
static int button(int x, int y, const char *key, const char *label) {
	int kw = text_w(key, 1) + 4;
	rbox(x, y, x + kw - 1, y + 9, 3, C_GREYB);
	text(x + 2, y, key, C_NAVY, 1);
	return text(x + kw + 3, y, label, C_INK, 0);
}
static int button_w(const char *key, const char *label) {
	return text_w(key, 1) + 4 + 3 + text_w(label, 0);
}

/* ---------------------------------------------------------------- screen parts */
static void draw_row(int i);
static void draw_clock(void) {
	char buf[8];
	clock_date(buf); text(3, 2, buf, C_MUTED, 0);
	clock_time(buf); text_right(237, 2, buf, C_MUTED, 0);
	drawn_serial = clock_serial;
}

static void draw_list(void) {
	char buf[24];
	char *p = cat(buf, "On cart \x7f ");
	fmt_int(p, inst_n);
	text(6, 17, buf, C_MUTED, 0);
	for (int i = top; i < inst_n && i < top + ROWS; i++) draw_row(i);
	/* scroll bar in the gap before the details panel */
	ui4_scrollbar(152, LIST_Y, ROWS * ROW_PITCH - 2, inst_n, ROWS, top);
}

static void draw_row(int i) {
	{
		int y = LIST_Y + (i - top) * ROW_PITCH, is_sel = i == sel;
		int g = inst[i].game;
		int row_bg = is_sel ? C_ACC : -1;
		if (is_sel) rbox(LIST_X0, y, LIST_X1, y + ROW_H - 1, 3, C_ACC);
		/* little cart-colored chip, as in the storage bar */
		fill(6, y + 4, 13, y + 10, C_GAME_BAR(g));
		fill(6, y + 9, 13, y + 10, C_GAME_SHADE(g));
		if (row_bg >= 0) { px(6, y + 4, row_bg); px(13, y + 4, row_bg); }
		else { px(6, y + 4, inst_bg[(y + 4) * 240 + 6]); px(13, y + 4, inst_bg[(y + 4) * 240 + 13]); }
		const char *t = games[g].title;
		int ink = is_sel ? C_NAVY : C_INK;
		if (is_sel && text_w(t, 0) > TEXT_X1 - TEXT_X + 1)
			text_clip(TEXT_X - marquee, y + 2, t, ink, 0, TEXT_X, TEXT_X1);
		else
			text_fit(TEXT_X, y + 2, t, ink, 0, TEXT_X1 - TEXT_X + 1);
	}
}

static void draw_details(void) {
	if (inst_n == 0) {   /* no labels, no Options / Play */
		fill(PANEL_X0 + 2, 60, PANEL_X1 - 2, 118, C_BAR);
		const char *t = "Cart is empty";
		text((PANEL_X0 + PANEL_X1 - text_w(t, 0)) / 2 + 1, 76, t, C_MUTED, 0);
		fill(60, 148, 239, 159, C_BAR);
		return;
	}
	const Inst *in = &inst[sel];
	char buf[16];
	if (in->blocks < 8) cat(fmt_int(buf, in->blocks * 128), " KB");
	else cat(fmt_int(buf, in->blocks / 8), " MB");
	text_right(VAL_X, 63, buf, C_INK, 0);
	text_right(VAL_X, 72, save_name[in->save], C_INK, 0);
	text_right(VAL_X, 81, in->reset ? "Yes" : "No", C_INK, 0);
	text_right(VAL_X, 90, in->cheat ? "Yes" : "No", C_INK, 0);
	{   /* the ROM header's game code and version, as the menu knows them */
		char c[16], *p = c;
		int g = in->game;
		if (!game_code_known(g)) p = cat(p, "-");
		else {
			for (int i = 0; i < 4; i++) *p++ = game_code(g)[i];
			*p = 0;
			if (game_ver(g) != 0xFF) p = fmt_int(cat(p, " v"), game_ver(g));
		}
		text_right(VAL_X, 108, c, C_INK, 0);
	}
}

static void draw_storage(void) {
	int used = 0;
	for (int i = 0; i < inst_n; i++) used += inst[i].blocks;
	char buf[16];
	fmt_int(buf, (TOTAL_BLOCKS - used) / 8);
	int w = text_w(buf, 0) + text_w(" MB free", 0);
	text(text(236 - w, 121, buf, C_TEAL, 0), 121, " MB free", C_INK, 0);

	/* empty track: dark with faint diagonal hatching and a 1 px edge */
	rbox(BAR_X, BAR_Y, BAR_X + BAR_W - 1, BAR_Y + BAR_H - 1, 2, C_LINE);
	hatch(BAR_X, BAR_Y + 1, BAR_X + BAR_W - 1, BAR_Y + BAR_H - 2, C_BAR, C_HATCH);
	fill(BAR_X, BAR_Y + 1, BAR_X, BAR_Y + BAR_H - 2, C_LINE);
	fill(BAR_X + BAR_W - 1, BAR_Y + 1, BAR_X + BAR_W - 1, BAR_Y + BAR_H - 2, C_LINE);
	/* one block of color per game, in the order they sit in flash */
	for (int i = 0; i < inst_n; i++) {
		int g = inst[i].game;
		int x0 = BAR_X + inst[i].start * BAR_W / TOTAL_BLOCKS;
		int x1 = BAR_X + (inst[i].start + inst[i].blocks) * BAR_W / TOTAL_BLOCKS - 1;
		fill(x0, BAR_Y, x1, BAR_Y + BAR_H - 1, C_GAME_BAR(g));
		fill(x1, BAR_Y, x1, BAR_Y + BAR_H - 1, C_GAME_SHADE(g));
		if (i == sel) {
			fill(x0, BAR_Y, x1, BAR_Y, C_INK); fill(x0, BAR_Y + BAR_H - 1, x1, BAR_Y + BAR_H - 1, C_INK);
			fill(x0, BAR_Y, x0, BAR_Y + BAR_H - 1, C_INK); fill(x1, BAR_Y, x1, BAR_Y + BAR_H - 1, C_INK);
		}
		/* keep the track's rounded ends */
		if (x0 == BAR_X) { px(x0, BAR_Y, C_BG); px(x0, BAR_Y + BAR_H - 1, C_BG); }
		if (x1 == BAR_X + BAR_W - 1) { px(x1, BAR_Y, C_BG); px(x1, BAR_Y + BAR_H - 1, C_BG); }
	}	if (health_bad_n)   /* bad blocks of the flash (health.c) */
		for (int b = 0; b < TOTAL_BLOCKS; b++)
			if (health_is_bad((u32)(b + NOR_GAME_BASE_PAGE) << 17)) { int x = BAR_X + b * BAR_W / TOTAL_BLOCKS; if (x < BAR_X + 1) x = BAR_X + 1; if (x > BAR_X + BAR_W - 3) x = BAR_X + BAR_W - 3; fill(x, BAR_Y, x + 1, BAR_Y + BAR_H - 1, C_RED); }
}

static void set_window(int x0, int y0, int x1, int y1) {
	win_on = 1; win_x0 = x0; win_y0 = y0; win_x1 = x1; win_y1 = y1;
}

/* rows that can't be picked for this game */
static int menu_off(int i) {
	if ((i == M_BACKUP || i == M_LOAD) && inst[sel].save == SAVE_NONE) return 1;
	if (i == M_TWEAK) return 1;   /* changing add-ons means writing the game again: later */
	return 0;
}

static void draw_menu(void) {
	const Inst *in = &inst[sel];
	int x0 = 56, y0 = 28, x1 = 183, y1 = y0 + 4 + 12 + M_COUNT * 14 + 1;
	ring_box(x0, y0, x1, y1, C_ACC);
	set_window(x0, y0, x1, y1);
	text_fit(x0 + 5, y0 + 3, games[in->game].title, C_MUTED, 0, x1 - x0 - 9);
	for (int i = 0; i < M_COUNT; i++) {
		int y = y0 + 16 + i * 14;
		int off = menu_off(i);
		int danger = i == M_DELETE && !off;
		int ink = off ? C_LINE : danger ? C_CORAL : C_INK;
		if (i == menu_sel) {
			rbox(x0 + 4, y, x1 - 4, y + 11, 2, danger ? C_CORAL : C_ACC);
			ink = C_NAVY;
		}
		text(x0 + 8, y + 1, menu_text[i], ink, 0);
	}
}

static void draw_tweak(void) {
	int x0 = 36, y0 = 24, x1 = 203, y1 = 119;
	ring_box(x0, y0, x1, y1, C_ACC);
	set_window(x0, y0, x1, y1);
	text(x0 + 6, y0 + 4, "Reset & cheats", C_INK, 1);
	text_fit(x0 + 6, y0 + 14, games[inst[sel].game].title, C_MUTED, 0, x1 - x0 - 11);
	const char *lab[3] = { "Soft reset", "Cheats", "Apply" };
	const char *val[3] = { tweak_reset ? "Yes" : "No", tweak_cheat ? "Yes" : "No", "" };
	for (int i = 0; i < 3; i++) {
		int y = y0 + 28 + i * 14, ink = C_INK;
		if (i == tweak_sel) { rbox(x0 + 4, y, x1 - 4, y + 11, 2, C_ACC); ink = C_NAVY; }
		text(x0 + 8, y + 1, lab[i], ink, 0);
		if (val[i][0]) text_right(x1 - 8, y + 1, val[i], ink, 0);
	}
	text(x0 + 6, y0 + 74, "Applying rewrites the game", C_MUTED, 0);
	text(x0 + 6, y0 + 83, "in flash. Saves are kept.", C_MUTED, 0);
}

static void draw_confirm(void) {
	const Inst *in = &inst[sel];
	int x0 = 18, y0 = 36, x1 = 221, y1 = 109;
	int del = confirm_kind == CF_DELETE;
	ring_box(x0, y0, x1, y1, del ? C_CORAL : C_ACC);
	set_window(x0, y0, x1, y1);
	text(x0 + 7, y0 + 5, del ? "Delete from cart?" : "Load save from SD?", del ? C_CORAL : C_ACC, 1);
	text_fit(x0 + 7, y0 + 17, games[in->game].title, C_INK, 0, x1 - x0 - 13);
	if (del) {
		char buf[32];
		if (in->blocks < 8) cat(fmt_int(cat(buf, "Frees "), in->blocks * 128), " KB of flash.");
		else cat(fmt_int(cat(buf, "Frees "), in->blocks / 8), " MB of flash.");
		text(x0 + 7, y0 + 29, buf, C_INK, 0);
		text(x0 + 7, y0 + 39, "Its save on the SD card is kept.", C_MUTED, 0);
	} else {
		text(x0 + 7, y0 + 29, "Replaces the save on the cart", C_INK, 0);
		text(x0 + 7, y0 + 39, "with the copy on the SD card.", C_MUTED, 0);
	}
	button(x0 + 7, y1 - 15, "B", "Cancel");
	const char *a = del ? "Delete" : "Load";
	button(x1 - 6 - button_w("A", a), y1 - 15, "A", a);
}

static void draw_progress(void) {
	int x0 = 30, y0 = 50, x1 = 209, y1 = 101;
	ring_box(x0, y0, x1, y1, C_ACC);
	set_window(x0, y0, x1, y1);
	text(x0 + 6, y0 + 4, "Rewriting", C_INK, 1);
	text_fit(x0 + 6, y0 + 14, games[inst[sel].game].title, C_MUTED, 0, x1 - x0 - 11);
	int bx0 = x0 + 6, bx1 = x1 - 6, by = y0 + 28;
	rbox(bx0, by, bx1, by + 7, 2, C_LINE);
	int w = (bx1 - bx0 - 1) * progress / 100;
	if (w > 0) rbox(bx0 + 1, by + 1, bx0 + w, by + 6, 1, C_ACC);
	char buf[8];
	cat(fmt_int(buf, progress), "%");
	text_right(x1 - 6, y0 + 38, buf, C_INK, 0);
	text(x0 + 6, y0 + 38, "Don't turn off", C_MUTED, 0);
}

static void draw_toast(void) {
	/* messages take over the button bar for a moment, so they never cover anything */
	fill(0, 147, 239, 159, C_BAR);
	int w = text_w(toast, 0) + 8, x0 = (240 - w) / 2;
	fill(x0 - 2, 151, x0 + 1, 154, C_ACC);
	text(x0 + 6, 147, toast, C_INK, 0);
}

static void mark(int y0, int y1) {
	if (y0 < cy0) cy0 = y0;
	if (y1 > cy1) cy1 = y1;
}

static u16 *page_addr(int p) { return (u16 *)(VRAM_ADDR + (p ? 0xA000 : 0)); }

/* put the background back under a region (widened to whole words) */
static void restore(int x0, int y0, int x1, int y1) {
	x0 &= ~3; x1 |= 3;
	for (int y = y0; y <= y1; y++)
		dma_copy32((u8 *)vpage + y * 240 + x0, &inst_bg[y * 240 + x0], x1 - x0 + 1);
	mark(y0, y1);
}

/* Draw into the hidden page. First it gets the rows the page on screen
   changed last time, so both pages hold the same picture again. */
static void begin_frame(void) {
	vpage = page_addr(!page);
	if (py1 >= py0)
		dma_copy32((u8 *)vpage + py0 * 240, (u8 *)page_addr(page) + py0 * 240, (py1 - py0 + 1) * 240);
	cy0 = 160; cy1 = -1;
}

/* shown at the next VBlank */
static void present(void) {
	py0 = cy0; py1 = cy1;
	flip = 1;
}

static void compose(void) {
	int d = dirty;
	if (overlay != drawn_ov || (overlay == OV_CONFIRM && confirm_kind != drawn_kind)) {
		if (drawn_ov != OV_NONE) d |= D_FULL;   /* the old dialog has to go */
		d |= D_DIALOG;
	}
	begin_frame();
	if (d & D_FULL) {
		dma_copy32(vpage, inst_bg, 240 * 160);
		mark(0, 159);
		draw_clock(); draw_list(); draw_details(); draw_storage();
		if (overlay == OV_NONE && toast_timer > 0) draw_toast();
	} else {
		if (d & D_LIST) { restore(0, 15, 155, 122); draw_list(); }
		else if ((d & D_ROW) && inst_n) {
			int y = LIST_Y + (sel - top) * ROW_PITCH;
			restore(LIST_X0, y, LIST_X1, y + ROW_H - 1);
			draw_row(sel);
		}
		if (d & D_CLOCK) { restore(0, 0, 31, 12); restore(208, 0, 239, 12); draw_clock(); }
		if (d & D_DETAILS) { restore(156, 62, 239, 119); draw_details(); }
		if (d & D_STORAGE) { restore(0, 121, 239, 144); draw_storage(); }
		if (d & D_BAR) {
			restore(0, 146, 239, 159);
			if (overlay == OV_NONE && toast_timer > 0) draw_toast();
		}
	}
	win_on = 0;
	frame_dim = overlay != OV_NONE;
	if (frame_dim) {
		ink_ofs = 0x80;
		if (overlay == OV_MENU) draw_menu();
		else if (overlay == OV_TWEAK) draw_tweak();
		else if (overlay == OV_CONFIRM) draw_confirm();
		else if (overlay == OV_PROGRESS) draw_progress();
		ink_ofs = 0;
		mark(win_y0, win_y1);
	}
	drawn_ov = overlay; drawn_kind = confirm_kind;
	want_thumb = inst_n ? inst[sel].game : -1;
	dirty = 0;
	present();
}

/* ---------------------------------------------------------------- the cart picture */
/* The picture changes together with the page it belongs to (at the flip). */
static void load_thumb(void) {
	if (want_thumb != thumb_game && want_thumb >= 0) {
		dma_copy32((void *)(OBJ_VRAM + 0x4000), games[want_thumb].thumb, 4096);
		game_thumb((void *)(OBJ_VRAM + 0x4000), want_thumb, thumb_pal);
	}
	thumb_game = want_thumb;
}

static void write_thumb_palette(void) {
	if (thumb_game < 0) return;
	const u16 *p = thumb_pal;
	for (int i = 0; i < 255; i++) {
		u16 c = p[i];
		if (frame_dim) {   /* same tint as the dimmed UI colors: 38% color + 62% of (10,12,30) */
			int r = ((c & 31) * 97 + 1 * 158) >> 8, g = (((c >> 5) & 31) * 97 + 2 * 158) >> 8,
			    b = (((c >> 10) & 31) * 97 + 4 * 158) >> 8;
			c = r | (g << 5) | (b << 10);
		}
		OBJPAL[1 + i] = c;
	}
}

static void build_thumb_oam(void) {
	if (thumb_game < 0) { oam_thumb[0] = 0x0200; oam_thumb[1] = 0; oam_thumb[2] = 0; return; }
	int y = THUMB_Y - up(thumb_game);
	oam_thumb[0] = (y & 0xFF) | (1 << 13);              /* 8bpp square */
	oam_thumb[1] = THUMB_X | (3 << 14);                 /* 64x64 */
	oam_thumb[2] = 512;                                 /* tiles from 0x06014000 */
}

/* ---------------------------------------------------------------- actions */
static void say(const char *a, const char *b) {
	int n = 0;
	while (*a && n < (int)sizeof toast - 1) toast[n++] = *a++;
	if (b) { if (n && n < (int)sizeof toast - 1) toast[n++] = ' '; while (*b && n < (int)sizeof toast - 1) toast[n++] = *b++; }
	toast[n] = 0;
	toast_timer = 110;
	dirty |= D_BAR;
}

static void reset_marquee(void) { marquee = 0; marquee_timer = 0; marquee_phase = 0; }

static void pick_row(int i) {
	if (i < 0 || i >= inst_n || i == sel) return;
	sel = i;
	if (sel < top) top = sel;
	if (sel >= top + ROWS) top = sel - ROWS + 1;
	reset_marquee();
	dirty |= D_LIST | D_DETAILS | D_STORAGE;
}

static void delete_selected(void) {
	int blocks = inst[sel].blocks;
	const char *err = nor_delete(game_nor(inst[sel].game));   /* any game (alpha 7): its place becomes a gap */
	if (err) { say(err, 0); toast_timer = 240; dirty |= D_FULL; return; }
	char buf[24];
	if (blocks < 8) cat(fmt_int(cat(buf, "Freed "), blocks * 128), " KB of flash");
	else cat(fmt_int(cat(buf, "Freed "), blocks / 8), " MB of flash");
	inst_load();
	if (sel >= inst_n) sel = inst_n - 1;
	if (sel < 0) sel = 0;
	if (top > 0 && top + ROWS > inst_n) top = inst_n > ROWS ? inst_n - ROWS : 0;
	reset_marquee();
	say(buf, 0);
	dirty |= D_FULL;
}

static void step_marquee(void) {
	if (inst_n == 0 || overlay != OV_NONE) return;
	int over = text_w(games[inst[sel].game].title, 0) - (TEXT_X1 - TEXT_X + 1);
	if (over <= 0) return;
	marquee_timer++;
	switch (marquee_phase) {
	case 0: if (marquee_timer > 90) { marquee_phase = 1; marquee_timer = 0; } break;
	case 1: if (marquee_timer >= 4) { marquee_timer = 0; if (++marquee >= over) marquee_phase = 2; dirty |= D_ROW; } break;
	case 2: if (marquee_timer > 90) { marquee_phase = 3; marquee_timer = 0; } break;
	case 3: if (marquee_timer >= 4) { marquee_timer = 0; if (--marquee <= 0) marquee_phase = 0; dirty |= D_ROW; } break;
	}
}

/* Up/Down with key repeat: first step at once, then every 5 frames after 18 */
static int repeat(u16 keys, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if ((keys & key) && hold == key && ++hold_timer >= 18 && (hold_timer - 18) % 5 == 0) return 1;
	return 0;
}

/* (the demo's planner, from before writing was real; unused)
   A game that is already on the cart is rewritten where it is. Returns the list
   position to insert at, or -1 when it doesn't fit. */
static const u8 override_save[SO_COUNT] = { 0, SAVE_SRAM, SAVE_EEPROM, SAVE_EEPROM8K, SAVE_FLASH, SAVE_FLASH128, SAVE_NONE };
int inst_plan(int game, int *start_out, int *gap_out, int *existing) {
	*existing = 0;
	for (int i = 0; i < inst_n; i++)
		if (inst[i].game == game) {
			*existing = 1; *start_out = inst[i].start; *gap_out = inst[i].blocks;
			return i;
		}
	if (inst_n >= MAX_INST) return -1;
	int need = games[game].blocks;
	int start = inst_n ? inst[inst_n - 1].start + inst[inst_n - 1].blocks : 0;
	*start_out = start; *gap_out = TOTAL_BLOCKS - start;
	return TOTAL_BLOCKS - start >= need ? inst_n : -1;
}

int inst_write(int game, int reset, int cheats) {
	int start, gap, existing;
	int at = inst_plan(game, &start, &gap, &existing);
	if (at < 0) return -1;
	int save = save_override[game] ? override_save[save_override[game]] : SAVE_SRAM;
	if (existing) {
		inst[at].reset = reset; inst[at].cheat = cheats; inst[at].played = "Never"; inst[at].save = save;
		return at;
	}
	for (int i = inst_n; i > at; i--) inst[i] = inst[i - 1];
	inst[at].game = game; inst[at].start = start; inst[at].blocks = games[game].blocks;
	inst[at].save = save; inst[at].reset = reset; inst[at].cheat = cheats;
	inst[at].played = "Never";
	inst_n++;
	installed_flag[game] = 1;
	if (sel >= at && inst_n > 1) sel++;
	if (sel >= inst_n) sel = inst_n - 1;
	return at;
}

int inst_count(void) { return inst_n; }
void inst_clear(void) {
	for (int i = 0; i < inst_n; i++) installed_flag[inst[i].game] = 0;
	inst_n = 0; sel = 0; top = 0;
}
void inst_get(int i, int *game, int *start, int *blocks) { *game = inst[i].game; *start = inst[i].start; *blocks = inst[i].blocks; }

/* ---------------------------------------------------------------- tab entry points */
/* a message for when the tab opens again (a game that couldn't start) */
static const char *pending_msg;
void inst_message(const char *m) { pending_msg = m; }

void inst_enter(void) {
	inst_load();
	if (sel >= inst_n) sel = inst_n ? inst_n - 1 : 0;
	theme_build();
	theme_load_mode4();
	shown_dim = 0;
	OBJPAL[0] = 0;
	thumb_game = -1; frame_dim = 0;
	overlay = OV_NONE; toast_timer = 0; reset_marquee();
	if (pending_msg) { say(pending_msg, 0); toast_timer = 240; pending_msg = 0; }
	drawn_ov = OV_NONE; dirty = D_FULL;
	page = 0;
	py0 = 160; py1 = -1;
	compose();           /* draws everything into page 1 */
	dma_copy32(page_addr(0), page_addr(1), 240 * 160);
	flip = 0; py0 = 160; py1 = -1;
	load_thumb();
	write_thumb_palette();
	build_thumb_oam();
	volatile u16 *oam = (volatile u16 *)OAM_ADDR;
	for (int i = 0; i < 128; i++) { oam[i * 4] = 0x0200; oam[i * 4 + 1] = 0; oam[i * 4 + 2] = 0; }
	for (int i = 0; i < 3; i++) oam[i] = oam_thumb[i];
	DISPCNT = 4 | DCNT_BG2 | DCNT_OBJ | DCNT_OBJ_1D;
}

void inst_vblank(void) {
	volatile u16 *oam = (volatile u16 *)OAM_ADDR;
	for (int i = 0; i < 3; i++) oam[i] = oam_thumb[i];
	if (flip) {
		page ^= 1; flip = 0;
		load_thumb();
		write_thumb_palette();
		if (frame_dim != shown_dim) {
			shown_dim = frame_dim;
			for (int i = 0; i < 128; i++) {
				BGPAL[i] = pal4[i + (shown_dim ? 128 : 0)];
				BGPAL[128 + i] = pal4[i + (shown_dim ? 0 : 128)];
			}
		}
		if (win_on) {
			WIN0H = (win_x0 << 8) | (win_x1 + 1);
			WIN0V = (win_y0 << 8) | (win_y1 + 1);
			WININ = 1 << 2;                /* inside the dialog: bitmap only */
			WINOUT = (1 << 2) | (1 << 4);  /* elsewhere: bitmap + the cart sprite */
		}
		DISPCNT = 4 | DCNT_BG2 | DCNT_OBJ | DCNT_OBJ_1D | (page ? DCNT_PAGE : 0) | (win_on ? DCNT_WIN0 : 0);
	}
}

/* Starting a game: the "Starting" message goes up first, then the next frame starts it. */
static int start_pending;   /* 1 Play, 2 Play (full boot) */
static int delete_pending;  /* the "Deleting" message goes up, then the next frame deletes */
static void start_game(int hard) {
	launch_play(inst[sel].game, game_nor(inst[sel].game), hard);   /* the cart flies, then the game starts */
}


void inst_update(u16 keys, u16 pressed) {
	if (start_pending && !flip && !dirty) {
		const char *err = game_start(game_nor(inst[sel].game), start_pending == 2);   /* returns only if it can't */
		start_pending = 0;
		say(err, 0);
		toast_timer = 240;
		return;
	}
	if (start_pending) { if (dirty && !flip) compose(); return; }
	if (delete_pending && !flip && !dirty) { delete_pending = 0; toast_timer = 0; delete_selected(); if (toast_timer == 0) toast_timer = 150; return; }
	if (delete_pending) { if (dirty && !flip) compose(); return; }
	if (toast_timer > 0 && --toast_timer == 0) dirty |= D_BAR;
	if (drawn_serial != clock_serial) dirty |= D_CLOCK;

	switch (overlay) {
	case OV_NONE:
		if (repeat(keys, pressed, K_UP)) pick_row(sel - 1);
		if (repeat(keys, pressed, K_DOWN)) pick_row(sel + 1);
		if (pressed & (K_R | K_B)) { switch_tab(TAB_LIBRARY); return; }
		if (pressed & K_L) { switch_tab(TAB_BROWSER); return; }   /* the tabs loop */
		if (pressed & K_START) { settings_open(TAB_INSTALLED); return; }
		if (inst_n && (pressed & K_SELECT)) { overlay = OV_MENU; menu_sel = 0; dirty |= D_DIALOG; if (toast_timer) { toast_timer = 0; dirty |= D_BAR; } }
		else if (inst_n && (pressed & K_A)) start_game(0);
		break;
	case OV_MENU: {
		int dir = repeat(keys, pressed, K_DOWN) - repeat(keys, pressed, K_UP);
		if (dir) {
			do menu_sel = (menu_sel + dir + M_COUNT) % M_COUNT;
			while (menu_off(menu_sel));
			dirty |= D_DIALOG;
		}
		if (pressed & (K_B | K_SELECT)) { overlay = OV_NONE; dirty |= D_DIALOG; }
		else if (pressed & K_A) {
			overlay = OV_NONE; dirty |= D_DIALOG;
			switch (menu_sel) {
			case M_PLAY: case M_FULLBOOT: start_game(menu_sel == M_FULLBOOT); break;
			case M_DELETE: overlay = OV_CONFIRM; confirm_kind = CF_DELETE; break;
			default: say("Alpha: not in this build yet", 0); break;
			}
		}
		break;
	}
	case OV_TWEAK:
		if (repeat(keys, pressed, K_UP) && tweak_sel > 0) { tweak_sel--; dirty |= D_DIALOG; }
		if (repeat(keys, pressed, K_DOWN) && tweak_sel < 2) { tweak_sel++; dirty |= D_DIALOG; }
		if (pressed & K_B) { overlay = OV_MENU; menu_sel = M_TWEAK; dirty |= D_DIALOG; }
		else if (pressed & K_A) {
			dirty |= D_DIALOG;
			if (tweak_sel == 0) tweak_reset ^= 1;
			else if (tweak_sel == 1) tweak_cheat ^= 1;
			else if (tweak_reset == inst[sel].reset && tweak_cheat == inst[sel].cheat) overlay = OV_NONE;
			else { overlay = OV_PROGRESS; progress = 0; }
		}
		break;
	case OV_CONFIRM:
		if (pressed & K_B) { overlay = OV_MENU; menu_sel = confirm_kind == CF_DELETE ? M_DELETE : M_LOAD; dirty |= D_DIALOG; }
		else if (pressed & K_A) {
			overlay = OV_NONE; dirty |= D_DIALOG;
			if (confirm_kind == CF_DELETE) { say("Deleting...", 0); toast_timer = 0x7FFF; delete_pending = 1; }
			else say("Save loaded from SD", 0);
		}
		break;
	case OV_PROGRESS:   /* demo: pretend the rewrite takes a couple of seconds */
		if ((tick & 1) == 0) {
			progress += 1 + (tick & 2) / 2;
			if (progress >= 100) {
				progress = 100;
				inst[sel].reset = tweak_reset; inst[sel].cheat = tweak_cheat;
				overlay = OV_NONE;
				say("Reset & cheats updated", 0);
			}
			dirty |= D_DIALOG;
		}
		break;
	}

	step_marquee();
	build_thumb_oam();
	if (dirty && !flip) compose();
}
