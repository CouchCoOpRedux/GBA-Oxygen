/*
 * Oxygen - starting a game that is in the cart's flash, and backing up its save
 * afterwards. A port of the official kernel's Boot_NOR_game, Process_savefile and
 * Check_save_flag (ezflash-team/air-kernel, ezkernelnew.c, Apache-2.0), with the
 * same files and the same flash writes:
 *
 *   start:     SD:/SAVER/<game>.sav (made, filled with 0xFF, if there isn't one)
 *              is loaded into the cart's save chip; the save-info sector records
 *              its name and size; the save parameters go to the FPGA; the ROM
 *              page switches to the game; the GBA resets into it.
 *   power-on:  if the save-info sector says a game was played, its save is copied
 *              from the save chip back to SD:/SAVER/<game>.sav, then the record
 *              is cleared.
 *
 * SD:/SAVER is the official kernel's save folder, so saves carry over both ways.
 * It's the only place outside SD:/OxygenUI this menu writes.
 */
#include <gba_base.h>
#include <string.h>
#include "common.h"
#include "fatfs/ff.h"

int  save_info_write(const u16 *buf);
void sram_read(int bank, u32 off, u8 *dst, u32 n);
void sram_write(int bank, u32 off, const u8 *src, u32 n);
void flash_bank0(void);
void fat_buffer_send(const u32 *buf);
void game_launch(u16 rompage, int hard) __attribute__((noreturn));
u32  air_cluster_sectors(void);

#define SAVE_INFO 0x780000
static u16 info[0x100] EWRAM_BSS;    /* the save-info sector's first 0x200 bytes */
static u32 fat[0x100] EWRAM_BSS;     /* the kernel's FAT_table_buffer (0x400 bytes) */
static u8 chunk[4096] EWRAM_BSS;
static FIL file EWRAM_BSS;
static char path[PATH_MAX_LEN] EWRAM_BSS;

/* the kernel's Get_savefilesize */
static u32 save_size_for(int mode) {
	switch (mode) {
	case 0x00: return 0;
	case 0x11: return 0x8000;
	case 0x21: return 0x200;
	case 0x22: case 0x23: return 0x2000;
	case 0x32: case 0x33: return 0x10000;
	case 0x31: return 0x20000;
	default: return 0x10000;
	}
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* "Game.gba" -> "Game.sav" (emulator games: .esv), as the kernel names them */
static int sav_name(const NorGame *e, char *out) {
	int L = 0;
	while (L < 99 && e->filename[L]) { out[L] = e->filename[L]; L++; }
	out[L] = 0;
	if (L < 4) return 1;
	for (int i = 0; i < L; i++) if (out[i] == '/' || out[i] == '\\') return 1;
	if (e->reserved1 == 2) { out[L - 2] = 'e'; out[L - 1] = 's'; out[L] = 'v'; out[L + 1] = 0; }
	else if (e->reserved1) { out[L - 3] = 'e'; out[L - 2] = 's'; out[L - 1] = 'v'; }
	else { out[L - 3] = 's'; out[L - 2] = 'a'; out[L - 1] = 'v'; }
	return 0;
}

static char *saver_path(const char *name) {
	char *p = path, *q = "/SAVER/";
	while (*q) *p++ = *q++;
	while (*name && p < path + PATH_MAX_LEN - 1) *p++ = *name++;
	*p = 0;
	return path;
}

/* the save chip -> a file (the kernel's Save_savefile: whole 512-byte blocks, 128 KB for big flash saves) */
static int chip_to_file(const char *p, u32 size) {
	if (f_open(&file, p, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return 1;
	u32 total = (size + 0x1FF) & ~0x1FF;
	if (size > 0x10000) total = 0x20000;
	int bad = 0;
	for (u32 off = 0; off < total && !bad; off += sizeof chunk) {
		u32 n = total - off < sizeof chunk ? total - off : sizeof chunk;
		sram_read(off >= 0x10000 ? 0x10 : 0, off & 0xFFFF, chunk, n);
		UINT w;
		bad = f_write(&file, chunk, n, &w) != FR_OK || w != n;
	}
	if (f_close(&file) != FR_OK) bad = 1;
	return bad;
}

/* a file -> the save chip (the kernel's Loadsavefile: up to 128 KB) */
static int file_to_chip(const char *p) {
	if (f_open(&file, p, FA_READ) != FR_OK) return 1;
	u32 size = f_size(&file);
	if (size > 0x20000) size = 0x20000;
	int bad = 0;
	for (u32 off = 0; off < size && !bad; off += sizeof chunk) {
		u32 n = size - off < sizeof chunk ? size - off : sizeof chunk;
		UINT r;
		bad = f_read(&file, chunk, n, &r) != FR_OK || r != n;
		if (!bad) sram_write(off >= 0x10000 ? 0x10 : 0, off & 0xFFFF, chunk, n);
	}
	f_close(&file);
	return bad;
}

/* a new save file: all 0xFF (the kernel's SavefileWrite) */
static int blank_file(const char *p, u32 size) {
	if (f_open(&file, p, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return 1;
	memset(chunk, 0xFF, sizeof chunk);
	int bad = 0;
	for (u32 off = 0; off < size && !bad; off += sizeof chunk) {
		u32 n = size - off < sizeof chunk ? size - off : sizeof chunk;
		UINT w;
		bad = f_write(&file, chunk, n, &w) != FR_OK || w != n;
	}
	if (f_close(&file) != FR_OK) bad = 1;
	return bad;
}

/* ---------------------------------------------------------------- power-on */
static char pending_name[104];
static u32 pending_size;

/* a game was played since the last power-on: its save is still only in the save chip */
int save_pending(void) {
	if (!savenote_read(info)) return 0;
	pending_size = (u32)info[1] << 9;
	const char *n = (const char *)&info[2];
	int L = 0;
	while (L < 100 && n[L] && n[L] != '/' && n[L] != '\\') { pending_name[L] = n[L]; L++; }
	pending_name[L] = 0;
	return 1;
}
const char *save_pending_name(void) { return pending_name; }

/* 0 backed up, 1 couldn't write the file */
int save_backup(void) {
	if (!sd_ok || !pending_name[0] || !pending_size) return 1;
	FRESULT r = f_mkdir("/SAVER");
	if (r != FR_OK && r != FR_EXIST) return 1;
	return chip_to_file(saver_path(pending_name), pending_size);
}

/* the record is cleared (the kernel's: 0x200 bytes of zeros; journal.c: in its own slot) */
int save_flag_clear(void) { return savenote_clear(); }

/* ---------------------------------------------------------------- starting a game */
/* returns a message when it can't; doesn't return when it can */
const char *game_start(int nor_index, int hard) {
#ifdef FAKE_NOSTART
	return "Test: no start";
#endif
	if (nor_index < 0 || nor_index >= nor_count) return "Not on the cart";
	NorGame *e = &nor_table[nor_index];
	if (!sd_ok) return "No SD card";
	FRESULT r = f_mkdir("/SAVER");
	if (r != FR_OK && r != FR_EXIST) return "Can't make SD:/SAVER";
	char name[104];
	if (sav_name(e, name)) return "Odd save file name";
	saver_path(name);
	u32 size;
	FILINFO fi;
	if (f_stat(path, &fi) == FR_OK) size = (u32)fi.fsize;
	else {
		size = save_size_for(e->savemode);
		if (size && blank_file(path, size)) return "Can't make its save";
	}
	if (size > 0x20000) size = 0x20000;
	if (size) {
		flash_bank0();
		if (file_to_chip(path)) return "Can't read its save";
		memset(info, 0, sizeof info);
		info[0] = 0x11;
		info[1] = size >> 9;
		memcpy(&info[2], name, slen(name) + 1);
		int w = savenote_write(info);
		if (w) return w == 1 ? "Flash didn't verify" : "Flash didn't finish";
	}
	int mode = e->reserved1 ? 0x10 : e->savemode;
	memset(fat, 0, sizeof fat);
	fat[2] = 0xFFFFFFFF;
	fat[0x1F0 / 4] = e->filesize;
	fat[0x1F4 / 4] = 2;                       /* SET_PARAMETER_MODE */
	fat[0x1F8 / 4] = air_cluster_sectors();
	fat[0x1FC / 4] = ((u32)mode << 24) | size;
	diag("starting a game: rom page, save size", e->filename, e->rompage, size);
	diag_save();
	fat_buffer_send(fat);
	game_launch(e->rompage, hard);
}

/* ---------------------------------------------------------------- the power-on check, with a screen */
#include "ui4.h"
#include "draw.h"
#include <gba_systemcalls.h>

static void boot_screen(const char *a, const char *b, const char *c, const char *ka, const char *kb) {
	ui4_begin(plain_bg);
	ui4_title("Oxygen");
	t_center(44, a, C_INK, 1);
	if (text_w(pending_name, 0) <= 200) t_center(62, pending_name, C_ACC, 0);
	else t_fit(20, 62, pending_name, C_ACC, 0, 200);
	if (b) t_center(80, b, C_MUTED, 0);
	if (c) t_center(92, c, C_MUTED, 0);
	ui4_buttons(kb, 0, ka);
	ui4_present(0);
	VBlankIntrWait(); ui4_vblank();
}

static u16 wait_ab(void) {
	while (~KEYINPUT & (K_A | K_B)) VBlankIntrWait();   /* let go first */
	for (;;) {
		VBlankIntrWait();
		u16 k = ~KEYINPUT & (K_A | K_B);
		if (k) return k;
	}
}

/* Settings > Save backup is Oxygen's own (settings.txt; the official kernel keeps its "auto
   save" in the flash, untouched): On boot backs up without asking; Ask first: A backs up, B skips
   (and the record is cleared, as the kernel does). If the backup fails, the record is kept so the next power-on asks again. */
void boot_save_check(void) {
	if (!save_pending()) { diag("save check: no game played since last time", 0, -1, -1); return; }
	diag("save check: a game was played, save size", pending_name, pending_size, -1);
	int ask = cfg.backup == 1;
#ifdef FAKE_ASK
	ask = 1;
#endif
	for (;;) {
		if (ask) {
			boot_screen("Back up the last game's save?", "It's in the cart's save chip.", "A copies it to SD:/SAVER", "Back up", "Skip");
			if (wait_ab() & K_B) { int w = save_flag_clear(); diag("skipped; record cleared: 0 = ok", 0, w, -1); return; }
		}
		boot_screen("Backing up the save", "to SD:/SAVER", 0, 0, 0);
		int bad = save_backup();
		diag("save backup: 0 = ok", 0, bad, -1);
		if (!bad) { int w = save_flag_clear(); diag("save-info record cleared: 0 = ok", 0, w, -1); diag_save(); return; }
		boot_screen("Couldn't back up the save", "Starting another game replaces it.", "A tries again, B goes on for now", "Try again", "Later");
		if (wait_ab() & K_B) return;
		ask = 0;
	}
}
