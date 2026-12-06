/*
 * Oxygen - text reader (Browser: A on a .txt, .cht, .ini, .log, .md, .cfg, .nfo or .csv)
 *
 * The file stays on the SD card. Opening it reads it once to find where each page of
 * wrapped lines starts; after that only the 4 KB at the top of the screen is read.
 * Page starts are kept for about 900 KB of text; past that, the end isn't shown.
 *
 * Text is UTF-8 or plain ASCII; the font has ASCII only, so a few common characters are
 * swapped for their ASCII look-alikes (curly quotes, dashes, accented letters, full-width
 * punctuation) and anything else shows as "?". A file that isn't UTF-8 (the cheat pack's
 * Chinese .cht files are GBK) shows two bytes per "?".
 *
 * Up / Down a line (held: faster), Left / Right or L / R a page, Select the start / the
 * end, B back to the Browser. Uses the label buffer (gamedb_scratch) while it's open.
 */
#include "ui4.h"
#include "fatfs/ff.h"
#include <gba_systemcalls.h>

void *gamedb_scratch(void);   /* 13 KB */
extern const u8 font_adv[96];

#define WIN    4096
#define LINES  11
#define PITCH  11
#define TX     4
#define TW     228            /* the text's width in pixels */
#define LMAX   400            /* bytes a line may use before it's broken anyway */
#define LCHARS 80

typedef struct { FIL f; u32 pages[1]; } RD;   /* pages runs to the end of the buffer */
static RD *R;
static u8 *win;
static u32 win_at, win_n, fsize;
static int max_pages, n_lines, cut_short, top, utf8, ok, hold, hold_timer, dirty;
static const char *path, *title;   /* the Browser's, which stay put while the reader is open */
static char why[40];


/* from the Browser: the file's full path and its name */
void text_open(const char *p, const char *name) {
	path = p; title = name;
	switch_tab(SCREEN_TEXT);
}

static int load(u32 at) {   /* the window from byte at */
	if (at == win_at && win_n) return 0;
	UINT got = 0;
	if (f_lseek(&R->f, at) != FR_OK || f_read(&R->f, win, WIN, &got) != FR_OK) return -1;
	win_at = at; win_n = got;
	return 0;
}

static int adv(int c) { return font_adv[(c >= 32 && c < 128) ? c - 32 : 0]; }

/* one character at b[0..n): its ASCII look (0 = shows nothing) and how many bytes it used */
static int decode(const u8 *b, int n, int *used) {
	int c = b[0];
	*used = 1;
	if (c == '\t') return '\t';
	if (c == '\n') return '\n';
	if (c < 32 || c == 127) return 0;
	if (c < 128) return c;
	if (!utf8) { if (c >= 0x81 && c <= 0xFE && n > 1) *used = 2; return '?'; }
	int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
	if (len > n) { *used = n; return '?'; }
	*used = len;
	if (len == 1) return '?';
	u32 u = c & (0x7F >> len);
	for (int i = 1; i < len; i++) u = (u << 6) | (b[i] & 0x3F);
	if (u == 0xFEFF) return 0;                                   /* byte order mark */
	if (u == 0xA0 || u == 0x3000) return ' ';
	if (u >= 0xFF01 && u <= 0xFF5E) return u - 0xFF00 + 0x20;   /* full-width ASCII */
	if (u == 0x2018 || u == 0x2019 || u == 0xB4) return '\'';
	if (u == 0x201C || u == 0x201D || u == 0xAB || u == 0xBB) return '"';
	if (u >= 0x2010 && u <= 0x2015) return '-';
	if (u == 0x2026 || u == 0xB7 || u == 0x2022) return '.';
	if (u == 0xD7) return 'x';
	if (u >= 0xC0 && u <= 0xFF) return "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy"[u - 0xC0];
	return '?';
}

/* Lays out the line starting at byte at of the window: its text (if out) and where the
   next line starts. Lines break at a space when they can. *end = the file ended. */
static u32 line(u32 at, char *out, int *end) {
	const u8 *b = win + (at - win_at);
	int n = (int)(win_at + win_n - at);
	int i = 0, w = 0, o = 0, sp_i = -1, sp_o = 0;
	*end = 0;
	while (1) {
		if (i >= n) { *end = win_at + win_n >= fsize; break; }
		if (i >= LMAX || o >= LCHARS) break;
		int used, c = decode(b + i, n - i, &used);
		if (c == '\n') { i += used; break; }
		if (!c) { i += used; continue; }
		int cw = c == '\t' ? 2 * adv(' ') : adv(c);
		if (w + cw > TW) {
			if (sp_i > 0) { i = sp_i; o = sp_o; }
			break;
		}
		if (c == '\t') { if (out) out[o] = ' '; o++; if (o < LCHARS) { if (out) out[o] = ' '; o++; } }
		else { if (out) out[o] = c; o++; }
		w += cw;
		i += used;
		if (c == ' ' || c == '\t') { sp_i = i; sp_o = o; }
	}
	if (out) out[o] = 0;
	return at + i;
}

/* the window holds a whole line from at (or the file's end) */
static int ready(u32 at) {
	if (at >= win_at && at + LMAX <= win_at + win_n) return 0;
	if (at >= win_at && win_at + win_n >= fsize) return 0;
	return load(at);
}

static void busy(const char *msg) {
	ui4_begin(plain_bg);
	ui4_clock();
	t_center(70, msg, C_MUTED, 0);
	ui4_present(0);
	VBlankIntrWait(); ui4_vblank();
}

/* one pass over the file: where every page starts */
static void index_pages(void) {
	u32 at = 0;
	n_lines = 0; cut_short = 0;
	while (1) {
		if (n_lines % LINES == 0) {
			if (n_lines / LINES >= max_pages) { cut_short = 1; break; }
			R->pages[n_lines / LINES] = at;
		}
		if (at >= fsize) { if (n_lines == 0) n_lines = 1; break; }
		if (ready(at)) { ui_cat(why, "Couldn't read the file"); ok = 0; return; }
		int end;
		u32 next = line(at, 0, &end);
		n_lines++;
		at = next;
	}
}

void text_enter(void) {
	ui4_enter();
	why[0] = 0; ok = 0; top = 0; dirty = 1; hold = 0;
	u8 *s = gamedb_scratch();
	win = s;
	R = (RD *)(s + WIN);
	max_pages = (int)((13064 - WIN - sizeof(RD)) / 4);
	win_at = 0; win_n = 0;
	busy("Reading...");
	if (f_open(&R->f, path, FA_READ) != FR_OK) { ui_cat(why, "Couldn't open the file"); return; }
	fsize = (u32)f_size(&R->f);
	if (load(0)) { ui_cat(why, "Couldn't read the file"); f_close(&R->f); return; }
	/* UTF-8 or not, from the first 4 KB */
	utf8 = 1;
	for (u32 i = 0; i < win_n && utf8; ) {
		int c = win[i];
		if (c < 0x80) { i++; continue; }
		int len = c >= 0xF8 ? 0 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
		if (!len) { utf8 = 0; break; }
		if (i + len > win_n) break;   /* cut by the window's end */
		for (int k = 1; k < len; k++) if ((win[i + k] & 0xC0) != 0x80) utf8 = 0;
		i += len;
	}
	ok = 1;
	index_pages();
	diag("text: lines, cut short", path, n_lines, cut_short);
}

static void draw(void) {
	char buf[LCHARS + 2];
	ui4_begin(plain_bg);
	ui4_clock();
	{   /* the file's name for a title, between the date and the clock */
		int w = text_w(title, 1);
		if (w > 150) t_fit(45, 2, title, C_INK, 1, 150);
		else t_center(2, title, C_INK, 1);
	}
	if (!ok) {
		t_center(70, why, C_CORAL, 0);
		ui4_buttons("Back", 0, 0);
		ui4_present(0); dirty = 0;
		return;
	}
	int p = top / LINES, skip = top % LINES, e;
	u32 at = R->pages[p];
	for (int i = 0; i < skip && at < fsize; i++) { if (ready(at)) break; at = line(at, 0, &e); }
	for (int i = 0; i < LINES && top + i < n_lines && at < fsize; i++) {
		if (ready(at)) break;
		at = line(at, buf, &e);
		t_text(TX, 17 + i * PITCH, buf, C_INK, 0);
	}
	ui4_scrollbar(236, 17, LINES * PITCH - 1, n_lines, LINES, top);
	if (fsize == 0) t_center(70, "The file is empty", C_MUTED, 0);
	if (cut_short && top + LINES >= n_lines) t_center(17 + (LINES - 1) * PITCH, "(the rest is too long to show)", C_CORAL, 0);
	ui4_buttons("Back", n_lines > LINES ? (top ? "Start" : "End") : 0, 0);
	{   /* where we are */
		char *q = ui_int(buf, n_lines ? (top + LINES > n_lines ? n_lines : top + LINES) : 0);
		ui_int(ui_cat(q, " / "), n_lines);
		t_right(236, 149, buf, C_MUTED, 0);
	}
	ui4_present(0);
	dirty = 0;
}

void text_vblank(void) { ui4_vblank(); }

static int steps(u16 keys, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if (!(keys & key) || hold != key) return 0;
	int t = ++hold_timer - 14;
	if (t < 0) return 0;
	return t < 30 ? (t % 3 == 0) : t < 90 ? 1 : 2;
}

void text_update(u16 keys, u16 pressed) {
	if (pressed & K_B) {
		if (ok) f_close(&R->f);
		ok = 0;
		switch_tab(TAB_BROWSER);
		return;
	}
	if (ok) {
		int last = n_lines > LINES ? n_lines - LINES : 0, old = top;
		top -= steps(keys, pressed, K_UP);
		top += steps(keys, pressed, K_DOWN);
		if (pressed & (K_LEFT | K_L)) top -= LINES;
		if (pressed & (K_RIGHT | K_R)) top += LINES;
		if (pressed & K_SELECT) top = top ? 0 : last;
		if (top > last) top = last;
		if (top < 0) top = 0;
		if (top != old) dirty = 1;
	}
	static u32 drawn_serial;
	if (drawn_serial != clock_serial) { drawn_serial = clock_serial; dirty = 1; }
	if (dirty && !ui4_pending()) draw();
}
