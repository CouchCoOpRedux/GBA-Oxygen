/*
 * Oxygen demo - on-screen keyboard (Rename, New folder, naming a copy)
 *
 * D-pad moves over the keys, A types, B erases (held: keeps erasing; B on an
 * empty name cancels),
 * Select switches capitals, L / R move the text cursor, Start or OK finishes.
 * A file's extension is shown but can't be edited, so a rename can't break
 * a ROM. OK checks the folder: a name that's already taken is refused.
 */
#include <gba_base.h>
#include "ui4.h"

#define MAX_LEN 150
static char title[24] EWRAM_BSS, name[MAX_LEN + 1] EWRAM_BSS, ext[16] EWRAM_BSS, err[32] EWRAM_BSS;
static int len, cursor, caps = 1, kr, kc = 4, hold, hold_timer, dirty;
static const char keys[] = "1234567890QWERTYUIOPASDFGHJKL-ZXCVBNM()_";

enum { B_CAPS, B_SPACE, B_DOT, B_DEL, B_OK };
static const u8 bottom_of_col[10] = { B_CAPS, B_CAPS, B_SPACE, B_SPACE, B_SPACE, B_SPACE, B_DOT, B_DEL, B_OK, B_OK };
static const u8 bottom_x0[5] = { 0, 2, 6, 7, 8 }, bottom_x1[5] = { 1, 5, 6, 7, 9 };

void keyboard_open(const char *t, const char *n, const char *e) {
	ui_cat(title, t);
	len = 0;
	while (n[len] && len < MAX_LEN) { name[len] = n[len]; len++; }
	name[len] = 0;
	ui_cat(ext, e);
	cursor = len; err[0] = 0; kr = 1; kc = 0;
	switch_tab(SCREEN_KEYBOARD);
}

static int kx(int col) { return 6 + col * 23; }

static void key_box(int x0, int y0, int x1, int on, const char *label, int ink) {
	if (on) rbox(x0, y0, x1, y0 + 13, 2, C_ACC);
	else { rbox(x0, y0, x1, y0 + 13, 2, C_LINE); rbox(x0 + 1, y0 + 1, x1 - 1, y0 + 12, 1, C_BAR); }
	t_text((x0 + x1 + 1 - text_w(label, 0)) / 2, y0 + 3, label, on ? C_NAVY : ink, 0);
}

static void draw(void) {
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title(title);

	/* the name, with a blinking cursor and the fixed extension */
	rbox(6, 18, 233, 31, 3, C_ACC);
	rbox(7, 19, 232, 30, 2, C_BAR);
	char before[MAX_LEN + 1];
	for (int i = 0; i < cursor; i++) before[i] = name[i];
	before[cursor] = 0;
	int total = text_w(name, 0) + text_w(ext, 0) + 2;
	int x = 11, room = 220;
	if (total > room) x -= total - room;                       /* long names scroll left */
	int cx = x + text_w(before, 0);
	if (cx < 11) x += 11 - cx, cx = 11;
	int xe = text_clip(x, 21, name, C_INK, 0, 11, 228);
	if ((tick / 30) & 1 ? 0 : 1) fill(cx, 22, cx, 29, C_ACC);
	text_clip(xe + 2, 21, ext, C_MUTED, 0, 11, 228);

	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 10; c++) {
			char k[2] = { keys[r * 10 + c], 0 };
			if (!caps && k[0] >= 'A' && k[0] <= 'Z') k[0] += 32;
			key_box(kx(c), 37 + r * 16, kx(c) + 20, kr == r && kc == c, k, C_INK);
		}
	static const char *const labels[5] = { 0, "Space", ".", "Del", "OK" };
	for (int b = 0; b < 5; b++) {
		int on = kr == 4 && bottom_of_col[kc] == b;
		const char *lab = b == B_CAPS ? (caps ? "ABC" : "abc") : labels[b];
		int x0 = kx(bottom_x0[b]), x1 = kx(bottom_x1[b]) + 20;
		if (b == B_OK && !on) { rbox(x0, 101, x1, 114, 2, C_GREEN); t_text((x0 + x1 + 1 - text_w("OK", 1)) / 2, 104, "OK", C_NAVY, 1); }
		else key_box(x0, 101, x1, on, lab, b == B_DEL ? C_CORAL : C_INK);
	}

	if (err[0]) t_center(122, err, C_CORAL, 0);
	else { t_text(6, 122, "L / R move cursor", C_MUTED, 0); t_right(233, 122, "Start = OK", C_MUTED, 0); }
	ui4_buttons("Erase", "Caps", "Type");
	ui4_present(0);
	dirty = 0;
}

void keyboard_enter(void) { ui4_enter(); draw(); }
void keyboard_vblank(void) { ui4_vblank(); }

static void insert(char ch) {
	if (len >= MAX_LEN) return;
	for (int i = len; i > cursor; i--) name[i] = name[i - 1];
	name[cursor++] = ch; name[++len] = 0;
	err[0] = 0;
}

static void erase(void) {
	if (cursor == 0) return;
	for (int i = cursor - 1; i < len; i++) name[i] = name[i + 1];
	cursor--; len--;
	err[0] = 0;
}

static void finish(void) {
	int s = 0, e = len;
	while (s < len && name[s] == ' ') s++;
	while (e > s && (name[e - 1] == ' ' || (!ext[0] && name[e - 1] == '.'))) e--;   /* the card drops these */
	if (e == s) { ui_cat(err, "Type a name first"); return; }
	char trimmed[MAX_LEN + 1], full[MAX_LEN + 20];
	for (int i = s; i < e; i++) trimmed[i - s] = name[i];
	trimmed[e - s] = 0;
	ui_cat(ui_cat(full, trimmed), ext);
	if (!browser_name_free(full)) { ui_cat(err, "That name is already used here"); return; }
	browser_keyboard_done(trimmed);
	switch_tab(TAB_BROWSER);
}

static int repeat(u16 keys_held, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if ((keys_held & key) && hold == key && ++hold_timer >= 18 && (hold_timer - 18) % 4 == 0) return 1;
	return 0;
}

void keyboard_update(u16 keys_held, u16 pressed) {
	int old_r = kr, old_c = kc;
	if (repeat(keys_held, pressed, K_UP)) kr = (kr + 4) % 5;
	if (repeat(keys_held, pressed, K_DOWN)) kr = (kr + 1) % 5;
	if (repeat(keys_held, pressed, K_LEFT)) {
		if (kr == 4) { int b = bottom_of_col[kc]; kc = bottom_x0[(b + 4) % 5]; }
		else kc = (kc + 9) % 10;
	}
	if (repeat(keys_held, pressed, K_RIGHT)) {
		if (kr == 4) { int b = bottom_of_col[kc]; kc = bottom_x0[(b + 1) % 5]; }
		else kc = (kc + 1) % 10;
	}
	if (kr != old_r || kc != old_c) dirty = 1;
	if (repeat(keys_held, pressed, K_L) && cursor > 0) { cursor--; dirty = 1; }
	if (repeat(keys_held, pressed, K_R) && cursor < len) { cursor++; dirty = 1; }
	if (pressed & K_SELECT) { caps ^= 1; dirty = 1; }
	if (pressed & K_B) {
		hold = K_B; hold_timer = 0;
		if (len == 0) { switch_tab(TAB_BROWSER); return; }   /* nothing typed: cancel */
		erase(); dirty = 1;
	} else if (len && repeat(keys_held, 0, K_B)) { erase(); dirty = 1; }   /* held: erases on */
	if (pressed & K_START) { finish(); dirty = 1; }
	if (pressed & K_A) {
		if (kr < 4) {
			char ch = keys[kr * 10 + kc];
			if (!caps && ch >= 'A' && ch <= 'Z') ch += 32;
			insert(ch);
		} else switch (bottom_of_col[kc]) {
			case B_CAPS: caps ^= 1; break;
			case B_SPACE: insert(' '); break;
			case B_DOT: insert('.'); break;
			case B_DEL: erase(); break;
			case B_OK: finish(); break;
		}
		dirty = 1;
	}
	if ((tick % 30) == 0) dirty = 1;   /* cursor blink */
	if (dirty && !ui4_pending()) draw();
}
