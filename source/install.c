/*
 * Oxygen - putting games on the cart, and taking them off
 *
 * The official kernel 1.04's way (ezflash-team/air-kernel, NORflash_OP.c Loadfile2NOR,
 * GBApatch.c, Apache-2.0), with Oxygen's own placement (alpha 7):
 *   - a game goes in the first place it fits, lowest first (the lower 64 MB takes writes
 *     best): a gap a deleted game left, or after the last game. It takes its size rounded
 *     up to 256 KB and starts on a 256 KB boundary, as the official kernel's games do, and
 *     steps over known bad blocks;
 *   - the game table is kept in flash order, so the official kernel (which puts a new game
 *     after the last entry) can't write over one;
 *   - its 128 KB blocks are erased and written, with the kernel's clean-ROM patches
 *     (Classic NES Series, Dragon Ball Z, Top Gun);
 *   - with add-ons (in-game reset, cheats), the add-on goes in too (addons.c);
 *   - then its entry is added to the game table at 0x7A0000 (one sector write). The
 *     first game on an empty cart also sets the settings' save type, as the kernel does.
 *   - only the last game can be deleted: its first block is erased and its entry removed.
 *   - Erase all: each game's first block is erased and the table is emptied.
 * If anything fails before the table is written, the table is untouched, so the cart
 * shows the same games as before.
 *
 * Writing is done a piece at a time (inst_step) so the screen can show progress.
 */
#include <gba_base.h>
#include <string.h>
#include "common.h"
#include "fatfs/ff.h"
#include "addons.h"
#include "cht.h"

static u32 retry_blk = 0xFFFFFFFF;   /* the block being tried once more (retry_or_relocate) */
static int blk_irq;
int inst_retried;
static int ck_logs;                  /* check: differences logged for this game */
static char *ck_cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *hx(char *p, u32 v) { *p++ = '0'; *p++ = 'x'; for (int i = 7; i >= 0; i--) *p++ = "0123456789ABCDEF"[(v >> (4 * i)) & 15]; *p = 0; return p; }
static char *dec(char *p, u32 v) { char d[12]; int n = 0; do { d[n++] = '0' + v % 10; v /= 10; } while (v); while (n) *p++ = d[--n]; *p = 0; return p; }
int inst_fixed;                      /* pieces where some words took only on a second pulse */

/* Fingerprints of each 128 KB block (two 32-bit sums of its words: a plain sum and a
   rotate-and-xor, so a flipped bit or swapped words both show). While writing: the game
   as written. While checking or repairing: the game's install record. */
static u32 fp_a[256] EWRAM_BSS, fp_b[256] EWRAM_BSS;
static u32 fp_len;   /* bytes the record covers */
static void fp_run(u32 *a, u32 *x, const u32 *w, u32 words) {
	u32 s = *a, r = *x;
	for (u32 i = 0; i < words; i++) { s += w[i]; r = ((r << 5) | (r >> 27)) ^ w[i]; }
	*a = s; *x = r;
}

u16 nor_id(void);
int info_write(u32 sector, const u16 *buf, u32 bytes);
int nor_erase_block(u32 addr);
int nor_program(u32 addr, const u16 *buf, u32 bytes);
int nor_program_ex(u32 addr, const u16 *buf, u32 bytes, int fix);
void health_unmark(u32 addr);
int store_put_text(const char *path, const char *data, int n);
int savetype_lookup(const char *code);
void *gamedb_scratch(void);   /* gamedb.iwram.c's label buffer, 13 KB */
int nor_read_game(u32 addr, u16 *dst, u32 bytes, int fast);
void health_mark(u32 addr, int by_check);
u32 health_room(u32 from, u32 need);
int health_is_bad(u32 addr);

#define GAMES_START 0x00800000
#define GAMES_END   0x08000000
#define CHUNK 0x2000           /* read from SD and written 8 KB at a time */

FIL inst_fil EWRAM_BSS;    /* also cht.c's, never at the same time */
#define rom inst_fil
static u8 *buf;
static u32 w_addr, w_size, w_need, w_off, w_end;   /* where in flash, file size, room taken, bytes done, bytes to write */
static int w_game, w_open;
static char w_code[4];
static u8 w_save;
static const char *w_err;
u32 inst_done_bytes, inst_total_bytes;
u32 inst_addr, inst_need;   /* where the game goes in flash, and the room it takes */
int inst_cheats;            /* cheats found for the add-on */
int inst_skipped;           /* bad blocks stepped over while writing */
static int w_addon, w_reset;
static AddonState ast;
#define IMG_MAX (13064 - CHUNK)   /* the add-on, after the 8 KB piece in the scratch buffer */

/* ---------------------------------------------------------------- the clean-ROM patches (GBApatch.c) */
static u32 c_off, c_len;   /* the ROM bytes in buf */
static int is_nes;
static u32 nes_index, nes_word17, nes_3032;
extern const u8 gba_nes_patch_bin[0x340];

/* the kernel's Write(): into the piece of ROM in hand, if it's there */
static void pw(u32 at, const void *src, u32 n) {
	const u8 *s = src;
	for (u32 i = 0; i < n; i++) if (at + i >= c_off && at + i < c_off + c_len) buf[at + i - c_off] = s[i];
}

static void check_nes(const u32 *d) {   /* CheckNes: a Classic NES Series ROM? (first piece only) */
	u32 jump = d[0];
	is_nes = 0;
	if ((jump & 0xff000000) != 0xea000000) return;
	nes_index = (jump & 0xffffff) + 2;
	if (nes_index + 18 >= CHUNK / 4) return;
	const u32 *x = d + nes_index;
	if ((x[0] & 0xffffff00) == 0xe28f5000 && x[1] == 0xe8b503d3 && x[2] == 0xe129f007 && x[3] == 0xe281deba &&
	    x[4] == 0xe129f008 && x[5] == 0xe281debe && x[6] == 0xe129f009 && x[7] == 0xe281dc0b &&
	    x[8] == 0xe92d0003 && x[9] == 0xef110000 && x[10] == 0xe8bd8001) {
		if (x[0] == 0xe28f503c) is_nes = 1;
		else if (x[0] == 0xe28f5040) is_nes = 2;
	}
	if (is_nes) nes_word17 = d[nes_index + 17 + is_nes - 1];
}

static void patch_nes(void) {   /* PatchNes */
	if (!is_nes) return;
	u32 p = 0xea000000 | (0x3fdf5 - nes_index);
	pw(36 + nes_index * 4, &p, 4);
	pw(0xff800, gba_nes_patch_bin, 0x340);
	pw(0xff840, &nes_word17, 4);
	if (nes_3032) { p = 0x060000f8; pw(0xff86c, &p, 4); }
}

static void patch_dbz(void) {   /* PatchDragonBallZ (and Top Gun) */
	static const u32 codes[] = { 0x45464c42, 0x50474c41, 0x45474c41, 0x50464c41, 0x45464c41, 0x4a464c41, 0x45593241 };
	static const u16 p1[] = { 0x033C, 0x0340, 0x0356, 0x035A, 0x035E, 0x0384, 0x0388, 0x494C, 0x4950, 0x4978, 0x497C, 0x998E, 0x9992 };
	static const u16 p2[] = { 0x356, 0x35e, 0x37e, 0x382 };
	u32 code = (u8)w_code[0] | (u8)w_code[1] << 8 | (u8)w_code[2] << 16 | (u32)(u8)w_code[3] << 24;
	int k = -1;
	for (int i = 0; i < 7; i++) if (code == codes[i]) k = i;
	u16 v = 0;
	switch (k) {
	case 0: for (int i = 0; i < 4; i++) pw(p2[i] + 0x40000, &v, 2); v = 0x1001; pw(0xbb9016, &v, 2); break;
	case 1: v = 0x46c0; for (int i = 0; i < 13; i++) pw(p1[i], &v, 2); break;
	case 2: for (int i = 0; i < 4; i++) pw(p2[i], &v, 2); break;
	case 3: v = 0x1001; pw(0x6f42b2, &v, 2); break;
	case 4: v = 0x1001; pw(0x3b8e9e, &v, 2); break;
	case 5: v = 0x1001; pw(0x3fc8f6, &v, 2); break;
	case 6: {
		static const u32 at[] = { 0x088814, 0x088932, 0x088938, 0x08893C, 0x08897C, 0x088982, 0x088986, 0x088988 };
		v = 0x3401; pw(0x088816, &v, 2);
		v = 0x46c0; for (int i = 0; i < 8; i++) pw(at[i], &v, 2);
		break;
	}
	}
}

/* ---------------------------------------------------------------- the save type */
/* the Library's Save type, or the kernel's table by game code (Get_saveMODE) */
static u8 save_mode(int g, const char *code, u32 size) {
	switch (save_override[g]) {
	case SO_SRAM: return 0x11;
	case SO_EEPROM512: return 0x21;
	case SO_EEPROM8K: return size > 0x1200000 ? 0x23 : 0x22;
	case SO_FLASH64: return 0x32;
	case SO_FLASH128: return 0x31;
	case SO_NONE: return 0x00;
	}
	return savetype_lookup(code);
}

/* ---------------------------------------------------------------- where a game goes */
/* the game-table entry whose game covers flash address a, or -1 */
int nor_game_at(u32 a) {
	for (int i = 0; i < nor_count; i++) {
		u32 s = (u32)nor_table[i].rompage << 17;
		if (a >= s && a < s + nor_table[i].filesize) return i;
	}
	return -1;
}

/* The first place at or after from, on a 256 KB boundary, with need bytes clear of the
   games and of known bad blocks; 0 = none. */
/* Settings > Avoid memory: the cart's two 64 MB chips; installs keep off the one picked */
int avoid_block(u32 a) {
	return (cfg.avoid == 1 && a < 0x4000000) || (cfg.avoid == 2 && a >= 0x4000000);
}

/* What the official menu lists: it reads the game table in order and stops at the first game
   that doesn't start where the one before it ends (seen on K1.04 with a gap at 40 MB). A gap
   before the first game counts too, to be safe. Returns how many it lists; gap_at is where. */
int official_view(int *shown, u32 *gap_at) {
	u32 end = GAMES_START >> 17;
	for (int i = 0; i < nor_count; i++) {
		if (nor_table[i].rompage != end) { *shown = i; *gap_at = (u32)end << 17; return 1; }
		end = nor_table[i].rompage + ((nor_table[i].filesize + 0x1FFFF) >> 17);
	}
	*shown = nor_count; *gap_at = 0;
	return 0;
}

int inst_spare;
static int free_blocks(void) {
	int n = 0;
	for (u32 a = GAMES_START; a < GAMES_END; a += 0x20000)
		if (!health_is_bad(a) && !avoid_block(a) && nor_game_at(a) < 0) n++;
	return n;
}

static char m_short[40];
const char *inst_short_why(const char *why) { return why && strchr(why, '\n') ? m_short : why; }

u32 inst_room(u32 from, u32 need) {
	from = (from + 0x3FFFF) & ~0x3FFFFu;
	if (from < GAMES_START) from = GAMES_START;
	for (u32 a = from; a + need <= GAMES_END; ) {
		u32 b = a;
		while (b < a + need && !health_is_bad(b) && !avoid_block(b) && nor_game_at(b) < 0) b += 0x20000;
		if (b >= a + need) return a;
		a = (b + 0x20000 + 0x3FFFF) & ~0x3FFFFu;   /* past what was in the way */
	}
	return 0;
}

/* the biggest clear run a game could use, in 128 KB blocks (for the message when nothing
   fits): games start on a 256 KB boundary, so a run starts on one too */
static int biggest_room(void) {
	int best = 0, run = 0;
	for (u32 a = GAMES_START; a < GAMES_END; a += 0x20000) {
		if (health_is_bad(a) || avoid_block(a) || nor_game_at(a) >= 0) run = 0;
		else if (run || !(a & 0x20000)) { if (++run > best) best = run; }
	}
	return best;
}

const char *inst_begin(int g) { return inst_begin_addons(g, 0, 0); }

/* reset: the in-game reset; cheats: the cheats picked for the game (cht.c) */
const char *inst_begin_addons(int g, int reset, int cheats) {
	w_err = 0; w_open = 0;
	w_addon = reset || cheats; w_reset = reset; inst_cheats = 0;
	if (!sd_ok) return "No SD card";
	if (g < 0 || g >= game_n || !game_path(g)) return "Not on the SD card";
	if (game_nor(g) >= 0) return "Already on the cart";
	if (nor_count >= MAX_NOR) return "The cart holds 64 games";
	if (nor_id() != 0x223D) return "Flash not recognized";
	u8 *img = (u8 *)gamedb_scratch() + CHUNK;
	u32 stub = addons_stub_len();
	int runs = 0;
	if (w_addon && cheats) {   /* the cheat runs go after where the add-on's code will be */
		runs = cht_build(g, gamedb_scratch(), img + stub, IMG_MAX - stub - 4, &inst_cheats);
		if (runs < 0) return "Too many cheats picked";
		if (!reset && !inst_cheats) return "Its picked cheats aren't in the cheat file";
	}
	if (f_open(&rom, game_path(g), FA_READ) != FR_OK) return "Can't open the ROM";
	w_open = 1;
	w_size = f_size(&rom);
	if (w_size < 0xC0 || w_size > 0x2000000) { f_close(&rom); w_open = 0; return "Not a GBA ROM size"; }
	buf = gamedb_scratch();
	UINT got = 0;
	f_read(&rom, buf, 0xC0, &got);
	for (int i = 0; i < 4; i++) w_code[i] = buf[0xAC + i];
	u32 first = buf[0] | buf[1] << 8 | buf[2] << 16 | (u32)buf[3] << 24;
	w_save = save_mode(g, w_code, w_size);
	w_end = w_size;
	if (w_addon) {
		const char *why = 0;
		if (first >> 24 != 0xEA) why = "This ROM can't take add-ons";   /* it doesn't start with a jump */
		u32 from = addons_tail_from(w_size), len = stub + runs + 4;
		if (!why && (f_lseek(&rom, from) != FR_OK || f_read(&rom, buf, w_size - from, &got) != FR_OK || got != w_size - from))
			why = "Couldn't read the ROM";
		u32 code = (u8)w_code[0] | (u8)w_code[1] << 8 | (u8)w_code[2] << 16 | (u32)(u8)w_code[3] << 24;
		if (!why) ast.trim = addons_trim(w_size, buf, code, w_save, len, &why);
		if (why) { f_close(&rom); w_open = 0; return why; }
		ast.code = code; ast.image = img; ast.irq_words = 0;
		ast.image_len = addons_image(img, IMG_MAX, first, reset, img + stub, runs);
		if (ast.trim + ast.image_len > w_end) w_end = ast.trim + ast.image_len;
		diag("install: add-ons at, cheats", 0, ast.trim, inst_cheats);
	}
	w_need = (w_end + 0x3FFFF) & ~0x3FFFF;
	w_addr = inst_room(GAMES_START, w_need);   /* the first place it fits */
#ifdef FAKE_NOROOM
	w_addr = 0;
#endif
	if (!w_addr) {
		static char m[64];
		int big = biggest_room() / 2 * 2;   /* (256 KB steps) */
		char *p = m;
		p = ck_cat(p, cfg.avoid ? "No room (Avoid memory on):\nthe biggest gap is " : "No room: the biggest gap is ");
		char *n = p;
		p = dec(p, big / 8);
		if (big % 8 >= 4) p = ck_cat(p, ".5");   /* to the half MB below: 13.5 MB, 14 MB */
		ck_cat(p, " MB");
		ck_cat(ck_cat(m_short, "No room: biggest gap "), n);   /* one line, for a toast */
		f_close(&rom); w_open = 0;
		return m;
	}
	inst_spare = free_blocks() - (int)(w_need >> 17);
	if (inst_spare < 0) inst_spare = 0;
	inst_skipped = 0; inst_retried = 0; inst_fixed = 0; retry_blk = 0xFFFFFFFF;
	nes_3032 = 0;
	/* Classic NES: the kernel checks one word of the ROM for 0x3032 (PatchNes) */
	f_lseek(&rom, 0);
	f_read(&rom, buf, CHUNK, &got);
	check_nes((const u32 *)buf);
	if (is_nes) {
		u32 at = (nes_word17 - 0x08000000) / 4 - 1;
		u32 w = 0;
		if (nes_word17 >= 0x08000000 && at * 4 + 4 <= w_size && f_lseek(&rom, at * 4) == FR_OK && f_read(&rom, &w, 4, &got) == FR_OK && got == 4)
			nes_3032 = w == 0x3032;
	}
	f_lseek(&rom, 0);
	w_game = g; w_off = 0;
	inst_addr = w_addr; inst_need = w_need;
	inst_done_bytes = 0; inst_total_bytes = w_end;
	diag("install: start, rom page, size", game_path(g), w_addr >> 17, w_size);
	memset(fp_a, 0, sizeof fp_a); memset(fp_b, 0, sizeof fp_b);
	return 0;
}

/* one piece: 1 all written, 0 more to do, -1 failed (inst_error) */
/* a block that didn't erase or verify: marked bad, and the game starts again on the next
   good run of blocks after it (at most 8 times: a flash that bad needs a look) */

/* A block that didn't erase blank or didn't read back: logged, then tried once more from
   its start (erase and program again), since a write that didn't take once often takes the
   second time. A second failure in the same block marks it bad (relocate). */
extern u32 nf_n, nf_at, nf_want, nf_got;
static int relocate(u32 bad_addr);
static int retry_or_relocate(u32 at, int erase, int e) {
	u32 blk = at & ~0x1FFFFu;
	diag(erase ? "install: block didn't erase: block, code (2 didn't finish, 4 not blank)"
	           : "install: block didn't read back: block, code (2 didn't finish, 1 different)", 0, (int)(blk >> 17), e);
	if (e != 2) {
		diag("  words off, the first at (bytes into the block)", 0, (int)nf_n, (int)nf_at);
		char t[40], *p = t;
		p = hx(ck_cat(p, "wanted "), nf_want); hx(ck_cat(p, ", got "), nf_got);
		diag("  ", t, -1, -1);
	}
	if (retry_blk != blk) {
		retry_blk = blk;
		inst_retried++;
		w_off = blk - w_addr; ast.irq_words = blk_irq;
		f_lseek(&rom, w_off);
		inst_done_bytes = w_off;
		diag("  trying that block once more", 0, -1, -1);
		return 1;
	}
	return relocate(at);
}

/* A piece that didn't read back: the words that came out with 1s where 0s were wanted are
   programmed again, one word at a time, up to 3 times. No erase. 0 = fixed. */
static int fix_words(u32 at, u32 n) {
	diag("install: piece didn't read back: block, words off", 0, (int)(at >> 17), (int)nf_n);
	char t[48], *p = t;
	p = hx(ck_cat(p, "wanted "), nf_want); hx(ck_cat(p, ", got "), nf_got);
	diag("  first at (bytes into the block)", t, (int)nf_at, -1);
	int e = 1;
	for (int k = 0; k < 3 && e == 1; k++) e = nor_program_ex(at, (const u16 *)buf, n, 1);
	diag("  those words programmed again: 0 = ok (4 = a 1 is needed back)", 0, e, e == 1 ? (int)nf_n : -1);
	if (!e) inst_fixed++;
	return e;
}

static int relocate(u32 bad_addr) {
	health_mark(bad_addr & ~0x1FFFFu, 0);
	inst_skipped++;
	u32 a = inst_skipped <= 8 ? inst_room((bad_addr & ~0x1FFFFu) + 0x20000, w_need) : 0;
	diag("install: bad block, moving the game to", 0, (int)(bad_addr >> 17), a ? (int)(a >> 17) : -1);
	if (!a) return 0;
	w_addr = a; w_off = 0; ast.irq_words = 0;
	f_lseek(&rom, 0);
	inst_addr = w_addr; inst_done_bytes = 0;
	return 1;
}

int inst_step(void) {
	if (w_err) return -1;
	if (w_off >= w_end) return 1;
	if ((w_off & 0x1FFFF) == 0) {
		blk_irq = ast.irq_words;
		if ((w_off >> 17) < 256) fp_a[w_off >> 17] = fp_b[w_off >> 17] = 0;
		int e = nor_erase_block(w_addr + w_off);
		if (e == 2 || e == 4) {
			if (retry_or_relocate(w_addr + w_off, 1, e)) return 0;
			w_err = "No good room left for this game"; goto fail;
		}
		if (e) { w_err = "Erase refused"; goto fail; }
	}
	buf = gamedb_scratch();
	UINT got = 0;
	if (w_off < w_size && (f_read(&rom, buf, CHUNK, &got) != FR_OK || got == 0)) { w_err = "Couldn't read the ROM"; goto fail; }
	for (u32 i = got; i < CHUNK; i++) buf[i] = 0xFF;
	c_off = w_off; c_len = CHUNK;
	if (w_off == 0) check_nes((const u32 *)buf);
	patch_nes();
	patch_dbz();
	if (w_addon) addons_piece(&ast, buf, w_off, CHUNK);
	u32 left = w_end - w_off;
	u32 n = ((left < CHUNK ? left : CHUNK) + 63) & ~63;
	int e = nor_program_ex(w_addr + w_off, (const u16 *)buf, n, 0);
	if (e == 1) e = fix_words(w_addr + w_off, n);
	if (e == 1 || e == 2 || e == 4) {
		if (retry_or_relocate(w_addr + w_off, 0, e)) return 0;
		w_err = "No good room left for this game"; goto fail;
	}
	if (e) { w_err = "Write refused"; goto fail; }
	if ((w_off >> 17) < 256) fp_run(&fp_a[w_off >> 17], &fp_b[w_off >> 17], (const u32 *)buf, n / 4);
	w_off += CHUNK;
	inst_done_bytes = w_off < w_end ? w_off : w_end;
	return w_off >= w_end;
fail:
	diag("install failed at", w_err, w_off, -1);
	if (w_open) { f_close(&rom); w_open = 0; }
	return -1;
}

const char *inst_error(void) { return w_err; }

/* ---------------------------------------------------------------- install records
   SD:/OxygenUI/installed/<page>.txt: the game exactly as it was written (add-ons, cheats and
   patches included), as each block's fingerprint. The check compares the cart with it; a
   repair uses it to make sure it rebuilds the same data before it erases anything. */
static char *rec_path(char *p, u32 page) {
	p = ck_cat(p, HOME "/installed/");
	char d[8]; int n = 0;
	do { d[n++] = '0' + page % 10; page /= 10; } while (page);
	while (n) *p++ = d[--n];
	return ck_cat(p, ".txt");
}

static void rec_save(const NorGame *e, u32 len) {
	char path[40], *t = (char *)gamedb_scratch(), *p = t;
	rec_path(path, e->rompage);
	f_mkdir(HOME); f_mkdir(HOME "/installed");
	p = ck_cat(p, "Oxygen install record: the game as written to the cart (fingerprint of each 128 KB block)\r\nfile ");
	for (int i = 0; i < 99 && e->filename[i]; i++) *p++ = e->filename[i];
	p = dec(ck_cat(p, "\r\npage "), e->rompage);
	p = dec(ck_cat(p, "\r\nsize "), e->filesize);
	p = dec(ck_cat(p, "\r\nwritten "), len);
	p = dec(ck_cat(p, "\r\naddons "), e->have_patch ? e->reserved2 : 0);
	p = ck_cat(p, "\r\n");
	for (u32 b = 0; b < (len + 0x1FFFF) >> 17 && b < 256; b++) {
		p = hx(p, fp_a[b]); *p++ = ' '; p = hx(p, fp_b[b]); p = ck_cat(p, "\r\n");
	}
	int r = store_put_text(path, t, p - t);
	diag("install record saved: 0 = ok", path, r, -1);
}
static void rec_forget(u32 page) { char path[40]; rec_path(path, page); f_unlink(path); }

static u32 hexval(const char *s) { u32 v = 0; if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2; for (; ; s++) { int c = *s, d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; if (d < 0) return v; v = v * 16 + d; } }
static u32 decval(const char *s) { u32 v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + *s++ - '0'; return v; }

/* the record for this table entry, into fp_a/fp_b; 1 = loaded and it matches the entry */
static int rec_load(const NorGame *e) {
	char path[40], line[128];
	rec_path(path, e->rompage);
	FIL f;
	if (f_open(&f, path, FA_READ) != FR_OK) return 0;
	int ok = 1, n = 0, ln = 0, blocks = 0;
	u32 size = 0, page = 0, len = 0, name_ok = 0;
	char c; UINT got;
	while (ok && f_read(&f, &c, 1, &got) == FR_OK && got) {
		if (c == '\r') continue;
		if (c != '\n') { if (n < (int)sizeof line - 1) line[n++] = c; continue; }
		line[n] = 0; n = 0; ln++;
		if (ln == 1) continue;
		if (line[0] == 'f' && line[1] == 'i') {
			const char *a = line + 5; int i = 0;
			while (i < 99 && e->filename[i] && a[i] == e->filename[i]) i++;
			name_ok = (i == 99 || !e->filename[i]) && !a[i];
		}
		else if (line[0] == 'p') page = decval(line + 5);
		else if (line[0] == 's') size = decval(line + 5);
		else if (line[0] == 'w') len = decval(line + 8);
		else if (line[0] == '0' && blocks < 256) { fp_a[blocks] = hexval(line); fp_b[blocks] = hexval(line + 11); blocks++; }
	}
	f_close(&f);
	ok = ok && name_ok && page == e->rompage && size == e->filesize && len && (u32)blocks == (len + 0x1FFFF) >> 17;
	if (ok) fp_len = len;
	return ok;
}

/* the game table entry, then the table */
const char *inst_finish(void) {
	if (w_open) { f_close(&rom); w_open = 0; }
	int first = nor_count == 0;
	/* its place in the table: kept in flash order */
	int k = 0;
	while (k < nor_count && nor_table[k].rompage < (w_addr >> 17)) k++;
	for (int i = nor_count; i > k; i--) nor_table[i] = nor_table[i - 1];
	NorGame *e = &nor_table[k];
	memset(e, 0, sizeof *e);
	const char *f = game_file(w_game);
	for (int i = 0; i < 99 && f[i]; i++) e->filename[i] = f[i];
	e->rompage = w_addr >> 17;
	e->filesize = w_need;
	e->savemode = w_save;
	if (w_addon) {   /* the kernel's mark for add-ons; reserved2: the Oxygen's own note of which */
		e->have_patch = 1;
		e->reserved2 = 0x4100 | (w_reset ? 1 : 0) | (inst_cheats ? 2 : 0);
		diag("install: add-ons written, irq words changed", 0, ast.irq_words, -1);
	}
	buf = gamedb_scratch();
	UINT got = 0;
	if (f_open(&rom, game_path(w_game), FA_READ) == FR_OK) {   /* the header's title and code */
		f_lseek(&rom, 0xA0);
		f_read(&rom, e->gamename, 16, &got);
		f_close(&rom);
	}
	int r = table_save(nor_table);
	diag("install: game table written: 0 = ok, its place", 0, r, k);
	if (r) {   /* the table as it was */
		for (int i = k; i < nor_count; i++) nor_table[i] = nor_table[i + 1];
		memset(&nor_table[nor_count], 0, sizeof(NorGame));
		return "Game table write failed";
	}
	for (int g = 0; g < game_n; g++) if (game_nor(g) >= k) game_set_nor(g, game_nor(g) + 1);   /* the games after it moved down one */
	nor_count++;
	diag("install: pieces fixed by a second pulse, blocks tried again", 0, inst_fixed, inst_retried);
	rec_save(e, (w_end + 63) & ~63u);
	int g = gamedb_add_nor(k, e->filename, e->filesize);
	if (g >= 0) installed_flag[g] = 1;
	if (first && nor_settings[64] != w_save) {   /* the kernel's Set_saveMODE, for the first game */
		u16 *set = gamedb_scratch();
		nor_read(0x7C0000, set, 0x200);
		set[64] = w_save;
		int s = info_write(0x7C0000, set, 0x200);
		diag("install: first game, settings save type written: 0 = ok", 0, s, -1);
		if (!s) nor_settings[64] = w_save;
	}
	diag_save();
	return 0;
}

/* ---------------------------------------------------------------- taking games off */
/* The kernel's delete, for any game (alpha 7): its entry removed, its first block erased.
   The table is written first: if the erase then fails, the cart just has unused data
   where the game was, which the next write there erases anyway. Its place is free for
   the next game that fits. */
const char *nor_delete(int k) {
	if (k < 0 || k >= nor_count) return "Not on the cart";
	if (nor_id() != 0x223D) return "Flash not recognized";
	u32 page = nor_table[k].rompage;
	diag("delete: game, page", nor_table[k].filename, page, -1);
	static NorGame keep EWRAM_BSS;
	keep = nor_table[k];
	for (int i = k; i < MAX_NOR - 1; i++) nor_table[i] = nor_table[i + 1];
	memset(&nor_table[MAX_NOR - 1], 0, sizeof(NorGame));
	int r = table_save(nor_table);
	diag("delete: game table written: 0 = ok", 0, r, -1);
	if (r) {   /* put it back as it was */
		for (int i = MAX_NOR - 1; i > k; i--) nor_table[i] = nor_table[i - 1];
		nor_table[k] = keep;
		diag_save();
		return "Game table write failed";
	}
	nor_count--;
	for (int g = 0; g < game_n; g++) {   /* the game list follows the table's new order */
		int n = game_nor(g);
		if (n == k) { game_set_nor(g, -1); installed_flag[g] = 0; }
		else if (n > k) game_set_nor(g, n - 1);
	}
	rec_forget(page);
	int e = nor_erase_block(page << 17);
	if (e == 4) e = nor_erase_block(page << 17);   /* once more before calling it bad */
	if (e == 4) health_mark(page << 17, 0);
	diag("delete: first block erased: 0 = ok", 0, e, -1);
	diag_save();
	return 0;
}

/* the last game in flash (the official kernel's only choice) */
const char *nor_delete_last(void) {
	int k = -1;
	for (int i = 0; i < nor_count; i++) if (k < 0 || nor_table[i].rompage > nor_table[k].rompage) k = i;
	if (k < 0) return "No games on the cart";
	return nor_delete(k);
}

/* Erase all: the table emptied, then each game's first block erased, a game at a time */
static u16 erase_pages[MAX_NOR];
static int erase_i, erase_n;
const char *nor_erase_all_begin(void) {
	if (nor_id() != 0x223D) return "Flash not recognized";
	erase_n = nor_count; erase_i = 0;
	for (int i = 0; i < erase_n; i++) erase_pages[i] = nor_table[i].rompage;
	memset(nor_table, 0, sizeof(NorGame) * MAX_NOR);
	int r = table_save(nor_table);
	diag("erase all: games, table written (0 = ok)", 0, erase_n, r);
	diag_save();
	if (r) {   /* read back what the flash has now */
		table_load(nor_table);
		return "Game table write failed";
	}
	for (int g = 0; g < game_n; g++) if (game_nor(g) >= 0) { game_set_nor(g, -1); installed_flag[g] = 0; }
	nor_count = 0;
	return 0;
}
/* 1 done, 0 more */
int nor_erase_all_step(void) {
	if (erase_i >= erase_n) return 1;
	rec_forget(erase_pages[erase_i]);
	int e = nor_erase_block((u32)erase_pages[erase_i] << 17);
	if (e == 4) e = nor_erase_block((u32)erase_pages[erase_i] << 17);
	if (e == 4) health_mark((u32)erase_pages[erase_i] << 17, 0);
	if (e) diag("erase all: a block erase didn't finish or isn't blank, page", 0, erase_pages[erase_i], e);
	erase_i++;
	return erase_i >= erase_n;
}
int nor_erase_all_progress(int *total) { *total = erase_n; return erase_i; }

/* ---------------------------------------------------------------- checking the games on the cart
   Read only. A game with an install record (written by alpha 6.4 or later) is checked
   against it: each block's fingerprint, read at the cart's default speed and at the speed
   games read it. Older games are compared with their ROM on the SD card, with the same
   changes writing makes (the Classic NES and DBZ patches; for games written with add-ons,
   the jump at the start, the interrupt-handler words and the add-on itself are let be).
   - a block that reads wrong, and the same wrong way on a second read: it differs. It's
     marked bad (new games step over it) and it can be repaired;
   - a block that reads wrong once but right (or differently) the second time, or wrong only
     at game speed: it reads unsteadily. Not marked, but it can be repaired (rewritten);
   - most of a game differs from the SD's ROM: it's probably another ROM (nothing marked). */
#define CK_SD   CHUNK                 /* SD piece in the scratch buffer */
#define CK_NOR  0x1000                /* flash half-piece after it */
static int ck_i, ck_n, ck_open, ck_active, ck_rec, ck_addon, ck_official;
static u32 ck_base, ck_size, ck_off, ck_trim, ck_fs;
static u8 ck_diff[32] EWRAM_BSS, ck_unst[32] EWRAM_BSS;   /* a bit per 128 KB block of the game (up to 32 MB) */
static u8 ck_state[MAX_NOR] EWRAM_BSS;
static u16 ck_bad[MAX_NOR] EWRAM_BSS, ck_shaky[MAX_NOR] EWRAM_BSS;
u32 chk_done_bytes, chk_total_bytes;
#define REP_MAX 64
static u8 rep_nor[REP_MAX] EWRAM_BSS, rep_res[REP_MAX] EWRAM_BSS;   /* blocks to repair: game, and how it went */
static u16 rep_blk[REP_MAX] EWRAM_BSS;
static int rep_n;

int chk_state(int i, int *bad) { if (bad) *bad = ck_bad[i]; return ck_state[i]; }
int chk_shaky(int i) { return ck_shaky[i]; }
int chk_current(void) { return ck_i; }
int chk_repairable(void) { return rep_n; }
int chk_block(void) { return ck_active ? (int)(ck_off >> 17) : 0; }   /* how far into the game being checked */

void chk_begin(void) {
	ck_n = nor_count; ck_i = 0; ck_open = 0; ck_active = 0; rep_n = 0;
	chk_done_bytes = 0; chk_total_bytes = 0;
	for (int i = 0; i < ck_n; i++) {
		ck_state[i] = CK_WAITING; ck_bad[i] = 0; ck_shaky[i] = 0;
		chk_total_bytes += nor_table[i].filesize;
	}
	diag("check: games", 0, ck_n, (int)(chk_total_bytes >> 20));
}

static int bits(const u8 *b) { int n = 0; for (int i = 0; i < 32; i++) for (int k = 0; k < 8; k++) n += b[i] >> k & 1; return n; }

static void ck_close(int state) {
	if (ck_open) { f_close(&rom); ck_open = 0; }
	ck_active = 0;
	NorGame *e = &nor_table[ck_i];
	int nb = (ck_size + 0x1FFFF) >> 17, nd = bits(ck_diff), nu = bits(ck_unst);
	if (state == CK_DONE) {
		int lim = nb / 10 > 2 ? nb / 10 : 2;
		if (!ck_rec && nd > lim) state = CK_OTHER_ROM;   /* most of it differs: not the same ROM */
		if (state == CK_DONE)
			for (int b = 0; b < nb && b < 256; b++) {
				int d = ck_diff[b >> 3] >> (b & 7) & 1, u = ck_unst[b >> 3] >> (b & 7) & 1;
				if (d) { health_mark(ck_base + ((u32)b << 17), 1); ck_bad[ck_i]++; }
				else if (u) ck_shaky[ck_i]++;
				if ((d || u) && rep_n < REP_MAX) { rep_nor[rep_n] = ck_i; rep_blk[rep_n] = b; rep_res[rep_n] = 0; rep_n++; }
			}
		if (state == CK_DONE) state = ck_bad[ck_i] ? CK_BAD : ck_shaky[ck_i] ? CK_SHAKY : CK_OK;
	}
	ck_state[ck_i] = state;
	diag("check: game, blocks differing, reading unsteadily", e->filename, nd, nu);
	ck_i++;
}

/* the game's ROM on the SD card, opened, with what writing it needed to know (the Classic
   NES check, where the add-on is). 0 = no ROM. Also used by the repair. */
static int src_open(int k) {
	NorGame *e = &nor_table[k];
	int g = -1;
	for (int i = 0; i < game_n; i++) if (game_nor(i) == k) g = i;
	ck_base = (u32)e->rompage << 17;
	ck_addon = e->have_patch != 0;
	ck_official = ck_addon && (e->reserved2 & 0xFF00) != 0x4100;
	ck_trim = 0xFFFFFFFF;
	if (ck_addon) {   /* where the add-on is, from the jump the flash starts with */
		u16 w[2];
		nor_read_game(ck_base, w, 4, 0);
		u32 w0 = w[0] | (u32)w[1] << 16;
		if (w0 >> 24 == 0xEA) ck_trim = (w0 & 0xFFFFFF) * 4 + 8;
#ifdef FAKE_TRIM
		ck_trim = FAKE_TRIM;
#endif
	}
	ck_fs = 0;
	if (g < 0 || !game_path(g) || f_open(&rom, game_path(g), FA_READ) != FR_OK) return 0;
	ck_open = 1;
	ck_fs = f_size(&rom);
	/* as inst_begin: the game code and the Classic NES check */
	buf = gamedb_scratch();
	UINT got = 0;
	f_read(&rom, buf, CK_SD, &got);
	for (int i = 0; i < 4; i++) w_code[i] = buf[0xAC + i];
	nes_3032 = 0;
	check_nes((const u32 *)buf);
	if (is_nes) {
		u32 at = (nes_word17 - 0x08000000) / 4 - 1, w = 0;
		if (nes_word17 >= 0x08000000 && at * 4 + 4 <= ck_fs && f_lseek(&rom, at * 4) == FR_OK && f_read(&rom, &w, 4, &got) == FR_OK && got == 4)
			nes_3032 = w == 0x3032;
	}
	f_lseek(&rom, 0);
	return 1;
}

static int ck_start(void) {
	NorGame *e = &nor_table[ck_i];
	ck_logs = 0; memset(ck_diff, 0, sizeof ck_diff); memset(ck_unst, 0, sizeof ck_unst);
	ck_state[ck_i] = CK_CHECKING;
	int have = src_open(ck_i);
	ck_rec = rec_load(e);
	ck_size = ck_rec ? fp_len : e->filesize;
	if (!ck_rec && have && ck_fs < ck_size) ck_size = ck_fs;
	diag("check: game, page, record (1 = yes)", e->filename, e->rompage, ck_rec);
	diag("  table size, SD size, size checked", 0, (int)e->filesize, (int)ck_fs);
	diag("  ", 0, (int)ck_size, -1);
	if (!ck_rec && !have) { chk_done_bytes += e->filesize; ck_close(CK_NO_ROM); return 0; }
	if (ck_rec && ck_open) { f_close(&rom); ck_open = 0; }   /* the record is all it needs */
	ck_active = 1;
	ck_off = 0;
	return 1;
}

/* does the flash word n (at ROM offset at) count as the same as the ROM's? */
static int ck_same(u32 at, u32 sd, u32 nor) {
	if (sd == nor) return 1;
	if (!ck_addon) return 0;
	if (at == 0) return 1;                                                  /* the jump to the add-on */
	if (at >= ck_trim && at < ck_trim + 0x2000) return 1;                  /* the add-on */
	if ((sd == 0x3007FFC || sd == 0x3FFFFFC) && nor == 0x3007FF4) return 1;   /* the handler words */
	if (ck_official && at < 0x1000 && nor == sd - 0x80) return 1;          /* the official one's stack move */
	return 0;
}

/* the first word of a 4 KB half that differs, or -1 */
static int ck_cmp(u32 off, const u32 *sd, const u32 *nb, u32 lim) {
	for (u32 i = 0; i < lim / 4; i++) if (!ck_same(off + i * 4, sd[i], nb[i])) return (int)i;
	return -1;
}

/* Compares one 4 KB half of the SD piece with the flash and marks the block. A difference
   at the cart's default speed is read once more: if it's gone the second time, the block
   only reads unsteadily; if it's still there, it differs. The first few are logged: where
   (the offset in the ROM), what the ROM has, what each read got. */
static void ck_half(u32 off, const u32 *sd, int fast) {
	u32 *nb = (u32 *)((u8 *)gamedb_scratch() + CK_SD);
	nor_read_game(ck_base + off, (u16 *)nb, CK_NOR, fast);
#ifdef FAKE_CHECK   /* emulator test: the flash holds the SD's ROM, with one bad and one shaky block */
	for (u32 i = 0; i < CK_NOR / 4; i++) nb[i] = sd[i];
	if (ck_i == FAKE_CHECK && off == 0x1000) nb[7] ^= 0x10;
	if (fast && ck_i == FAKE_CHECK && off == 0x23000) nb[100] ^= 1;
#endif
	u32 lim = ck_size - off < CK_NOR ? ck_size - off : CK_NOR;
	int b = off >> 17;
	if (b >= 256) return;
	int i = ck_cmp(off, sd, nb, lim);
	if (i < 0) return;
	u32 got1 = nb[i], got2 = got1;
	int again = -1;
	if (!fast) {
		nor_read_game(ck_base + off, (u16 *)nb, CK_NOR, 0);
#ifdef FAKE_CHECK
		for (u32 k = 0; k < CK_NOR / 4; k++) nb[k] = sd[k];
		if (ck_i == FAKE_CHECK && off == 0x1000) nb[7] ^= 0x10;
#endif
		again = ck_cmp(off, sd, nb, lim);
		got2 = nb[i];
	}
	if (ck_logs < 4) {
		ck_logs++;
		diag(fast ? "check: differs at game speed: ROM offset, block" : "check: differs: ROM offset, block", 0, (int)(off + i * 4), (int)((ck_base + off) >> 17));
		char t[96], *p = t;   /* (alpha 6.3 had 64 here, too small: it overran) */
		p = hx(ck_cat(p, "ROM "), sd[i]); p = hx(ck_cat(p, ", read 1 "), got1);
		if (!fast) { p = hx(ck_cat(p, ", read 2 "), got2); ck_cat(p, again < 0 ? " (right)" : got2 == got1 ? " (same)" : ""); }
		diag("  words:", t, -1, -1);
	}
	if (fast || again < 0 || nb[i] != got1) ck_unst[b >> 3] |= 1 << (b & 7);
	else ck_diff[b >> 3] |= 1 << (b & 7);
}

/* one block against the record: read at both speeds, a second read if the first is off */
static void rec_block(u32 b) {
	u32 len = fp_len - (b << 17) < 0x20000 ? fp_len - (b << 17) : 0x20000;
	u32 *nb = (u32 *)gamedb_scratch();
	u32 a1 = 0, x1 = 0, a2 = 0, x2 = 0;
	for (u32 o = 0; o < len; o += CK_NOR) {
		u32 n = len - o < CK_NOR ? len - o : CK_NOR;
		nor_read_game(ck_base + (b << 17) + o, (u16 *)nb, n, 0);
		fp_run(&a1, &x1, nb, n / 4);
		nor_read_game(ck_base + (b << 17) + o, (u16 *)nb, n, 1);
		fp_run(&a2, &x2, nb, n / 4);
	}
	int d1 = a1 != fp_a[b] || x1 != fp_b[b], d2 = a2 != fp_a[b] || x2 != fp_b[b];
	if (d1) {
		u32 a3 = 0, x3 = 0;
		for (u32 o = 0; o < len; o += CK_NOR) {
			u32 n = len - o < CK_NOR ? len - o : CK_NOR;
			nor_read_game(ck_base + (b << 17) + o, (u16 *)nb, n, 0);
			fp_run(&a3, &x3, nb, n / 4);
		}
		int same = a3 == a1 && x3 == x1;
		diag(same ? "check: block differs from the record (twice the same): block" : "check: block reads unsteadily (reads differ): block", 0, (int)((ck_base >> 17) + b), -1);
		if (same) ck_diff[b >> 3] |= 1 << (b & 7);
		else ck_unst[b >> 3] |= 1 << (b & 7);
	} else if (d2) {
		diag("check: block reads wrong at game speed: block", 0, (int)((ck_base >> 17) + b), -1);
		ck_unst[b >> 3] |= 1 << (b & 7);
	}
	chk_done_bytes += len;
}

/* 1 all checked, 0 more */
int chk_step(void) {
	while (ck_i < ck_n && !ck_active) {
		if (!ck_start()) continue;
	}
	if (ck_i >= ck_n) return 1;
	if (ck_rec) {   /* a block at a time */
		rec_block(ck_off >> 17);
		ck_off += 0x20000;
		if (ck_off >= ck_size) ck_close(CK_DONE);
		return ck_i >= ck_n;
	}
	buf = gamedb_scratch();
	UINT got = 0;
	if (f_read(&rom, buf, CK_SD, &got) != FR_OK || got == 0) { ck_close(CK_NO_ROM); return ck_i >= ck_n; }
	for (u32 i = got; i < CK_SD; i++) buf[i] = 0xFF;
	c_off = ck_off; c_len = CK_SD;
	if (ck_off == 0) check_nes((const u32 *)buf);
	patch_nes();
	patch_dbz();
	for (u32 h = 0; h < CK_SD && ck_off + h < ck_size; h += CK_NOR) {
		int b = (ck_off + h) >> 17;
		ck_half(ck_off + h, (const u32 *)(buf + h), 0);
		if (b < 256 && !(ck_diff[b >> 3] >> (b & 7) & 1)) ck_half(ck_off + h, (const u32 *)(buf + h), 1);
	}
	ck_off += CK_SD;
	chk_done_bytes += CK_SD;
	if (ck_off >= ck_size) ck_close(CK_DONE);
	return ck_i >= ck_n;
}

void chk_cancel(void) {
	if (ck_open) { f_close(&rom); ck_open = 0; }
	ck_active = 0;
	for (int i = ck_i; i < ck_n; i++) if (ck_state[i] == CK_WAITING || ck_state[i] == CK_CHECKING) ck_state[i] = CK_STOPPED;
	ck_i = ck_n;
	diag("check: stopped", 0, -1, -1);
}

/* ---------------------------------------------------------------- repairing blocks
   After a check: each block that differed or read unsteadily is written again where it is,
   from the game's ROM on the SD card (with the same patches; the irq words as the add-on
   changes them). Before anything is erased, the block is rebuilt once and compared:
   - with the install record if there is one: the rebuilt block must match it exactly;
   - if not: it must match what the flash has now except for a few words (at most 64), or
     the flash must be blank there (a repair cut short).
   Blocks that hold the add-on itself (the game's first block and the add-on's own) aren't
   repaired. Then the block is erased (twice if needed) and written, with the second-pulse
   fix for words that don't take. A repaired block that was marked bad is unmarked. */
static int rp_i, rp_step_n, rp_have, rp_bad_words, rp_nonblank;
static u32 rp_a, rp_x, rp_blen;
const char *rep_why;
int rep_done, rep_ok;
enum { RP_OK = 1, RP_FAILED = 2 };
int rep_state(int nor_i) {   /* 0 nothing to do, 1 to do, 2 repaired, 3 not repaired */
	int any = 0, bad = 0, good = 0;
	for (int i = 0; i < rep_n; i++) if (rep_nor[i] == nor_i) { any = 1; if (rep_res[i] == RP_OK) good++; else if (rep_res[i] == RP_FAILED) bad++; }
	return !any ? 0 : bad ? 3 : good ? 2 : 1;
}

/* the block being repaired: its game (table index) and block in the game; 0 = none */
int rep_where(int *nor_i, int *blk) { if (rp_i >= rep_n) return 0; *nor_i = rep_nor[rp_i]; *blk = rep_blk[rp_i]; return 1; }

void rep_begin(void) { rp_i = 0; rp_step_n = 0; rep_done = 0; rep_ok = 0; rep_why = 0; diag("repair: blocks", 0, rep_n, -1); }

/* the 8 KB at game offset off, as writing made it, into buf */
static void rp_make(u32 off) {
	buf = gamedb_scratch();
	UINT got = 0;
	if (off < ck_fs && f_lseek(&rom, off) == FR_OK) f_read(&rom, buf, CHUNK, &got);
	for (u32 i = got; i < CHUNK; i++) buf[i] = 0xFF;
	c_off = off; c_len = CHUNK;
	patch_nes();
	patch_dbz();
	if (ck_addon) {
		u32 *w = (u32 *)buf;
		for (u32 i = 0; i < CHUNK / 4; i++) if (w[i] == 0x3007FFC || w[i] == 0x3FFFFFC) w[i] = 0x3007FF4;
	}
}

static void rp_end(int ok, const char *why) {
	rep_res[rp_i] = ok ? RP_OK : RP_FAILED;
	u32 addr = ((u32)nor_table[rep_nor[rp_i]].rompage << 17) + ((u32)rep_blk[rp_i] << 17);
	diag(ok ? "repair: block done" : "repair: block not repaired:", ok ? 0 : why, (int)(addr >> 17), -1);
	if (ok) { health_unmark(addr); rep_ok++; } else rep_why = why;
	if (ck_open) { f_close(&rom); ck_open = 0; }
	rp_i++; rp_step_n = 0; rep_done++;
}

/* a piece of the work; 1 when every block is done */
int rep_step(void) {
	if (rp_i >= rep_n) return 1;
	int k = rep_nor[rp_i];
	u32 b = rep_blk[rp_i], boff = b << 17;
	NorGame *e = &nor_table[k];
	int pieces = 0x20000 / CHUNK;
	if (rp_step_n == 0) {   /* the game's ROM and record */
		rp_have = src_open(k);
		int rec = rec_load(e);
		if (!rp_have) { rp_end(0, "No ROM on the SD card"); return 0; }
		if (ck_addon && ck_trim == 0xFFFFFFFF) { rp_end(0, "Can't tell where its add-on is"); return 0; }
		if (ck_addon && (b == 0 || b == ck_trim >> 17 || b == (ck_trim + 0x1FFF) >> 17)) { rp_end(0, "It holds the add-on"); return 0; }
		rp_blen = rec ? (fp_len - boff < 0x20000 ? fp_len - boff : 0x20000) : 0;
		if (rec && boff >= fp_len) { rp_end(0, "Past the end of the record"); return 0; }
		rp_a = rp_x = 0; rp_bad_words = 0; rp_nonblank = 0;
		rp_step_n = rec ? 1 : 1 + 64;   /* (1..16: against the record; 65..80: against the flash) */
		return 0;
	}
	if (rp_step_n >= 1 && rp_step_n <= pieces) {   /* rebuild, against the record */
		u32 o = (u32)(rp_step_n - 1) * CHUNK;
		rp_make(boff + o);
		if (o < rp_blen) fp_run(&rp_a, &rp_x, (const u32 *)buf, ((rp_blen - o < CHUNK ? rp_blen - o : CHUNK)) / 4);
		if (++rp_step_n > pieces) {
			if (rp_a != fp_a[b] || rp_x != fp_b[b]) { rp_end(0, "The ROM doesn't rebuild what was written"); return 0; }
			rp_step_n = 100;
		}
		return 0;
	}
	if (rp_step_n >= 65 && rp_step_n < 65 + pieces) {   /* rebuild, against the flash */
		u32 o = (u32)(rp_step_n - 65) * CHUNK;
		rp_make(boff + o);
		u32 *nb = (u32 *)((u8 *)gamedb_scratch() + CHUNK);
		for (u32 h = 0; h < CHUNK; h += CK_NOR) {
			nor_read_game(ck_base + boff + o + h, (u16 *)nb, CK_NOR, 0);
			const u32 *w = (const u32 *)(buf + h);
#ifdef FAKE_CHECK   /* emulator test: the flash has the ROM, but for one word */
			for (u32 i = 0; i < CK_NOR / 4; i++) nb[i] = w[i];
			if (o + h == 0x1000) nb[7] ^= 0x10;
#endif
			for (u32 i = 0; i < CK_NOR / 4; i++) {
				if (nb[i] != 0xFFFFFFFF) rp_nonblank++;
				if (nb[i] != w[i]) rp_bad_words++;
			}
		}
		if (++rp_step_n >= 65 + pieces) {
			diag("repair: words that differ from the rebuilt block, flash words not blank", 0, rp_bad_words, rp_nonblank);
			if (rp_bad_words > 64 && rp_nonblank) { rp_end(0, "Too different from the ROM to repair safely"); return 0; }
			rp_step_n = 100;
		}
		return 0;
	}
	if (rp_step_n == 100 || rp_step_n == 200) {   /* erase (200: the second try at the whole block) */
		u32 addr = ck_base + boff;
		int er = nor_erase_block(addr);
		if (er == 4) er = nor_erase_block(addr);
		diag("repair: block erased: 0 = ok", 0, (int)(addr >> 17), er);
		if (er) { rp_end(0, "The block didn't erase"); return 0; }
		rp_step_n = rp_step_n == 100 ? 101 : 201;
		return 0;
	}
	if ((rp_step_n > 100 && rp_step_n <= 100 + pieces) || (rp_step_n > 200 && rp_step_n <= 200 + pieces)) {   /* write */
		int base = rp_step_n > 200 ? 200 : 100;
		u32 o = (u32)(rp_step_n - base - 1) * CHUNK;
		rp_make(boff + o);
		u32 at = ck_base + boff + o;
		int er = nor_program_ex(at, (const u16 *)buf, CHUNK, 0);
		if (er == 1) er = fix_words(at, CHUNK);
		if (er) {
			if (base == 100) { rp_step_n = 200; return 0; }   /* the whole block once more */
			rp_end(0, "The block didn't take the write");
			return 0;
		}
		if (++rp_step_n > base + pieces) rp_end(1, 0);
		return 0;
	}
	rp_end(0, "?");
	return 0;
}
