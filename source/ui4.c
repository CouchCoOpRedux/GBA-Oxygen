#include "ui4.h"

static int page, flip, flip_dim, shown_dim = -1, win_on, wx0, wy0, wx1, wy1;

static u16 *page_addr(int p) { return (u16 *)(VRAM_ADDR + (p ? 0xA000 : 0)); }

void ui4_enter(void) {
	theme_build();
	theme_load_mode4();
	shown_dim = 0;
	volatile u16 *oam = (volatile u16 *)OAM_ADDR;
	for (int i = 0; i < 128; i++) { oam[i * 4] = 0x0200; oam[i * 4 + 1] = 0; oam[i * 4 + 2] = 0; }
	page = 1; flip = 0; win_on = 0;
	DISPCNT = 4 | DCNT_BG2 | DCNT_OBJ | DCNT_OBJ_1D | DCNT_PAGE;   /* page 1 shows while page 0 is drawn */
}

void ui4_begin(const u8 *bg) {
	vpage = page_addr(!page);
	ink_ofs = 0;
	win_on = 0;
	dma_copy32(vpage, bg, 240 * 160);
}

void ui4_window(int x0, int y0, int x1, int y1) { win_on = 1; wx0 = x0; wy0 = y0; wx1 = x1; wy1 = y1; }

void ui4_present(int dim) { flip = 1; flip_dim = dim; ink_ofs = 0; }
int ui4_pending(void) { return flip; }

void ui4_vblank(void) {
	if (!flip) return;
	page ^= 1; flip = 0;
	if (flip_dim != shown_dim) {
		shown_dim = flip_dim;
		for (int i = 0; i < 128; i++) {
			BGPAL[i] = pal4[i + (shown_dim ? 128 : 0)];
			BGPAL[128 + i] = pal4[i + (shown_dim ? 0 : 128)];
		}
	}
	if (win_on) {
		WIN0H = (wx0 << 8) | (wx1 + 1);
		WIN0V = (wy0 << 8) | (wy1 + 1);
		WININ = 1 << 2;
		WINOUT = (1 << 2) | (1 << 4);
	}
	DISPCNT = 4 | DCNT_BG2 | DCNT_OBJ | DCNT_OBJ_1D | (page ? DCNT_PAGE : 0) | (win_on ? DCNT_WIN0 : 0);
}

/* ---------------------------------------------------------------- text */
char *ui_cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
char *ui_int(char *p, int v) {
	char t[12]; int n = 0;
	if (v < 0) { *p++ = '-'; v = -v; }
	if (v == 0) t[n++] = '0';
	while (v > 0) { t[n++] = '0' + v % 10; v /= 10; }
	while (n) *p++ = t[--n];
	*p = 0;
	return p;
}

int t_text(int x, int y, const char *s, int c, int bold) { return text_clip(x, y, s, c, bold, 0, 239); }
void t_right(int x1, int y, const char *s, int c, int bold) { t_text(x1 - text_w(s, bold) + 1, y, s, c, bold); }
void t_center(int y, const char *s, int c, int bold) { t_text((240 - text_w(s, bold)) / 2, y, s, c, bold); }

void t_fit(int x, int y, const char *s, int c, int bold, int max_w) {
	if (text_w(s, bold) <= max_w) { t_text(x, y, s, c, bold); return; }
	char buf[64]; int n = 0;
	int room = max_w - text_w("...", bold);
	while (s[n] && n < 60) {
		buf[n] = s[n]; buf[n + 1] = 0;
		if (text_w(buf, bold) > room) break;
		n++;
	}
	buf[n] = 0;
	t_text(t_text(x, y, buf, c, bold), y, "...", c, bold);
}

/* ---------------------------------------------------------------- pieces */
void ring_box(int x0, int y0, int x1, int y1, int ring) {
	rbox(x0, y0, x1, y1, 4, ring);
	rbox(x0 + 1, y0 + 1, x1 - 1, y1 - 1, 3, C_BAR);
}

int ui4_button(int x, int y, const char *key, const char *label) {
	int kw = text_w(key, 1) + 4;
	rbox(x, y, x + kw - 1, y + 9, 3, C_GREYB);
	t_text(x + 2, y, key, C_NAVY, 1);
	return t_text(x + kw + 3, y, label, C_INK, 0);
}
int ui4_button_w(const char *key, const char *label) { return text_w(key, 1) + 4 + 3 + text_w(label, 0); }

void ui4_buttons(const char *b, const char *sel, const char *a) {
	if (b) ui4_button(4, 149, "B", b);
	if (sel) ui4_button((240 - ui4_button_w("Sel", sel)) / 2, 149, "Sel", sel);
	if (a) ui4_button(236 - ui4_button_w("A", a), 149, "A", a);
}

void ui4_title(const char *title) { t_center(2, title, C_INK, 1); }

void ui4_clock(void) {
	char buf[8];
	clock_date(buf); t_text(3, 2, buf, C_MUTED, 0);
	clock_time(buf); t_right(237, 2, buf, C_MUTED, 0);
}

void ui4_toast(const char *msg) {
	fill(0, 147, 239, 159, C_BAR);
	int w = text_w(msg, 0) + 8, x0 = (240 - w) / 2;
	fill(x0 - 2, 151, x0 + 1, 154, C_ACC);
	t_text(x0 + 6, 149, msg, C_INK, 0);
}

void ui4_scrollbar(int x, int y, int h, int total, int visible, int first) {
	if (total <= visible) return;
	int th = h * visible / total;
	if (th < 6) th = 6;
	int ty = y + (h - th) * first / (total - visible);
	fill(x, y, x + 1, y + h - 1, C_LINE);
	fill(x, ty, x + 1, ty + th - 1, C_MUTED);
}
