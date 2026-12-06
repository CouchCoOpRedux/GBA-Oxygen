/*
 * Oxygen demo - tabs
 *
 * Starts on the Library tab. L and R move between tabs with a short fade to
 * black: Installed <- Library -> Browser. Start opens Settings from any tab.
 * The cheat list, the keyboard and Writing to NOR are screens of their own.
 */
#include <gba_interrupt.h>
#include <gba_systemcalls.h>
#include "common.h"
#include "ui4.h"

u32 tick;
u8 installed_flag[GAME_COUNT];
u8 addon_reset[GAME_COUNT];
u8 save_override[GAME_COUNT];
const char *const save_override_names[SO_COUNT] = { "Auto", "SRAM", "EEPROM 512B", "EEPROM 8K", "Flash 64K", "Flash 128K", "None" };
int screen_dim;
u32 clock_serial;

#define FADE_STEP 3          /* brightness steps per frame (16 = black) */
static int tab = TAB_LIBRARY;
static int next_tab = -1;
static int fade = 16;        /* 16 = black, 0 = normal */
static int fading_out;

int tab_now(void) { return tab; }
void switch_tab(int t) {
	if (t == tab || next_tab >= 0) return;
	next_tab = t;
	fading_out = 1;
}

void switch_tab_refresh(void) {
	if (next_tab >= 0) return;
	next_tab = tab;
	fading_out = 1;
}

int current_tab(void) { return tab; }

static void enter(int t) {
	tab = t;
	screen_dim = 0;
	WININ = 0x3F; WINOUT = 0x3F;
	switch (t) {
	case TAB_LIBRARY: lib_prepare(); lib_enter(); break;
	case TAB_INSTALLED: inst_enter(); break;
	case TAB_BROWSER: browser_enter(); break;
	case SCREEN_CHEATS: cheats_enter(); break;
	case SCREEN_WRITE: write_enter(); break;
	case SCREEN_KEYBOARD: keyboard_enter(); break;
	case SCREEN_SETTINGS: settings_enter(); break;
	case SCREEN_HELP: help_enter(); break;
	case SCREEN_ERASE: erase_enter(); break;
	case SCREEN_CHECK: check_enter(); break;
	case SCREEN_TEXT: text_enter(); break;
	case SCREEN_LAUNCH: launch_enter(); break;
	case SCREEN_SURFACE: surface_enter(); break;
	}
}

static void vblank(void) {
	switch (tab) {
	case TAB_LIBRARY: lib_vblank(); break;
	case TAB_INSTALLED: inst_vblank(); break;
	case TAB_BROWSER: browser_vblank(); break;
	case SCREEN_CHEATS: cheats_vblank(); break;
	case SCREEN_WRITE: write_vblank(); break;
	case SCREEN_KEYBOARD: keyboard_vblank(); break;
	case SCREEN_SETTINGS: settings_vblank(); break;
	case SCREEN_HELP: help_vblank(); break;
	case SCREEN_ERASE: erase_vblank(); break;
	case SCREEN_CHECK: check_vblank(); break;
	case SCREEN_TEXT: text_vblank(); break;
	case SCREEN_LAUNCH: launch_vblank(); break;
	case SCREEN_SURFACE: surface_vblank(); break;
	}
}

static void update(u16 keys, u16 pressed) {
	switch (tab) {
	case TAB_LIBRARY: lib_update(keys, pressed); break;
	case TAB_INSTALLED: inst_update(keys, pressed); break;
	case TAB_BROWSER: browser_update(keys, pressed); break;
	case SCREEN_CHEATS: cheats_update(keys, pressed); break;
	case SCREEN_WRITE: write_update(keys, pressed); break;
	case SCREEN_KEYBOARD: keyboard_update(keys, pressed); break;
	case SCREEN_SETTINGS: settings_update(keys, pressed); break;
	case SCREEN_HELP: help_update(keys, pressed); break;
	case SCREEN_ERASE: erase_update(keys, pressed); break;
	case SCREEN_CHECK: check_update(keys, pressed); break;
	case SCREEN_TEXT: text_update(keys, pressed); break;
	case SCREEN_LAUNCH: launch_update(keys, pressed); break;
	case SCREEN_SURFACE: surface_update(keys, pressed); break;
	}
}

/* Fades darken everything; a menu on the Library darkens all but its own
   layer (BG3). */
int white_fade;
static void set_brightness(void) {
	if (white_fade > 0) { BLDCNT = 0x3F | (2 << 6); BLDY = white_fade; }
	else if (fade > 0) { BLDCNT = 0x3F | (3 << 6); BLDY = fade; }
	else if (screen_dim) { BLDCNT = 0x37 | (3 << 6); BLDY = screen_dim; }
	else BLDY = 0;
}

int safe_mode;
volatile u32 vbl_frames;               /* counted in the VBlank interrupt: real time, even when a frame's drawing runs long */
static void vbl_isr(void) { vbl_frames++; }

int main(void) {
	diag_boot();
	for (int i = 0; i < GAME_COUNT; i++) addon_reset[i] = 1;   /* Write with add-ons: the reset is on unless turned off */
#ifdef STACK_CHECK
	{   /* emulator test only: paint the free IWRAM so the deepest stack use can be read later */
		extern u32 __data_end__[];
		register u32 sp asm("sp");
		for (u32 *p = __data_end__; p < (u32 *)(sp - 64); p++) *p = 0xA5A5A5A5;
	}
#endif
	irqInit();
	irqSet(IRQ_VBLANK, vbl_isr);
	irqEnable(IRQ_VBLANK);
	WAITCNT = 0x4317;                    /* faster cart ROM access + prefetch (cart.iwram.c drops back to
	                                        the kernel's default timing whenever it talks to the FPGA) */
	theme_build();
	ui4_enter();                         /* a screen to look at while the SD card is read */
	theme_load_mode4();
	ui4_begin(plain_bg);
	ui4_title("Oxygen");
	t_center(64, "beta 1", C_ACC, 1);
	t_center(80, "Reading the SD card...", C_MUTED, 0);
	t_center(148, "Hold L+B+A at power-on for safe mode", C_FAINT, 0);
	ui4_present(0);
	VBlankIntrWait(); ui4_vblank(); VBlankIntrWait();
	air_boot();
	safe_mode = (~KEYINPUT & (K_L | K_B | K_A)) == (K_L | K_B | K_A);
	if (safe_mode) diag("L+B+A held: safe mode (Library not prepared)", 0, -1, -1);
	if (sd_ok) boot_save_check();

#ifdef READ_COUNT
	{   /* emulator test only: how many card commands power-on took */
		extern u32 fake_cmds;
		char b[48]; char *p = ui_cat(b, "power-on: "); p = ui_int(p, fake_cmds); ui_cat(p, " card reads");
		ui4_begin(plain_bg); t_center(60, b, C_INK, 1);
		p = ui_cat(b, "games "); p = ui_int(p, game_n); p = ui_cat(p, ", library "); ui_int(p, lib_n);
		t_center(80, b, C_INK, 0);
		ui4_present(0);
		for (int i = 0; i < 100; i++) { VBlankIntrWait(); ui4_vblank(); }
	}
#endif
#ifdef PERF_TEST
	{   /* emulator test only: how long a side cart's label takes (label file in RAM, so no SD time) */
		static u16 pal[HALF_PAL_COUNT], cpal[CART_PAL_COUNT];
		char b[64], *p;
		REG16(0x0400010A) = 0; REG16(0x0400010E) = 0; REG16(0x04000108) = 0; REG16(0x0400010C) = 0;
		REG16(0x0400010E) = 0x84; REG16(0x0400010A) = 0x80;   /* cycles, cascaded */
		u32 worst = 0, total = 0, n = 0, worst_c = 0;
		for (int g = 0; g < game_n; g++) {
			if (!game_has_label(g)) continue;
			u32 t0 = REG16(0x04000108) | (REG16(0x0400010C) << 16);
			game_center(g, cpal);   /* reads the .lbl */
			u32 t1 = REG16(0x04000108) | (REG16(0x0400010C) << 16);
			game_half((void *)(0x06014000), 0, g, pal);   /* label already read: just the work */
			u32 t2 = REG16(0x04000108) | (REG16(0x0400010C) << 16);
			if (t2 - t1 > worst) worst = t2 - t1;
			if (t1 - t0 > worst_c) worst_c = t1 - t0;
			total += t2 - t1; n++;
		}
		ui4_enter(); theme_load_mode4();
		ui4_begin(plain_bg);
		p = ui_cat(b, "half avg "); p = ui_int(p, n ? total / n / 16780 : 0); p = ui_cat(p, " ms, worst "); ui_cat(ui_int(p, worst / 16780), " ms");
		t_center(60, b, C_INK, 0);
		p = ui_cat(b, "read + center worst "); ui_cat(ui_int(p, worst_c / 16780), " ms");
		t_center(76, b, C_INK, 0);
		p = ui_cat(b, "labels: "); ui_int(p, n); t_center(92, b, C_INK, 0);
		{ extern u32 perf_t[4]; p = ui_cat(b, "count "); p = ui_int(p, perf_t[0] / 16780); p = ui_cat(p, " cut "); p = ui_int(p, perf_t[1] / 16780);
		  p = ui_cat(p, " halve "); ui_int(p, perf_t[2] / 16780); t_center(108, b, C_INK, 0); }
		ui4_present(0);
		for (int i = 0; i < 120; i++) { VBlankIntrWait(); ui4_vblank(); }
	}
#endif
#ifdef CACHE_SELFTEST
	{
		int ok = 0, n = 0;
		extern int game_cache_check(int g);
		for (int i = 0; i < lib_n; i++) { n++; ok += game_cache_check(lib_list[i]); }
		ui4_begin(plain_bg);
		char b[48]; char *p = ui_cat(b, "Cache test: "); p = ui_int(p, ok); p = ui_cat(p, " of "); ui_int(p, n);
		t_center(70, b, ok == n ? C_GREEN : C_RED, 1);
		ui4_present(0);
		for (int i = 0; i < 120; i++) { VBlankIntrWait(); ui4_vblank(); }
	}
#endif
#ifdef STORE_SELFTEST
	{   /* emulator test only: save our files, forget the Library, read it back */
		int before = lib_n;
		u8 keep[GAME_COUNT]; for (int i = 0; i < lib_n; i++) keep[i] = lib_list[i];
		store_save_settings();
		store_save_library();
		while (lib_n) lib_remove(lib_list[0]);
		store_load();
		int same = lib_n == before;
		for (int i = 0; i < lib_n && same; i++) { int f = 0; for (int k = 0; k < before; k++) if (keep[k] == lib_list[i]) f = 1; same &= f; }
		ui4_begin(plain_bg);
		char b[48]; char *p = ui_cat(b, "Store test: "); p = ui_int(p, before); p = ui_cat(p, " -> "); p = ui_int(p, lib_n);
		ui_cat(p, same ? " OK" : " DIFFERENT");
		t_center(70, b, same ? C_GREEN : C_RED, 1);
		ui4_present(0);
		for (int i = 0; i < 120; i++) { VBlankIntrWait(); ui4_vblank(); }
	}
#endif
	BLDCNT = 0x3F | (3 << 6);            /* fade the power-on screen out, then everything starts dark */
	for (int y = 2; y <= 16; y += 2) { BLDY = y; VBlankIntrWait(); }
	BLDY = 16;
	theme_build();                       /* settings.txt may have picked another theme */
	clock_update();
	enter(TAB_LIBRARY);
	diag("Library open", 0, -1, -1);
	diag_save();   /* the power-on's lines, saved once */

	u16 prev = 0xFFFF;                   /* ignore keys held at power-on */
	for (;;) {
		VBlankIntrWait();
		vblank();
		set_brightness();

		tick++;
#ifdef TRAP_TEST
		extern int diag_trap_test_once(void);
		if (tick == 120 && diag_trap_test_once()) {   /* emulator test: crash once */
			diag("TRAP_TEST: jumping to the crash trap", 0, -1, -1);
			((void (*)(void))0x03000000)();
		}
#endif
		if (clock_update()) clock_serial++;
		u16 keys = ~KEYINPUT & 0x3FF;
		u16 pressed = keys & ~prev;
		prev = keys;

		if (fading_out) {
			fade += FADE_STEP;
			if (fade >= 16) {
				fade = 16; BLDCNT = 0x3F | (3 << 6); BLDY = 16; fading_out = 0;
				enter(next_tab);
				next_tab = -1;
			}
			pressed = 0;
		} else if (fade > 0) {
			fade -= FADE_STEP;
			if (fade < 0) fade = 0;
			pressed = 0;
		}
		update(keys, pressed);
	}
}
