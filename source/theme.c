/*
 * Themes: every palette is built here at runtime from the current theme and
 * accent, so Settings changes apply to all screens at once.
 *
 * Bitmap screens (mode 4) use pal4: 0..127 the normal colors, 128..255 the
 * same colors dimmed (shown behind a dialog by swapping the halves).
 * The tiled Library screen takes the same colors into its 4bpp banks.
 */
#include "common.h"

Config cfg = { 0, 0, 0, 1, 1, 0, 0, 0 };   /* Dusk, Ice, cart colors, Normal, float on, A to Z, backup on boot, Rumble */
u16 pal4[256] __attribute__((section(".sbss")));

static const u32 themes[3][9] = {
	/*  bg        bar       line      ink       muted     theme bar colors for grey carts        */
	{ 0x1E2246, 0x161937, 0x2E3266, 0xFFF4DC, 0xB9B4D9, 0x7FDCE3, 0xB9B4D9, 0x8FD6A0, 0xFF9E8A },  /* Dusk */
	{ 0xF4E9D8, 0xE8D8BE, 0xCDB894, 0x2A2340, 0x5E5370, 0x3F8F9B, 0x7A6BA8, 0x4E9A5E, 0xC8553F },  /* Daybreak */
	{ 0x173B3A, 0x102C2B, 0x2A5755, 0xEFFFF6, 0xA9D4C8, 0xFFD27A, 0xC6B8F2, 0x9EE6B8, 0xFF9E8A },  /* Mint */
};
static const u32 accents[4] = { 0xA8CCF5, 0xFFB347, 0xFF8C7A, 0x7FDCE3 };   /* Ice, Sun, Coral, Teal */
const char *const theme_names[3] = { "Dusk", "Daybreak", "Mint" };
const char *const accent_names[4] = { "Ice", "Sun", "Coral", "Teal" };

static u16 c15(u32 rgb) { return ((rgb >> 19) & 31) | (((rgb >> 11) & 31) << 5) | (((rgb >> 3) & 31) << 10); }

/* a + (b - a) * t / 256, per channel */
u16 mix15(u16 a, u16 b, int t) {
	int r = ((a & 31) * (256 - t) + (b & 31) * t) >> 8;
	int g = (((a >> 5) & 31) * (256 - t) + ((b >> 5) & 31) * t) >> 8;
	int bl = (((a >> 10) & 31) * (256 - t) + ((b >> 10) & 31) * t) >> 8;
	return r | (g << 5) | (bl << 10);
}

/* storage-bar color for a game: its shell color, or a theme color for grey carts */
u16 theme_game_color(int g) {
	const u32 *t = themes[cfg.theme];
	if (games[g].theme_slot < 0 && cfg.bars == 0) return games[g].shell;
	int slot = games[g].theme_slot >= 0 ? games[g].theme_slot : g % 4;
	return c15(t[5 + slot]);
}

void theme_build(void) {
	const u32 *t = themes[cfg.theme];
	u16 bg = c15(t[0]), bar = c15(t[1]), line = c15(t[2]), ink = c15(t[3]), muted = c15(t[4]);
	u16 acc = c15(accents[cfg.accent]), navy = c15(0x1E2246), black = 0;
	for (int i = 0; i < 128; i++) pal4[i] = 0;
	pal4[C_BG] = bg;
	pal4[C_DOT] = mix15(bg, ink, 18);
	pal4[C_BAR] = bar;
	pal4[C_LINE] = line;
	pal4[C_INK] = ink;
	pal4[C_MUTED] = muted;
	pal4[C_ACC] = acc;
	pal4[C_GREYB] = c15(0xA4A6B0);
	pal4[C_CORAL] = c15(0xFF8C7A);
	pal4[C_TEAL] = c15(t[5]);
	pal4[C_HATCH] = mix15(bar, muted, 46);
	pal4[C_GREEN] = c15(0x7FD98C);
	pal4[C_RED] = c15(0xF0646E);
	pal4[C_NAVY] = navy;
	pal4[C_DEEP] = mix15(bg, black, 128);
	pal4[C_SLIT] = mix15(bg, black, 218);
	pal4[C_STRIPE] = mix15(acc, navy, 64);
	pal4[C_ORANGE] = c15(0xFFA94D);
	pal4[C_SCAN] = ink;
	pal4[C_FAINT] = mix15(line, muted, 60);
	pal4[C_CHIP] = mix15(bg, black, 140);
	pal4[C_STRIPE2] = mix15(c15(0xFF8C7A), navy, 64);
	for (int k = 0; k < 4; k++) {   /* games use the theme's four bar colors */
		u16 c = c15(themes[cfg.theme][5 + k]);
		pal4[16 + 2 * k] = c;
		pal4[17 + 2 * k] = mix15(c, black, 72);
	}
	u16 shade = c15(0x0A0C1E);
	for (int i = 0; i < 128; i++) pal4[128 + i] = mix15(pal4[i], shade, 159);
}

/* bitmap screens: normal colors in the lower half, dimmed in the upper half */
void theme_load_mode4(void) {
	for (int i = 0; i < 256; i++) BGPAL[i] = pal4[i];
}

/* the tiled Library screen */
void theme_load_library(void) {
	BGPAL[0] = pal4[C_BG];
	BGPAL[224 + BGC_DOT] = pal4[C_DOT];
	BGPAL[224 + BGC_SHADOW] = mix15(pal4[C_BG], 0, 90);
	volatile u16 *ui = &BGPAL[240];
	ui[UIC_BAR] = pal4[C_BAR];
	ui[UIC_LINE] = pal4[C_LINE];
	ui[UIC_INK] = pal4[C_INK];
	ui[UIC_MUTED] = pal4[C_MUTED];
	ui[UIC_ACC] = pal4[C_ACC];
	ui[UIC_NAVY] = pal4[C_NAVY];
	ui[UIC_GREYB] = pal4[C_GREYB];
	ui[UIC_CORAL] = pal4[C_CORAL];
	ui[UIC_GREEN] = pal4[C_GREEN];
	ui[UIC_RED] = pal4[C_RED];
}
