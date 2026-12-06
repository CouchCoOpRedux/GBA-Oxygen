/*
 * Oxygen - Settings (Start from any tab)
 *
 * Up / Down pick a setting, Left / Right (or A) change it; changes apply at
 * once. A on Date & time opens a small editor for the Air's clock. Erase all
 * games asks twice, then shows the erase. Help opens the button guide. About
 * offers the cart firmware update (in the real menu that check runs at start).
 * B or Start closes and goes back to the tab you came from. 13 rows, 11 on
 * screen: the list scrolls with the selection.
 */
#include "ui4.h"

static int ret_tab = TAB_LIBRARY, sel, top, hold, hold_timer, dirty;
static int editing, field, tm[5];   /* month, day, year, hour, minute */
static int dialog;                  /* 0 none, 3 about */
static char toast[44];
static int toast_timer;
static void say(const char *m) { toast[0] = 0; ui_cat(toast, m); toast_timer = 120; dirty = 1; }

enum { S_THEME, S_ACCENT, S_BARS, S_SPEED, S_FLOAT, S_ORDER, S_BACKUP, S_MODEB,
       S_CLOCK, S_HEALTH, S_SURFACE, S_AVOID, S_ERASE, S_KERNEL, S_HELP, S_ABOUT, S_COUNT };
#define VISIBLE 11
static const char *const labels[S_COUNT] = {
	"Theme", "Accent", "Bar colors", "Scroll speed", "Cart float", "Library order",
	"Save backup", "Mode B", "Date & time", "Cart health", "Surface test", "Avoid memory", "Erase all games", "Official kernel", "Help", "About"
};

void settings_open(int return_tab) {
	ret_tab = return_tab; editing = 0; dialog = 0;
	cfg.modeb = nor_settings[15] == 0 ? 0 : 1;   /* the official kernel's: 0 Rumble, 1 Link */
	switch_tab(SCREEN_SETTINGS);
}

static int count(int s) {
	switch (s) {
	case S_THEME: return 3;
	case S_ACCENT: return 4;
	case S_SPEED: case S_ORDER: case S_AVOID: return 3;
	case S_BARS: case S_FLOAT: case S_BACKUP: case S_MODEB: return 2;
	}
	return 1;
}

static u8 *value_ptr(int s) {
	switch (s) {
	case S_THEME: return &cfg.theme;
	case S_ACCENT: return &cfg.accent;
	case S_BARS: return &cfg.bars;
	case S_SPEED: return &cfg.speed;
	case S_FLOAT: return &cfg.float_on;
	case S_ORDER: return &cfg.order;
	case S_BACKUP: return &cfg.backup;
	case S_MODEB: return &cfg.modeb;
	case S_AVOID: return &cfg.avoid;
	}
	return 0;
}

static void value_text(int s, char *b) {
	static const char *const speed[3] = { "Fast", "Normal", "Slow" };
	static const char *const order[3] = { "A to Z", "Recent", "Cart color" };
	b[0] = 0;
	switch (s) {
	case S_THEME: ui_cat(b, theme_names[cfg.theme]); break;
	case S_ACCENT: ui_cat(b, accent_names[cfg.accent]); break;
	case S_BARS: ui_cat(b, cfg.bars ? "Theme only" : "Cart + theme"); break;
	case S_SPEED: ui_cat(b, speed[cfg.speed]); break;
	case S_FLOAT: ui_cat(b, cfg.float_on ? "On" : "Off"); break;
	case S_ORDER: ui_cat(b, order[cfg.order]); break;
	case S_BACKUP: ui_cat(b, cfg.backup ? "Ask first" : "On boot"); break;
	case S_MODEB: ui_cat(b, cfg.modeb ? "Link" : "Rumble"); break;
	case S_CLOCK: { char d[8], t[8]; clock_date(d); clock_time(t); ui_cat(ui_cat(ui_cat(b, d), " "), t); break; }
	case S_HEALTH: if (health_bad_n) ui_cat(ui_int(b, health_bad_n), health_bad_n == 1 ? " bad block" : " bad blocks"); else ui_cat(b, "Check >"); break;
	case S_SURFACE: ui_cat(b, "Test >"); break;
	case S_AVOID: ui_cat(b, cfg.avoid == 1 ? "Lower 64 MB" : cfg.avoid == 2 ? "Upper 64 MB" : "None"); break;
	case S_ERASE: ui_cat(ui_int(b, nor_count), " on the cart"); break;
	case S_KERNEL: ui_cat(b, journal_official_ready() ? "Ready" : "Prepare >"); break;
	case S_HELP: ui_cat(b, ">"); break;
	case S_ABOUT: ui_cat(b, "Oxygen beta 1"); break;
	}
}

static const int lo[5] = { 1, 1, 2024, 0, 0 }, hi[5] = { 12, 31, 2099, 23, 59 };

static void draw_clock_editor(void) {
	int x0 = 20, y0 = 40, x1 = 219, y1 = 113;
	ring_box(x0, y0, x1, y1, C_ACC);
	ui4_window(x0, y0, x1, y1);
	t_text(x0 + 6, y0 + 5, "Date & time", C_INK, 1);
	static const u8 w[5] = { 16, 16, 26, 16, 16 };
	static const char *const sep[5] = { "", "/", "/", "  ", ":" };
	int total = 0;
	for (int i = 0; i < 5; i++) total += w[i] + text_w(sep[i], 0) + (i ? 4 : 0);
	int x = (240 - total) / 2, y = y0 + 20;
	for (int i = 0; i < 5; i++) {
		if (i) { x += 2; x = t_text(x, y + 3, sep[i], C_MUTED, 0) + 2; }
		char b[8];
		if (i == 2) ui_int(b, tm[i]);
		else { b[0] = '0' + tm[i] / 10; b[1] = '0' + tm[i] % 10; b[2] = 0; }
		int on = i == field;
		if (on) rbox(x, y, x + w[i] - 1, y + 13, 2, C_ACC);
		else { rbox(x, y, x + w[i] - 1, y + 13, 2, C_LINE); rbox(x + 1, y + 1, x + w[i] - 2, y + 12, 1, C_BG); }
		t_text(x + (w[i] - text_w(b, 0)) / 2, y + 3, b, on ? C_NAVY : C_INK, 0);
		x += w[i];
	}
	t_center(y0 + 40, "Up/Down change, Left/Right move", C_MUTED, 0);
	ui4_button(x0 + 6, y1 - 14, "B", "Cancel");
	ui4_button(x1 - 5 - ui4_button_w("A", "Save"), y1 - 14, "A", "Save");
}

static int k_shown;    /* Official kernel: games its menu will list, and where it stops */
static u32 k_gap;
static int k_gaps;
static void draw_dialog(void) {
	int x0 = 22, y0 = 38, x1 = 217, y1 = 117;
	if (dialog == 4 && k_gaps) { y0 = 26; y1 = 131; }
	ring_box(x0, y0, x1, y1, dialog == 3 ? C_ACC : C_CORAL);
	ui4_window(x0, y0, x1, y1);
	const char *a = "Continue";
	char buf[40];
	if (dialog == 1) {
		t_text(x0 + 6, y0 + 5, "Erase all games?", C_CORAL, 1);
		ui_cat(ui_cat(ui_int(buf, inst_count()), inst_count() == 1 ? " game" : " games"), " on the cart go.");
		t_text(x0 + 6, y0 + 17, inst_count() ? buf : "The cart is already empty.", C_INK, 0);
		t_text(x0 + 6, y0 + 27, "Your ROMs on the SD card stay.", C_MUTED, 0);
		t_text(x0 + 6, y0 + 37, "Takes a second or so per game.", C_MUTED, 0);
	} else if (dialog == 2) {
		a = "Erase";
		t_text(x0 + 6, y0 + 5, "The save on the cart goes too", C_CORAL, 1);
		t_text(x0 + 6, y0 + 17, "Saves already on the SD card", C_INK, 0);
		t_text(x0 + 6, y0 + 27, "are kept. To copy the latest one,", C_INK, 0);
		t_text(x0 + 6, y0 + 37, "use Installed > Select first.", C_MUTED, 0);
	} else if (dialog == 4) {
		a = "Prepare";
		t_text(x0 + 6, y0 + 5, "Back to the official kernel?", C_CORAL, 1);
		t_text(x0 + 6, y0 + 17, "Moves the game list and save note", C_INK, 0);
		t_text(x0 + 6, y0 + 27, "to where it looks (two erases).", C_INK, 0);
		if (!k_gaps) t_text(x0 + 6, y0 + 37, "Do it just before you switch.", C_MUTED, 0);
		else {   /* its menu stops at the first gap: what it would install there goes over games */
			char *p = ui_cat(buf, "Its menu stops at the gap at ");
			ui_cat(ui_int(p, k_gap >> 20), " MB:");
			t_text(x0 + 6, y0 + 39, buf, C_CORAL, 0);
			p = ui_cat(ui_int(buf, k_shown), " of ");
			ui_cat(ui_int(p, nor_count), " games show. Play and save");
			t_text(x0 + 6, y0 + 49, buf, C_INK, 0);
			t_text(x0 + 6, y0 + 59, "there, but don't install or", C_INK, 0);
			t_text(x0 + 6, y0 + 69, "delete: it would write over games.", C_INK, 0);
		}
	} else {
		a = "OK";
		u16 fw = fpga_version();
		t_text(x0 + 6, y0 + 5, "Oxygen beta 1", C_ACC, 1);
		t_text(x0 + 6, y0 + 17, "Cart firmware", C_MUTED, 0);
		ui_int(ui_cat(buf, "V0"), fw & 0xFF); t_right(x1 - 6, y0 + 17, buf, C_INK, 0);
		t_text(x0 + 6, y0 + 27, "Games in the cart's table", C_MUTED, 0);
		ui_int(buf, nor_count); t_right(x1 - 6, y0 + 27, buf, C_INK, 0);
		t_text(x0 + 6, y0 + 39, "Writes SD:/OxygenUI/ and SAVER/.", C_MUTED, 0);
		ui4_button(x1 - 5 - ui4_button_w("A", a), y1 - 14, "A", a);
		return;
	}
	ui4_button(x0 + 6, y1 - 14, "B", "Cancel");
	ui4_button(x1 - 5 - ui4_button_w("A", a), y1 - 14, "A", a);
}

static void draw(void) {
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title("Settings");
	if (sel < top) top = sel;
	if (sel >= top + VISIBLE) top = sel - VISIBLE + 1;
	for (int i = 0; i < VISIBLE && top + i < S_COUNT; i++) {
		int s = top + i, y = 17 + i * 11, on = s == sel;
		if (on) rbox(4, y, 231, y + 9, 2, C_ACC);
		int ink = on ? C_NAVY : s == S_ERASE ? C_CORAL : C_INK;
		t_text(8, y, labels[s], ink, 0);
		char v[32];
		value_text(s, v);
		int multi = count(s) > 1, x1 = 227;
		if (multi) { t_right(x1, y, ">", on ? C_NAVY : C_MUTED, 0); x1 -= 8; }
		t_right(x1, y, v, on ? C_NAVY : s == S_ERASE ? C_MUTED : C_INK, 0);
		x1 -= text_w(v, 0);
		if (multi) t_right(x1 - 3, y, "<", on ? C_NAVY : C_MUTED, 0);
	}
	ui4_scrollbar(233, 17, VISIBLE * 11 - 1, S_COUNT, VISIBLE, top);
	if (editing || dialog) {
		ui4_buttons(0, 0, 0);
		ink_ofs = 0x80;
		if (editing) draw_clock_editor(); else draw_dialog();
		ui4_present(1);
	} else {
		const char *a = sel == S_CLOCK ? "Set" : sel == S_HELP || sel == S_HEALTH || sel == S_SURFACE ? "Open" : sel == S_ERASE ? "Erase" : sel == S_KERNEL ? "Prepare" :
		                sel == S_ABOUT ? "Open" : "Change";
		if (toast_timer > 0) ui4_toast(toast);
		else ui4_buttons("Close", 0, a);
		ui4_present(0);
	}
	dirty = 0;
}

void settings_enter(void) { ui4_enter(); draw(); }
void settings_vblank(void) { ui4_vblank(); }

static int repeat(u16 keys, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if ((keys & key) && hold == key && ++hold_timer >= 18 && (hold_timer - 18) % 5 == 0) return 1;
	return 0;
}

static void change(int s, int dir) {
	if (s == S_MODEB) { say("Mode B: set it in the official menu"); return; }
	u8 *v = value_ptr(s);
	if (!v) return;
	int n = count(s);
	*v = (*v + dir + n) % n;
	if (s == S_THEME || s == S_ACCENT || s == S_BARS) {   /* new colors everywhere, right away */
		theme_build();
		theme_load_mode4();
	}
	dirty = 1;
}

void settings_update(u16 keys, u16 pressed) {
	static u32 drawn_serial;
	if (toast_timer > 0 && --toast_timer == 0) dirty = 1;
	if (drawn_serial != clock_serial) { drawn_serial = clock_serial; dirty = 1; }
	if (editing) {
		if (repeat(keys, pressed, K_LEFT)) { field = (field + 4) % 5; dirty = 1; }
		if (repeat(keys, pressed, K_RIGHT)) { field = (field + 1) % 5; dirty = 1; }
		int d = repeat(keys, pressed, K_UP) - repeat(keys, pressed, K_DOWN);
		if (d) {
			int span = hi[field] - lo[field] + 1;
			tm[field] = lo[field] + ((tm[field] - lo[field] + d) % span + span) % span;
			dirty = 1;
		}
		if (pressed & K_B) { editing = 0; dirty = 1; }
		else if (pressed & K_A) {
			int r = clock_set(tm[0], tm[1], tm[2], tm[3], tm[4]);
			clock_serial++;
			editing = 0; dirty = 1;
			if (r == 1) { char m[44]; m[0] = 0; ui_cat(ui_cat(m, "Clock set: "), clock_method_name()); say(m); }
			else say(r == 0 ? "Clock set" : r == 2 ? "Not set: see OxygenUI/clock.txt" : "No clock: demo time set");
		}
	} else if (dialog) {
		if (dialog == 1 && (pressed & K_A)) { dialog = 2; dirty = 1; }
		else if (dialog == 2 && (pressed & K_A)) { dialog = 0; switch_tab(SCREEN_ERASE); return; }
		else if (dialog == 4 && (pressed & K_A)) {
			dialog = 0; dirty = 1;
			int r = journal_official(nor_table);
			diag_save();
			say(r ? "Didn't work: see boot.txt" : k_gaps ? "Ready. Don't install from its menu" : "Ready for the official kernel");
		}
		else if (pressed & (K_A | K_B)) { dialog = 0; dirty = 1; }
	} else {
		if (repeat(keys, pressed, K_UP)) { sel = (sel + S_COUNT - 1) % S_COUNT; dirty = 1; }
		if (repeat(keys, pressed, K_DOWN)) { sel = (sel + 1) % S_COUNT; dirty = 1; }
		if (repeat(keys, pressed, K_LEFT)) change(sel, -1);
		if (repeat(keys, pressed, K_RIGHT)) change(sel, 1);
		if (pressed & (K_B | K_START)) { store_save_settings(); switch_tab(ret_tab); return; }
		if (pressed & K_A) {
			if (sel == S_CLOCK) { clock_get(&tm[0], &tm[1], &tm[2], &tm[3], &tm[4]); field = 3; editing = 1; dirty = 1; }
			else if (sel == S_ERASE) { if (nor_count) { inst_load(); dialog = 1; dirty = 1; } else say("The cart is already empty"); }
			else if (sel == S_HELP) { switch_tab(SCREEN_HELP); return; }
			else if (sel == S_SURFACE) { switch_tab(SCREEN_SURFACE); return; }
			else if (sel == S_HEALTH) { if (sd_ok) { switch_tab(SCREEN_CHECK); return; } say("The check needs the SD card"); }
			else if (sel == S_ABOUT) { dialog = 3; dirty = 1; }
			else if (sel == S_KERNEL) {
				k_gaps = official_view(&k_shown, &k_gap);
				if (!journal_official_ready()) { dialog = 4; dirty = 1; }
				else if (k_gaps) { char m[44]; ui_cat(ui_int(ui_cat(m, "Ready. Its menu shows "), k_shown), k_shown == 1 ? " game" : " games"); say(m); }
				else say("Already where it looks");
			}
			else change(sel, 1);
		}
	}
	if (dirty && !ui4_pending()) draw();
}

int settings_return_tab(void) { return ret_tab; }
