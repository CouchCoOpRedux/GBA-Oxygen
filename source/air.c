/*
 * Oxygen - power-on: the SD card, the cart's tables, our files.
 *
 * Does what the official kernel does first (SD off, clock on), mounts the SD
 * card, and reads the official kernel's game table and settings from flash.
 * (The only flash this menu writes is the save-info sector: see launch.c.)
 */
#include <gba_base.h>
#include "common.h"
#include "fatfs/ff.h"

NorGame nor_table[MAX_NOR] EWRAM_BSS;
int nor_count;
u16 nor_settings[0x100] EWRAM_BSS;
int sd_ok, sd_code;
static FATFS fs EWRAM_BSS;
u32 air_cluster_sectors(void) { return fs.csize; }
FATFS *air_fs(void) { return &fs; }

#define NOR_INFO 0x7A0000
#define SET_INFO 0x7C0000

/* Air Menu (alpha 6.1 and older) kept its files in SD:/AIRMENU. The first power-on of
   Oxygen renames that folder to SD:/OxygenUI, so the Library, labels, cheat picks and
   the bad-block list come along. -1 = nothing to move. */
static int home_move(void) {
	FILINFO fi;
	if (f_stat(HOME, &fi) == FR_OK) return -1;
	if (f_stat("/AIRMENU", &fi) != FR_OK || !(fi.fattrib & AM_DIR)) return -1;
	return f_rename("/AIRMENU", HOME);
}

void air_boot(void) {
	sd_off();
	rtc_status(1);
	diag("start", 0, -1, -1);
	FRESULT r = f_mount(&fs, "", 1);
	sd_ok = r == FR_OK;
	sd_code = r;
	int moved = sd_ok ? home_move() : -1;
	diag_ready();
	if (moved >= 0) diag("SD:/AIRMENU renamed to " HOME ": 0 = ok", 0, moved, -1);
	diag("SD mounted: result, sectors per cluster", 0, r, sd_ok ? fs.csize : 0);

	int slot = table_load(nor_table);
	diag("game table in slot (0 = where the official kernel keeps it)", 0, slot, -1);
	nor_read(SET_INFO, nor_settings, sizeof nor_settings);
	health_load();
	gamedb_init();
	nor_count = 0;
	for (int i = 0; i < MAX_NOR; i++) {
		NorGame *e = &nor_table[i];
		u8 c = (u8)e->filename[0];
		if (c == 0 || c == 0xFF) break;
		if (e->rompage < NOR_GAME_BASE_PAGE || e->filesize == 0 || e->filesize > 0x2000000) break;   /* not a table we understand */
		e->filename[99] = 0;
		nor_count++;
		int g = gamedb_add_nor(i, e->filename, e->filesize);
		if (g >= 0) installed_flag[g] = 1;
	}
	diag("flash game table read: games", 0, nor_count, -1);
	store_load();
	diag("library.txt and folders read: games, library", 0, game_n, lib_n);
	gamedb_match_labels();

}
