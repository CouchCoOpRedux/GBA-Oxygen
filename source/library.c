/*
 * Oxygen - Library tab
 *
 * Dotted background, tab bar, a life-size cartridge in the middle and dimmed
 * carts either side that shrink and grow as you scroll.
 *
 * How the screen is built (mode 0):
 *   BG0  menu chrome (tab bar, button bar)         4bpp, priority 0
 *   BG1  center cartridge, full resolution          8bpp, priority 1
 *   BG2  dotted background + cart shadow            4bpp, priority 3
 *   OBJ  side carts: half-size art, affine-scaled   8bpp, priority 2
 *
 * While carts move, the center cart is handed to a sprite too, so all carts
 * can shrink/grow together. The new center cart stays a sprite (its half-size
 * art at 2x) while you keep scrolling; once you stop for a moment its
 * full-resolution art is loaded into BG1 and the sprite goes away. Holding
 * Left / Right scrolls faster the longer you hold, and a press during a move
 * is kept for when it ends.
 *
 * Controls: Left / Right scroll the library (hold to keep scrolling).
 *           A on a game that isn't on the cart asks, then writes it to NOR clean.
 *           Select opens the options menu for the cart in the middle (libui.c).
 *           Start opens Settings. L goes to Installed, R to the Browser.
 *
 * Every cart also floats: it rises 1 px for about a second, then settles
 * back, each on its own timing. The shadow under the center cart stays put.
 */
#include <gba_base.h>
#include "common.h"
#include "libui.h"
int libui_take_reopen(void);

/* ---------------------------------------------------------------- layout */
#define CART_X      20      /* top-left of the center cart on screen */
#define CART_Y      15
#define CY_FX       ((77 << 8) + 128)   /* vertical center of a cart, 8.8 fixed */
#define X_CENTER    120
#define X_LEFT      22
#define X_RIGHT     218
#define X_OFF_LEFT  (-80)
#define X_OFF_RIGHT 320
#define M_CENTER    512     /* display scale of half-size art, 8.8 (2.0 = life size) */
#define M_SIDE      256     /* 1.0 = half of life size, drawn 1:1 */
#define M_OFF       256
#define BRIGHT_SIDE 9       /* 0..16 */
#define MAX_ANIM    32

/* char / screen blocks */
#define CB_CART  0          /* BG1 8bpp cart tiles at 0x06000000 */
#define CB_UI    2          /* BG0 tiles at 0x06008000 */
#define CB_BG    3          /* BG2 tiles at 0x0600C000 */
#define SB_BG    28
#define SB_UI    30
#define SB_CART  31

/* ---------------------------------------------------------------- state */
typedef struct {
	int game;       /* index into games[], -1 = unused */
	int x_fx;       /* center x, 8.8 */
	int m;          /* scale, 8.8 */
	int bright;     /* 0..16 */
	int from_x, to_x, from_m, to_m, from_b, to_b;
} Cart;

static Cart slot[4];        /* one per OBJ VRAM / palette slot */
static int  order[4];       /* draw order, front first */
static u16  oam[128 * 4] EWRAM_BSS;
static int  cur = -1;       /* game in the middle, -1 = the Library is empty */
static int  pos = 0;        /* its place in lib_list */
u8  lib_list[GAME_COUNT];
int lib_n;
u8 lib_own[GAME_COUNT];     /* added on its own, not only as part of a folder */
static u16 added_seq[GAME_COUNT] __attribute__((section(".sbss")));   /* for "Recent" order */
static u16 next_seq = 1;
static u16 slot_pal[4][HALF_PAL_COUNT] EWRAM_BSS;
static u16 center_pal[CART_PAL_COUNT] EWRAM_BSS;
static int prefetch_step;
static int center_sprite = -1;   /* slot showing the center cart while BG1 isn't loaded with it */
static int idle_frames, streak, queued;
#define SETTLE_FRAMES 5          /* still this long, then the full-resolution center loads */
static int  anim = -1;      /* frame of the running move, -1 = idle */
static int  anim_dir;
static int  center_slot, left_slot, right_slot, enter_slot, exit_slot;
static u8   band_buf[8 * 200] EWRAM_BSS;
static u8   band_tiles[25 * 64] EWRAM_BSS;
static int  marquee, marquee_timer, marquee_phase;
static int  band_dirty;

static const int speed_frames[3] = { 12, 18, 26 };   /* Fast, Normal, Slow */
#define speed cfg.speed
static int anim_frames;
static u8  ease[MAX_ANIM + 1];
static u16 bg1_vofs;

/* ease-out cubic over n frames, 0..255 */
static void build_ease(int n) {
	anim_frames = n;
	int n3 = n * n * n;
	for (int t = 0; t <= n; t++) {
		int u = n - t;
		ease[t] = 255 - (255 * u * u * u) / n3;
	}
}

/* game k places from the middle of the carousel */
static int at(int k) { return lib_n ? lib_list[((pos + k) % lib_n + lib_n) % lib_n] : -1; }

/* ---------------------------------------------------------------- loading */
static void load_slot(int s, int game) {
	slot[s].game = game;
	if (game < 0) return;
	dma_copy32((void *)(OBJ_VRAM + s * 8192), games[game].half[s], HALF_BYTES);
	game_half((void *)(OBJ_VRAM + s * 8192), 62 * s, game, slot_pal[s]);
}

static void write_slot_palette(int s) {
	const u16 *p = slot_pal[s];
	int b = slot[s].bright;
	volatile u16 *dst = OBJPAL + 1 + 62 * s;
	for (int i = 0; i < HALF_PAL_COUNT; i++) {
		u16 c = p[i];
		int r = (c & 31) * b >> 4, g = ((c >> 5) & 31) * b >> 4, bl = ((c >> 10) & 31) * b >> 4;
		dst[i] = r | (g << 5) | (bl << 10);
	}
}

static void show_buttons(int game) {
	if (game < 0) {   /* empty Library: the tab bar, and a button bar with nothing on it */
		dma_copy32((void *)(VRAM_ADDR + SB_UI * 2048), ui_maps[1], 640 * 2);
		volatile u16 *m = (volatile u16 *)(VRAM_ADDR + SB_UI * 2048);
		for (int c = 0; c < 30; c++) { m[18 * 32 + c] = ui_maps[1][18 * 32 + 6]; m[19 * 32 + c] = ui_maps[1][19 * 32 + 6]; }
		corners_map();
		return;
	}
	dma_copy32((void *)(VRAM_ADDR + SB_UI * 2048), ui_maps[installed_flag[game] ? 0 : 1], 640 * 2);
	corners_map();
}

static void load_center(int game) {
	if (game < 0) return;
	dma_copy32((void *)(VRAM_ADDR + 64), games[game].tiles, CART_TILES * 64);
	game_center(game, center_pal);
	for (int i = 0; i < CART_PAL_COUNT; i++) BGPAL[1 + i] = center_pal[i];
	marquee = 0; marquee_timer = 0; marquee_phase = 0; band_dirty = 1;
}

/* ---------------------------------------------------------------- title on the cart */
static void build_band(void) {
	if (cur < 0) return;
	game_strip(cur);
	const Game *g = &games[cur];
	for (int i = 0; i < 8 * 200; i++) band_buf[i] = g->band[i];
	int room = TITLE_X1 - TITLE_X0;
	int w = g->strip_w;
	int x0 = (w <= room) ? TITLE_X0 + (room - w) / 2 : TITLE_X0 - marquee;
	for (int y = 0; y < g->strip_h && y < 8; y++) {
		for (int x = 0; x < w; x++) {
			u8 v = g->strip[y * w + x];
			int X = x0 + x;
			if (!v || X < TITLE_X0 || X > TITLE_X1) continue;
			if (band_buf[y * 200 + X]) band_buf[y * 200 + X] = v;
		}
	}
	/* rows -> 25 8bpp tiles */
	for (int t = 0; t < 25; t++)
		for (int y = 0; y < 8; y++)
			for (int x = 0; x < 8; x++)
				band_tiles[t * 64 + y * 8 + x] = band_buf[y * 200 + t * 8 + x];
}

static void step_marquee(void) {
	if (cur < 0) return;
	const Game *g = &games[cur];
	int over = g->strip_w - (TITLE_X1 - TITLE_X0) - 1;
	if (over <= 0) return;
	marquee_timer++;
	switch (marquee_phase) {
	case 0: if (marquee_timer > 90) { marquee_phase = 1; marquee_timer = 0; } break;
	case 1: if (marquee_timer >= 4) { marquee_timer = 0; if (++marquee >= over) marquee_phase = 2; band_dirty = 1; } break;
	case 2: if (marquee_timer > 90) { marquee_phase = 3; marquee_timer = 0; } break;
	case 3: if (marquee_timer >= 4) { marquee_timer = 0; if (--marquee <= 0) { marquee_phase = 0; } band_dirty = 1; } break;
	}
}

/* ---------------------------------------------------------------- sprites */
static void hide_all(void) {
	for (int i = 0; i < 128; i++) { oam[i * 4] = 0x0200; oam[i * 4 + 1] = 0; oam[i * 4 + 2] = 0; }
}

/* A sprite's x is 9 bits: anything from 256 up reads as negative, so park
   sprites that are fully off-screen instead of letting them wrap around. */
static int put_sprite(int oam_index, int x, int y, u16 a0, u16 a1, u16 a2, int box) {
	u16 *o = &oam[oam_index * 4];
	if (x >= 240 || x <= -box || y >= 160 || y <= -box) { o[0] = 0x0200; return 0; }
	o[0] = (y & 0xFF) | a0;
	o[1] = (x & 0x1FF) | a1;
	o[2] = a2;
	return 1;
}

/* Full cart: both 64x64 halves as double-size affine sprites (used while a cart
   grows or shrinks). The right half is placed exactly 64 art pixels after the
   left (rounded down) so the halves always meet without a gap. */
static int place_full(int n, int s) {
	Cart *c = &slot[s];
	int m = c->m;
	int pa = (256 << 8) / m;
	oam[(4 * s + 0) * 4 + 3] = pa;
	oam[(4 * s + 1) * 4 + 3] = 0;
	oam[(4 * s + 2) * 4 + 3] = 0;
	oam[(4 * s + 3) * 4 + 3] = pa;
	int sx = c->x_fx - 32 * m;                        /* left half center, 8.8 */
	int sy = CY_FX + (m >> 1) - (up(c->game) << 8);   /* +0.5 px art offset, float */
	int xl = (sx >> 8) - 64, y = ((sy + 128) >> 8) - 64;   /* double-size box is 128x128; round y so the
	                                                          art lines up with the BG1 cart at 2x */
	int xr = xl + ((64 * m) >> 8);
	const u16 a0 = (1 << 8) | (1 << 9) | (1 << 13), a1 = (s << 9) | (3 << 14);
	n += put_sprite(n, xl, y, a0, a1, (s * 256) | (2 << 10), 128);
	n += put_sprite(n, xr, y, a0, a1, (s * 256 + 128) | (2 << 10), 128);
	return n;
}

/* Side cart: only its outer half can ever show past the center cart, so draw
   just that half as a plain 1:1 sprite. This keeps the per-scanline sprite
   budget (1210 cycles) within limits while two carts animate. */
static int place_outer(int n, int s) {
	Cart *c = &slot[s];
	int cx = c->x_fx >> 8, y = ((CY_FX + 128) >> 8) - 32 - up(c->game);
	int left = cx < X_CENTER;
	int x = left ? cx - 64 : cx;
	return n + put_sprite(n, x, y, 1 << 13, 3 << 14, (s * 256 + (left ? 0 : 128)) | (2 << 10), 64);
}

static void build_oam(void) {
	hide_all();
	int n = 0;
	int grow = (anim < 0) ? -1 : (anim_dir > 0 ? right_slot : left_slot);
	for (int i = 0; i < 4; i++) {
		int s = order[i];
		if (s < 0 || slot[s].game < 0) continue;
		if ((anim >= 0 && (s == grow || s == center_slot)) || s == center_sprite) n = place_full(n, s);
		else n = place_outer(n, s);
	}
}

/* ---------------------------------------------------------------- moves */
static int free_slot(void) {
	for (int s = 0; s < 4; s++)
		if (s != left_slot && s != right_slot && s != center_slot && s != enter_slot && s != center_sprite) return s;
	return -1;
}

static void set_static(void) {
	if (lib_n < 2) {   /* one cart (or none): nothing either side */
		for (int s = 0; s < 4; s++) slot[s].game = -1;
		order[0] = order[1] = order[2] = order[3] = -1;
		return;
	}
	slot[left_slot].x_fx = X_LEFT << 8;  slot[left_slot].m = M_SIDE;  slot[left_slot].bright = BRIGHT_SIDE;
	slot[right_slot].x_fx = X_RIGHT << 8; slot[right_slot].m = M_SIDE; slot[right_slot].bright = BRIGHT_SIDE;
	for (int s = 0; s < 4; s++) if (s != left_slot && s != right_slot && s != center_sprite) slot[s].game = -1;
	order[0] = center_sprite; order[1] = left_slot; order[2] = right_slot; order[3] = -1;
	if (center_sprite >= 0) {
		slot[center_sprite].x_fx = X_CENTER << 8; slot[center_sprite].m = M_CENTER; slot[center_sprite].bright = 16;
		write_slot_palette(center_sprite);
	}
	write_slot_palette(left_slot);
	write_slot_palette(right_slot);
}

static void tween(int s, int fx, int tx, int fm, int tm, int fb, int tb) {
	slot[s].from_x = fx << 8; slot[s].to_x = tx << 8;
	slot[s].from_m = fm; slot[s].to_m = tm;
	slot[s].from_b = fb; slot[s].to_b = tb;
}

static void start_move(int dir) {
	anim_dir = dir;
	enter_slot = -1;
	if (center_sprite >= 0) { center_slot = center_sprite; center_sprite = -1; }   /* already showing */
	else { center_slot = -1; center_slot = free_slot(); load_slot(center_slot, cur); }
	enter_slot = free_slot();
	/* the longer Left / Right is held, the quicker each step: down to 6 frames */
	int n = speed_frames[speed] - streak * 3;
	build_ease(n < 6 ? 6 : n);
	if (dir > 0) {   /* center -> left, right -> center, left exits, new enters on the right */
		load_slot(enter_slot, at(2));
		tween(center_slot, X_CENTER, X_LEFT, M_CENTER, M_SIDE, 16, BRIGHT_SIDE);
		tween(right_slot, X_RIGHT, X_CENTER, M_SIDE, M_CENTER, BRIGHT_SIDE, 16);
		tween(left_slot, X_LEFT, X_OFF_LEFT, M_SIDE, M_OFF, BRIGHT_SIDE, 4);
		tween(enter_slot, X_OFF_RIGHT, X_RIGHT, M_OFF, M_SIDE, 4, BRIGHT_SIDE);
		order[0] = right_slot; order[1] = center_slot; order[2] = left_slot; order[3] = enter_slot;
		exit_slot = left_slot;
	} else {
		load_slot(enter_slot, at(-2));
		tween(center_slot, X_CENTER, X_RIGHT, M_CENTER, M_SIDE, 16, BRIGHT_SIDE);
		tween(left_slot, X_LEFT, X_CENTER, M_SIDE, M_CENTER, BRIGHT_SIDE, 16);
		tween(right_slot, X_RIGHT, X_OFF_RIGHT, M_SIDE, M_OFF, BRIGHT_SIDE, 4);
		tween(enter_slot, X_OFF_LEFT, X_LEFT, M_OFF, M_SIDE, 4, BRIGHT_SIDE);
		order[0] = left_slot; order[1] = center_slot; order[2] = right_slot; order[3] = enter_slot;
		exit_slot = right_slot;
	}
	anim = 0;
}

static void step_move(void) {
	int e = ease[anim];
	for (int s = 0; s < 4; s++) {
		if (slot[s].game < 0) continue;
		Cart *c = &slot[s];
		c->x_fx = c->from_x + (((c->to_x - c->from_x) * e) >> 8);
		c->m = c->from_m + (((c->to_m - c->from_m) * e) >> 8);
		c->bright = c->from_b + (((c->to_b - c->from_b) * e) >> 8);
	}
}

static void finish_move(void) {
	prefetch_step = 0;
	int new_cur = at(anim_dir);
	pos = ((pos + anim_dir) % lib_n + lib_n) % lib_n;
	int grown = (anim_dir > 0) ? right_slot : left_slot;
	if (anim_dir > 0) { left_slot = center_slot; right_slot = enter_slot; }
	else              { right_slot = center_slot; left_slot = enter_slot; }
	slot[exit_slot].game = -1;
	center_slot = -1; enter_slot = -1; exit_slot = -1;
	center_sprite = grown;   /* stays a sprite until the scrolling stops */
	cur = new_cur;
	show_buttons(cur);
	set_static();
	anim = -1;
	idle_frames = 0;
}

/* ---------------------------------------------------------------- tab entry points */
static u16 disp;

void lib_enter(void) {
	/* palettes */
	theme_build();
	theme_load_library();
	lib_sort();
	OBJPAL[0] = 0;

	/* BG2: dots + shadow */
	dma_copy32((void *)(VRAM_ADDR + CB_BG * 0x4000), bg_tiles, sizeof(bg_tiles));
	dma_copy32((void *)(VRAM_ADDR + SB_BG * 2048), bg_map, 640 * 2);
	/* BG0: chrome tiles */
	dma_copy32((void *)(VRAM_ADDR + CB_UI * 0x4000), ui_tiles, sizeof(ui_tiles));
	/* BG1: cart map (25 x 16 tiles at map origin, scrolled into place) */
	{
		volatile u16 *map = (volatile u16 *)(VRAM_ADDR + SB_CART * 2048);
		for (int i = 0; i < 1024; i++) map[i] = 0;
		for (int r = 0; r < 16; r++)
			for (int c = 0; c < 25; c++) map[r * 32 + c] = 1 + r * 25 + c;
		volatile u32 *t0 = (volatile u32 *)VRAM_ADDR;   /* tile 0 stays empty */
		for (int i = 0; i < 16; i++) t0[i] = 0;
	}

	BGCNT(0) = 0 | (CB_UI << 2) | (SB_UI << 8);
	BGCNT(1) = 1 | (CB_CART << 2) | (1 << 7) | (SB_CART << 8);
	BGCNT(2) = 3 | (CB_BG << 2) | (SB_BG << 8);
	BGHOFS(1) = (u16)(-CART_X) & 0x1FF;
	BGHOFS(0) = 0; BGVOFS(0) = 0; BGHOFS(2) = 0; BGVOFS(2) = 0;
	libui_setup();      /* menu layer (BG3) + date and clock tiles */
	libui_leave_empty();
	build_ease(speed_frames[speed]);
	bg1_vofs = (u16)(-(CART_Y - up(cur))) & 0x1FF;
	BGVOFS(1) = bg1_vofs;

	anim = -1;
	center_sprite = -1; streak = 0; queued = 0;
	for (int s = 0; s < 4; s++) slot[s].game = -1;
	if (lib_n && (cur < 0 || !lib_has(cur))) { pos = 0; cur = lib_list[0]; }
	if (!lib_n) cur = -1;
	load_center(cur);
	show_buttons(cur);
	left_slot = 0; right_slot = 1; center_slot = -1; enter_slot = -1;
	if (lib_n >= 2) { load_slot(left_slot, at(-1)); load_slot(right_slot, at(1)); }
	set_static();
	prefetch_step = 0;
	build_band();
	dma_copy32((void *)(VRAM_ADDR + (1 + 2 * 25) * 64), band_tiles, sizeof(band_tiles));
	band_dirty = 0;
	build_oam();
	dma_copy32((void *)OAM_ADDR, oam, sizeof(oam));
	{ int r = libui_take_reopen(); if (r >= 0) libui_open(cur, r); }

	disp = DCNT_OBJ_1D | DCNT_BG0 | DCNT_BG2 | DCNT_OBJ | (cur >= 0 ? DCNT_BG1 : 0);
	DISPCNT = disp;
	if (cur < 0) libui_empty();
}

int lib_cur_game(void) { return cur; }

int lib_has(int game) {
	for (int i = 0; i < lib_n; i++) if (lib_list[i] == game) return 1;
	return 0;
}

void lib_add(int game) {
	if (lib_has(game) || lib_n >= GAME_COUNT) return;
	lib_list[lib_n++] = game;
	added_seq[game] = next_seq++;
}

void lib_remove(int game) {
	int n = 0;
	lib_own[game] = 0;
	for (int i = 0; i < lib_n; i++) if (lib_list[i] != game) lib_list[n++] = lib_list[i];
	lib_n = n;
	if (pos >= lib_n) pos = 0;
	if (cur == game) cur = lib_n ? lib_list[pos] : -1;
}

static int title_cmp(int a, int b) {
	const char *x = games[a].title, *y = games[b].title;
	while (*x && *x == *y) { x++; y++; }
	return (u8)*x - (u8)*y;
}

/* Settings > Library order: A to Z, most recently added first, or colored shells first */
void lib_sort(void) {
	for (int i = 1; i < lib_n; i++)
		for (int j = i; j > 0; j--) {
			int a = lib_list[j - 1], b = lib_list[j], swap;
			if (cfg.order == 1) swap = added_seq[a] < added_seq[b];
			else if (cfg.order == 2) {
				int ca = games[a].theme_slot < 0, cb = games[b].theme_slot < 0;
				swap = ca != cb ? cb : title_cmp(a, b) > 0;
			} else swap = title_cmp(a, b) > 0;
			if (!swap) break;
			lib_list[j - 1] = b; lib_list[j] = a;
		}
	pos = 0;
	for (int i = 0; i < lib_n; i++) if (lib_list[i] == cur) pos = i;
	cur = lib_n ? lib_list[pos] : -1;
}
void lib_refresh_buttons(void) { show_buttons(cur); }

/* Cart color changed in the Select menu: redraw that game's carts on screen in the new shell */
void lib_recolor(int g) {
	if (g == cur) load_center(cur);
	for (int s = 0; s < 4; s++) if (slot[s].game == g) { load_slot(s, g); write_slot_palette(s); }
}

/* the list changed (a game was removed): keep the place, then rebuild the screen */
void lib_list_changed(void) {
	if (pos >= lib_n) pos = lib_n ? lib_n - 1 : 0;
	cur = at(0);
	switch_tab_refresh();
}

/* vblank: push everything prepared last frame */
void lib_vblank(void) {
	dma_copy32((void *)OAM_ADDR, oam, sizeof(oam));
	libui_vblank();
	if (anim >= 0) for (int s = 0; s < 4; s++) if (slot[s].game >= 0) write_slot_palette(s);
	DISPCNT = disp | (libui_layer_on() ? DCNT_BG3 : 0);
	BGVOFS(1) = bg1_vofs;
	if (band_dirty && anim < 0) {
		dma_copy32((void *)(VRAM_ADDR + (1 + 2 * 25) * 64), band_tiles, sizeof(band_tiles));
		band_dirty = 0;
	}
}

/* game logic for the next frame */
static const char *start_err;   /* a launch from here that couldn't start: said when the Library is back */
void lib_update(u16 keys, u16 pressed) {
	libui_corners();
	if (start_err) { libui_note(cur, "Play", "Couldn't start it:", start_err); start_err = 0; }
	if (libui_menu_open()) {            /* the menu has the buttons; carts keep floating */
		libui_update(keys, pressed);
		keys = pressed = 0;
	} else if ((pressed & K_START) && anim < 0) {
		settings_open(TAB_LIBRARY);
		return;
	} else if (cur < 0) {                 /* empty: only the tabs */
		if (pressed & K_L) { switch_tab(TAB_INSTALLED); return; }
		if (pressed & K_R) { switch_tab(TAB_BROWSER); return; }
		return;
	} else if ((pressed & K_A) && anim < 0) {
		if (installed_flag[cur] && game_nor(cur) >= 0) { launch_play(cur, game_nor(cur), 0); return; }   /* the cart flies, then the game starts */
		else libui_install(cur);
		keys = pressed = 0;
	} else if ((pressed & K_SELECT) && anim < 0) {
		libui_open(cur, 0);
		keys = pressed = 0;
	}
	if (anim >= 0 && lib_n >= 2) {            /* a press during a move is kept for when it ends */
		if (pressed & K_RIGHT) queued = 1;
		else if (pressed & K_LEFT) queued = -1;
	}
	if (anim < 0) {
		if (pressed & K_L) { switch_tab(TAB_INSTALLED); return; }
		if (pressed & K_R) { switch_tab(TAB_BROWSER); return; }
		int dir = lib_n < 2 ? 0 : (keys & K_RIGHT) ? 1 : (keys & K_LEFT) ? -1 : queued;
		if (dir) {
			int held = (keys & (dir > 0 ? K_RIGHT : K_LEFT)) && !(pressed & (dir > 0 ? K_RIGHT : K_LEFT));
			streak = held ? streak + 1 : 0;
			queued = 0;
			start_move(dir);
		} else streak = 0;
	}
	if (anim >= 0) {
		if (anim == 0) disp &= ~DCNT_BG1;          /* hand the center cart to a sprite */
		step_move();
		if (++anim > anim_frames) finish_move();
	} else if (center_sprite >= 0) {
		/* scrolling has stopped: load the full-resolution cart into BG1 (hidden), then swap */
		if (++idle_frames >= SETTLE_FRAMES && !(keys & (K_LEFT | K_RIGHT))) {
			load_center(cur);
			build_band();
			dma_copy32((void *)(VRAM_ADDR + (1 + 2 * 25) * 64), band_tiles, sizeof(band_tiles));
			band_dirty = 0;
			slot[center_sprite].game = -1;
			center_sprite = -1;
			set_static();
			disp |= DCNT_BG1;
			prefetch_step = 0;
		}
	} else {
		step_marquee();
		if (band_dirty) build_band();
		/* while nothing moves, get the next carts' labels ready (one per 20 frames) */
		if (!libui_menu_open() && lib_n >= 3 && prefetch_step < 4 && (tick % 20) == 0) {
			static const s8 ahead[4] = { 2, -2, 3, -3 };
			game_prefetch(at(ahead[prefetch_step++]));
		}
	}
	bg1_vofs = (u16)(-(CART_Y - up(cur))) & 0x1FF;
	build_oam();
}

/* ---------------------------------------------------------------- Play from Installed
   Every start from a menu (Library or Installed) plays it. The game's full cart rises from the bottom of the screen and slows into place, holds
   still for a moment so you see what you're playing, then shoots out the top (speeding
   up) as the screen fades to white (most games start on white), and the game starts. The cart is BG1 as in the Library, on a 256 x 512 map (SB 30-31) so it
   can leave the screen at either end without wrapping back in. */
static int la_game, la_nor, la_hard, la_t, la_y, la_from;
#define LA_UP    26     /* frames to rise, slowing into place */
#define LA_HOLD  25     /* frames it holds still (about 0.4 s) */
#define LA_OUT   12     /* frames to shoot out, speeding up */
#define LA_WHITE 10     /* frames to fade to white (the end of shooting out, and a little after) */

void launch_play(int game, int nor_index, int hard) {
	la_game = game; la_nor = nor_index; la_hard = hard;
	la_from = tab_now();   /* if the game can't start, back to where it was started from */
	switch_tab(SCREEN_LAUNCH);
}

static void la_place(void) { BGVOFS(1) = (u16)(-la_y) & 0x1FF; }

void launch_enter(void) {
	theme_build();
	theme_load_library();
	BGPAL[0] = pal4[C_BG];
	volatile u16 *map = (volatile u16 *)(VRAM_ADDR + 30 * 2048);   /* SB 30 and 31: 32 x 64 tiles */
	for (int i = 0; i < 2048; i++) map[i] = 0;
	for (int r = 0; r < 16; r++)
		for (int c = 0; c < 25; c++) map[r * 32 + c] = 1 + r * 25 + c;
	volatile u32 *t0 = (volatile u32 *)VRAM_ADDR;
	for (int i = 0; i < 16; i++) t0[i] = 0;
	int keep = cur;   /* the Library's own center cart is loaded again when it opens */
	cur = la_game;
	load_center(cur);
	marquee = 0;
	build_band();
	dma_copy32((void *)(VRAM_ADDR + (1 + 2 * 25) * 64), band_tiles, sizeof(band_tiles));
	cur = keep;
	BGCNT(1) = 1 | (CB_CART << 2) | (1 << 7) | (30 << 8) | (2 << 14);   /* 256 x 512 */
	BGHOFS(1) = (u16)(-CART_X) & 0x1FF;
	la_t = 0; la_y = 160;
	la_place();
	DISPCNT = DCNT_BG1;

}

void launch_vblank(void) { la_place(); }

/* 0..256 of the way, easing out (fast, then slow) or in (slow, then fast) */
static int ease_out(int t, int n) { int u = 256 - t * 256 / n; return 256 - u * u / 256 * u / 256; }
static int ease_in(int t, int n) { int u = t * 256 / n; return u * u / 256 * u / 256; }

void launch_update(u16 keys, u16 pressed) {
	(void)keys; (void)pressed;
	int t = la_t++;
	if (t < LA_UP) la_y = 160 + (CART_Y - 160) * ease_out(t + 1, LA_UP) / 256;
	else if (t < LA_UP + LA_HOLD) la_y = CART_Y;
	else if (t < LA_UP + LA_HOLD + LA_OUT) la_y = CART_Y + (-150 - CART_Y) * ease_in(t - LA_UP - LA_HOLD + 1, LA_OUT) / 256;
	else la_y = -150;
	int w0 = LA_UP + LA_HOLD + LA_OUT - LA_WHITE / 2;   /* the white starts while it flies out */
	if (t >= w0) white_fade = (t - w0 + 1) * 16 / LA_WHITE > 16 ? 16 : (t - w0 + 1) * 16 / LA_WHITE;
	if (t >= w0 + LA_WHITE + 2) {   /* white: start it (this doesn't come back if it can) */
		const char *err = game_start(la_nor, la_hard);
		white_fade = 0;
		if (la_from == TAB_LIBRARY) { start_err = err; switch_tab(TAB_LIBRARY); }
		else { inst_message(err); switch_tab(TAB_INSTALLED); }
	}
}
