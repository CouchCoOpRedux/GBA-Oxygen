#include "draw.h"
#include "assets.h"

u16 *vpage = (u16 *)0x06000000;
int ink_ofs;

/* VRAM must be written 16 bits at a time: a byte write lands on both pixels
   of the pair. volatile stops the compiler from narrowing these to strb. */
static inline void put(int x, int y, int c) {
	volatile u16 *w = &vpage[(y * 240 + x) >> 1];
	*w = (x & 1) ? (u16)((*w & 0x00FF) | (c << 8)) : (u16)((*w & 0xFF00) | c);
}

void pset(int x, int y, int c) {
	if ((unsigned)x < 240 && (unsigned)y < 160) put(x, y, (c + ink_ofs) & 0xFF);
}

void fill(int x0, int y0, int x1, int y1, int c) {
	if (x0 < 0) x0 = 0;
	if (x1 > 239) x1 = 239;
	if (y0 < 0) y0 = 0;
	if (y1 > 159) y1 = 159;
	if (x0 > x1 || y0 > y1) return;
	c = (c + ink_ofs) & 0xFF;
	u32 w = c * 0x01010101u;
	for (int y = y0; y <= y1; y++) {
		int a = x0, b = x1;
		if (a & 1) put(a++, y, c);
		if (!(b & 1)) put(b--, y, c);
		if (a > b) continue;
		u16 *p = &vpage[(y * 240 + a) >> 1], *e = &vpage[(y * 240 + b + 1) >> 1];
		if (((u32)p & 2) && p < e) *p++ = w;
		u32 *q = (u32 *)p;
		while ((u16 *)(q + 4) <= e) { q[0] = w; q[1] = w; q[2] = w; q[3] = w; q += 4; }
		while ((u16 *)(q + 1) <= e) *q++ = w;
		p = (u16 *)q;
		if (p < e) *p = w;
	}
}

/* filled box with rounded corners; r = 1..4 like the mockup's border-radius */
void rbox(int x0, int y0, int x1, int y1, int r, int c) {
	static const u8 inset[5][3] = { {0,0,0}, {1,0,0}, {1,0,0}, {2,1,0}, {2,1,1} };
	int k;
	for (k = 0; k < 3 && y0 + k <= y1 - k; k++) {
		int in = inset[r][k];
		fill(x0 + in, y0 + k, x1 - in, y0 + k, c);
		if (y1 - k != y0 + k) fill(x0 + in, y1 - k, x1 - in, y1 - k, c);
	}
	if (y0 + 3 <= y1 - 3) fill(x0, y0 + 3, x1, y1 - 3, c);
}

/* faint diagonal lines, like the empty part of the storage bar (x0 even, x1 odd) */
void hatch(int x0, int y0, int x1, int y1, int c_bg, int c_line) {
	c_bg += ink_ofs; c_line += ink_ofs;
	for (int y = y0; y <= y1; y++) {
		u16 *p = &vpage[(y * 240 + x0) >> 1];
		for (int x = x0; x < x1; x += 2) {
			int a = ((x + y) & 3) ? c_bg : c_line, b = ((x + 1 + y) & 3) ? c_bg : c_line;
			*p++ = a | (b << 8);
		}
	}
}

static inline int glyph(char ch) {
	int i = (u8)ch - 32;
	return (i < 0 || i > 95) ? 0 : i;
}

int text_w(const char *s, int bold) {
	const u8 *adv = bold ? font_bold_adv : font_adv;
	int w = 0;
	while (*s) w += adv[glyph(*s++)];
	return w;
}

/* Draw text with its 8 px line box at (x, y); pixels outside cx0..cx1 are
   skipped (used for scrolling titles). Returns the x after the text. */
int text_clip(int x, int y, const char *s, int c, int bold, int cx0, int cx1) {
	const u8 *adv = bold ? font_bold_adv : font_adv;
	const u16 *rows = bold ? font_bold_rows : font_rows;
	if (cx0 < 0) cx0 = 0;
	if (cx1 > 239) cx1 = 239;
	c = (c + ink_ofs) & 0xFF;
	for (; *s; s++) {
		int g = glyph(*s);
		if (x + 12 > cx0 && x <= cx1) {
			int inside = x >= cx0 && x + 11 <= cx1;
			const u16 *gr = &rows[g * 10];
			for (int r = 0; r < 10; r++) {
				int yy = y + r;
				u32 b = gr[r];
				if (!b || (unsigned)yy >= 160) continue;
				u8 *line = (u8 *)vpage + yy * 240;
				for (int xx = x; b; xx++, b >>= 1) {
					if (!(b & 1) || (!inside && (xx < cx0 || xx > cx1))) continue;
					volatile u16 *w = (volatile u16 *)(line + (xx & ~1));
					*w = (xx & 1) ? (u16)((*w & 0x00FF) | (c << 8)) : (u16)((*w & 0xFF00) | c);
				}
			}
		}
		x += adv[g];
	}
	return x;
}

/* ---------------------------------------------------------------- 4bpp tile canvas */
static inline void tc_put(TileCanvas *t, int x, int y, int c) {
	if ((unsigned)x >= (unsigned)(t->tw * 8) || (unsigned)y >= (unsigned)(t->th * 8)) return;
	u8 *b = t->buf + (((y >> 3) * t->tw + (x >> 3)) << 5) + ((y & 7) << 2) + ((x & 7) >> 1);
	*b = (x & 1) ? (u8)((*b & 0x0F) | (c << 4)) : (u8)((*b & 0xF0) | c);
}

void tc_fill(TileCanvas *t, int x0, int y0, int x1, int y1, int c) {
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > t->tw * 8 - 1) x1 = t->tw * 8 - 1;
	if (y1 > t->th * 8 - 1) y1 = t->th * 8 - 1;
	u32 w = (c & 15) * 0x11111111u;
	for (int y = y0; y <= y1; y++) {
		int x = x0;
		while (x <= x1) {
			if (!(x & 7) && x + 7 <= x1) {   /* a whole tile row at once */
				*(u32 *)(t->buf + (((y >> 3) * t->tw + (x >> 3)) << 5) + ((y & 7) << 2)) = w;
				x += 8;
			} else tc_put(t, x++, y, c);
		}
	}
}

void tc_rbox(TileCanvas *t, int x0, int y0, int x1, int y1, int r, int c) {
	static const u8 inset[5][3] = { {0,0,0}, {1,0,0}, {1,0,0}, {2,1,0}, {2,1,1} };
	for (int k = 0; k < 3 && y0 + k <= y1 - k; k++) {
		int in = inset[r][k];
		tc_fill(t, x0 + in, y0 + k, x1 - in, y0 + k, c);
		if (y1 - k != y0 + k) tc_fill(t, x0 + in, y1 - k, x1 - in, y1 - k, c);
	}
	if (y0 + 3 <= y1 - 3) tc_fill(t, x0, y0 + 3, x1, y1 - 3, c);
}

/* text with its 8 px line box at (x, y), clipped at x = cx1 */
int tc_text(TileCanvas *t, int x, int y, const char *s, int c, int bold, int cx1) {
	const u8 *adv = bold ? font_bold_adv : font_adv;
	const u16 *rows = bold ? font_bold_rows : font_rows;
	for (; *s; s++) {
		int g = glyph(*s);
		for (int r = 0; r < 10; r++) {
			u32 b = rows[g * 10 + r];
			for (int xx = x; b; xx++, b >>= 1)
				if ((b & 1) && xx <= cx1) tc_put(t, xx, y + r, c);
		}
		x += adv[g];
	}
	return x;
}
