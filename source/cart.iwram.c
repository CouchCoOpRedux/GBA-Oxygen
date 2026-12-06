/*
 * Oxygen - the cart's hardware, the official kernel's way.
 *
 * Every routine here is a port of the official EZ-Flash Air kernel
 * (ezflash-team/air-kernel, Ezcard_OP.c, Apache-2.0), keeping its register
 * sequences exactly. Each cart command is the FPGA unlock sequence, one
 * register write, then the lock write.
 *
 * What is NOT here, on purpose:
 *   - no FPGA firmware update and no SPI write-enable (0x09680000).
 *   - no flash writes outside the save-info sector at 0x780000 (128 KB). That
 *     one sector is what the official kernel writes every time it starts a game
 *     (the name and size of the save it loaded) and again at the next power-on
 *     (cleared once the save is backed up to SD:/SAVER). save_info_write() has
 *     its address built in: it can't erase or program anything else. The game
 *     table, settings and the menu itself are never written.
 * Starting a game is the official kernel's Boot_NOR_game: load the save into
 * the cart's save chip, record it in the save-info sector, send the save
 * parameters, switch the ROM page, reset.
 *
 * Runs from IWRAM (ARM) with interrupts off, so nothing is fetched from the
 * cart while its SD window is switched on.
 */
#include <gba_types.h>

/* the last game-area erase or program that went wrong: words off, the first one (its
   offset from the block or piece, what was wanted, what was read) */
u32 nf_n, nf_at, nf_want, nf_got;

#define R16(a) (*(volatile u16 *)(a))
#define IME R16(0x04000208)
/* The official kernel never changes WAITCNT, so the cart is always driven at the
   GBA's default timing when it talks to the FPGA. The menu runs faster settings
   for drawing; every routine below switches back to the default while it works. */
#define WAITCNT_REG R16(0x04000204)
#define CART_BEGIN u16 ime = IME, ws = WAITCNT_REG; IME = 0; WAITCNT_REG = 0
#define CART_END   WAITCNT_REG = ws; IME = ime

static void unlock(void) {
	R16(0x09FE0000) = 0xD200;
	R16(0x08000000) = 0x1500;
	R16(0x08020000) = 0xD200;
	R16(0x08040000) = 0x1500;
}
static void lock(void) { R16(0x09FC0000) = 0x1500; }
static void reg(u32 addr, u16 v) { unlock(); R16(addr) = v; lock(); }

/* the official delay() runs from the cart in Thumb; this ARM loop is faster, so it counts 8x */
static void delay(u32 n) { for (volatile u32 i = n * 8; i; --i) ; }

static int wait_response(void) {
	for (u32 n = 0; n < 0x100000; n++)
		if (R16(0x09E00000) != 0xEEE1) return 0;
	return 1;   /* timed out */
}

/* ---------------------------------------------------------------- SD card */
#ifdef SD_FAKE
/* Emulator test build only: a FAT card image appended to the ROM at 1 MB, read in place;
   writes go to a small overlay in RAM. Never part of a kernel build. */
#include <gba_base.h>

#ifndef FAKE_OVL
#define FAKE_OVL 64
#endif
#define OVL FAKE_OVL
static u32 ovl_lba[OVL];
static u8 ovl_data[OVL][512] EWRAM_BSS;
static int ovl_n;
static u8 *ovl_find(u32 lba) { for (int i = 0; i < ovl_n; i++) if (ovl_lba[i] == lba) return ovl_data[i]; return 0; }
u32 sd_cmds;
u32 fake_cmds;   /* card commands, for the power-on test: real ones cost ~1 ms each (1-4 sectors) */
int sd_read(u32 lba, u32 count, u8 *buf) {
	const u8 *img = (const u8 *)0x08100000;
	fake_cmds += (count + 3) / 4;
	sd_cmds += (count + 3) / 4;
	for (u32 k = 0; k < count; k++) {
		const u8 *src = ovl_find(lba + k);
		if (!src) src = img + (lba + k) * 512;
		for (int i = 0; i < 512; i++) buf[k * 512 + i] = src[i];
	}
	return 0;
}
int sd_write(u32 lba, u32 count, const u8 *buf) {
	for (u32 k = 0; k < count; k++) {
		u8 *dst = ovl_find(lba + k);
		if (!dst) { if (ovl_n == OVL) return 1; ovl_lba[ovl_n] = lba + k; dst = ovl_data[ovl_n++]; }
		for (int i = 0; i < 512; i++) dst[i] = buf[k * 512 + i];
	}
	return 0;
}
u16 fpga_version(void) { return 0xC003; }
void rtc_status(u16 on) { (void)on; }
void sd_off(void) { }
#ifdef FAKE_SAVE_FLAG   /* test: a game was "played" with a 512-byte save */
static u16 fake_save_info[0x100] EWRAM_DATA = { 0x11, 1, 'T' | 'e' << 8, 's' | 't' << 8, '.' | 's' << 8, 'a' | 'v' << 8, 0 };
#else
static u16 fake_save_info[0x100] EWRAM_BSS;
#endif
/* writes: the info sectors go to RAM copies; game blocks are counted, not kept */
static u8 fake_table[8448] EWRAM_BSS, fake_set[512] EWRAM_BSS;
static int fake_init;
extern const u8 fake_nor_info[8448], fake_settings[512];
static void fake_start(void) {
	if (fake_init) return;
	fake_init = 1;
	for (int i = 0; i < 8448; i++) fake_table[i] = fake_nor_info[i];
	for (int i = 0; i < 512; i++) fake_set[i] = fake_settings[i];
}
u32 fake_erases, fake_programs;
u16 nor_id(void) { return 0x223D; }
int info_write(u32 sector, const u16 *buf, u32 bytes);
int info_write_at(u32 sector, u32 off, const u16 *buf, u32 bytes, int erase) { (void)erase; return off ? 0 : info_write(sector, buf, bytes); }
int info_write(u32 sector, const u16 *buf, u32 bytes) {
	fake_start();
	u8 *d = sector == 0x780000 ? (u8 *)fake_save_info : sector == 0x7A0000 ? fake_table : sector == 0x7C0000 ? fake_set : 0;
	if (!d) return 3;
	for (u32 i = 0; i < bytes; i++) d[i] = ((const u8 *)buf)[i];
	return 0;
}
#ifdef FAKE_BAD_BLOCK   /* test: this block won't erase to blank */
int nor_erase_block(u32 addr) { if (addr < 0x800000 || addr >= 0x8000000 || (addr & 0x1FFFF)) return 3; fake_erases++; return addr == FAKE_BAD_BLOCK ? 4 : 0; }
#else
int nor_erase_block(u32 addr) { if (addr < 0x800000 || addr >= 0x8000000 || (addr & 0x1FFFF)) return 3; fake_erases++; return 0; }
#endif
/* the game area: the emulator has none, so every byte is 0x5A (a check finds the games differ) */
int nor_read_game(u32 addr, u16 *dst, u32 bytes, int fast) {
	(void)fast;
	if (addr < 0x800000 || addr + bytes > 0x8000000 || (addr >> 23) != ((addr + bytes - 1) >> 23)) return 3;
	for (u32 i = 0; i < bytes / 2; i++) dst[i] = 0x5A5A;
	return 0;
}
int nor_program(u32 addr, const u16 *buf, u32 bytes) {
	(void)buf;
	if (addr < 0x800000 || addr + bytes > 0x8000000 || (addr & 63) || (bytes & 63) || (addr >> 17) != ((addr + bytes - 1) >> 17)) return 3;
	fake_programs++; return 0;
}
int nor_program_ex(u32 addr, const u16 *buf, u32 bytes, int fix) {
#ifdef FAKE_WEAK   /* test: the first piece of every block needs a second pulse */
	static u32 last = 0;
	if (!fix && (addr & 0x1FFFF) == 0 && addr != last) { last = addr; nf_n = 1; nf_at = 0x7A4; nf_want = 0x3A30; nf_got = 0xBA30; return 1; }
	if (fix) return 0;
#endif
	(void)fix; return nor_program(addr, buf, bytes);
}
void sram_read(int bank, u32 off, u8 *dst, u32 n) { (void)bank; for (u32 i = 0; i < n; i++) dst[i] = ((volatile u8 *)0x0E000000)[(off + i) & 0x7FFF]; }
void sram_write(int bank, u32 off, const u8 *src, u32 n) { (void)bank; for (u32 i = 0; i < n; i++) ((volatile u8 *)0x0E000000)[(off + i) & 0x7FFF] = src[i]; }
void flash_bank0(void) { }
void fat_buffer_send(const u32 *buf) { (void)buf; }
void nor_read(u32 offset, u16 *dst, u32 bytes) {
	fake_start();
	const u8 *src = offset == 0x7A0000 ? fake_table : offset == 0x7C0000 ? fake_set :
	                offset == 0x780000 ? (const u8 *)fake_save_info : 0;
	u8 *d = (u8 *)dst;
	for (u32 i = 0; i < bytes; i++) d[i] = src ? src[i] : offset >= 0x780000 && offset < 0x7E0000 ? 0 : 0xFF;   /* (0: the journal sees no room, so it writes as the official kernel) */
}
#else
u32 sd_cmds;   /* card commands so far, for the power-on log */
int sd_read(u32 lba, u32 count, u8 *buf) {
	sd_cmds += (count + 3) / 4;
	CART_BEGIN;
	int err = 0;
	reg(0x09400000, 1);                      /* SD on */
	for (u32 i = 0; i < count; i += 4) {
		u32 blocks = count - i > 4 ? 4 : count - i;
		int tries = 2;
		for (;;) {
			unlock();
			R16(0x09600000) = (lba + i) & 0xFFFF;
			R16(0x09620000) = (lba + i) >> 16;
			R16(0x09640000) = blocks;
			lock();
			reg(0x09400000, 3);              /* read state */
			int t = wait_response();
			reg(0x09400000, 1);
			if (!t) break;
			if (--tries == 0) { err = 1; break; }
			delay(5000);
		}
		if (err) break;
		volatile u16 *src = (volatile u16 *)0x09E00000;
		u16 *dst = (u16 *)(buf + i * 512);
		for (u32 k = 0; k < blocks * 256; k++) dst[k] = src[k];
	}
	reg(0x09400000, 0);                      /* SD off */
	CART_END;
	return err;
}

int sd_write(u32 lba, u32 count, const u8 *buf) {
	CART_BEGIN;
	int err = 0;
	reg(0x09400000, 1);
	reg(0x09400000, 3);
	for (u32 i = 0; i < count; i += 4) {
		u32 blocks = count - i > 4 ? 4 : count - i;
		volatile u16 *dst = (volatile u16 *)0x09E00000;
		const u16 *src = (const u16 *)(buf + i * 512);
		for (u32 k = 0; k < blocks * 256; k++) dst[k] = src[k];
		unlock();
		R16(0x09600000) = (lba + i) & 0xFFFF;
		R16(0x09620000) = (lba + i) >> 16;
		R16(0x09640000) = 0x8000 + blocks;   /* write */
		lock();
		if (wait_response()) { err = 1; break; }
	}
	delay(3000);
	reg(0x09400000, 0);
	CART_END;
	return err;
}


/* ---------------------------------------------------------------- read-only cart info */
u16 fpga_version(void) {
	CART_BEGIN;
	reg(0x09660000, 1);                      /* SPI on (read) */
	u16 v = R16(0x09E00000);
	reg(0x09660000, 0);
	CART_END;
	return v;
}

void sd_off(void) { CART_BEGIN; reg(0x09400000, 0); CART_END; }

/* RTC visible to the menu, as the kernel sets it at power-on */
void rtc_status(u16 on) { CART_BEGIN; reg(0x096A0000, on); CART_END; }

/* NOR flash, read through the 0x09000000 window (the kernel's FlashBase_S98) */
void nor_read(u32 offset, u16 *dst, u32 bytes) {
	CART_BEGIN;
	volatile u16 *src = (volatile u16 *)(0x09000000 + offset);
	for (u32 i = 0; i < bytes / 2; i++) dst[i] = src[i];
	CART_END;
}

/* ---------------------------------------------------------------- writing the cart's flash
   Two kinds of writes, both the official kernel's:
   - the three info sectors at 0x780000 (save info), 0x7A0000 (game table), 0x7C0000
     (settings): erase, then program word by word (Save_info_2_NOR);
   - games, from 8 MB (0x800000) to the end of the 128 MB flash: 128 KB blocks erased
     (Block_Erase) and programmed 64 bytes at a time (WriteFlash_with64word).
   Each function checks its address range itself, reads back what it wrote, and gives up
   instead of hanging if the flash doesn't finish. Nothing here can touch the menu
   (0..0x77FFFF) or the FPGA's firmware. */
#define FLASH ((volatile u16 *)0x09000000)
#define GAMES_START 0x00800000
#define GAMES_END   0x08000000

/* a flash erase or program is done when two reads in a row agree (the official check);
   gives up after about a minute instead of hanging (a block erase takes under 4 s) */
static int settle(volatile u16 *a) {
	for (u32 n = 0; n < 50000000; n++) { u16 v1 = *a, v2 = *a; if (v1 == v2) return 0; }
	return 1;
}

#ifndef SD_FAKE
/* which 8 MB of the flash the 0x09000000 window shows: the kernel's SetRompage_MODE(page, OS) */
static void flash_page(u32 addr) { reg(0x09880000, ((addr >> 23) << 12) + 1); }
static void flash_page_home(void) { reg(0x09880000, 0x0000 + 1); }   /* the kernel's gl_currentpage, OS mode */

/* the kernel's Read_S98NOR_ID: 0x223D on the Air */
u16 nor_id(void) {
	CART_BEGIN;
	FLASH[0] = 0xF0;
	FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; FLASH[0x555] = 0x90;
	u16 id = FLASH[0xE];
	FLASH[0] = 0xF0;
	CART_END;
	return id;
}

void diag(const char *msg, const char *s, int a, int b);
static u32 iw_bad_n, iw_bad_i, iw_bad_want, iw_bad_got;   /* the last read-back: words that differed, the first one */

/* reads the sector back: 1 if any word differs (iw_bad_* say which) */
static int info_verify(volatile u16 *sec, const u16 *buf, u32 bytes) {
	iw_bad_n = 0;
	for (u32 i = 0; i < bytes / 2; i++) {
		u16 got = sec[i];
		if (got != buf[i]) {
			if (!iw_bad_n) { iw_bad_i = i; iw_bad_want = buf[i]; iw_bad_got = got; }
			iw_bad_n++;
		}
	}
	return iw_bad_n != 0;
}

/* Writes an info sector. erase = 1: erase it, then program it. erase = 0: program again only
   the words that read back with 1s where 0s were wanted, without erasing (a word that didn't
   take fully the first time usually takes the second time, and the sector isn't worn by
   another erase). Words already right aren't programmed (after an erase that's the 0xFFFF
   ones: the same result as programming them). 0 reads back right, 1 some words differ,
   2 the flash didn't finish, 3 not an info sector, 4 a word needs a 0 turned back to 1
   (only an erase does that). */
__attribute__((noinline)) static int info_prog(u32 sector, u32 off, const u16 *buf, u32 bytes, int erase) {
	if ((sector != 0x780000 && sector != 0x7A0000 && sector != 0x7C0000) || (off & 1) || (bytes & 1) ||
	    !bytes || off + bytes > 0x20000 || (erase && off)) return 3;
	CART_BEGIN;
	volatile u16 *sec = FLASH + sector / 2;
	int err = 0;
	FLASH[0] = 0xF0;
	if (erase) {
		FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; FLASH[0x555] = 0x80;
		FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; sec[0] = 0x30;   /* erase the sector */
		if (settle(sec)) err = 2;
	}
	volatile u16 *at = sec + off / 2;
	for (u32 i = 0; i < bytes / 2 && !err; i++) {
		u16 got = at[i], want = buf[i];
		if (got == want) continue;
		if ((got & want) != want) { err = 4; break; }
		FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; FLASH[0x555] = 0xA0;
		at[i] = want;
		if (settle(at + i)) err = 2;
	}
	FLASH[0] = 0xF0;
	if (!err && info_verify(sec + off / 2, buf, bytes)) err = 1;
	CART_END;
	return err;
}

/* The write. erase = 1: the sector is erased, then written from its start (as the official
   kernel does). erase = 0: written at off into a part that's blank, or only turning 1s into 0s
   (the journal's new copies and its status words, journal.c), no erase. If it doesn't read
   back the same: the words that are off are programmed again (up to 3 times, no erase).
   With erase = 1, if that can't fix it, the sector is erased and written once more. 0 = ok,
   1 didn't read back, 2 didn't finish, 3 refused, 4 (erase = 0) needs a 0 turned back to 1.
   Everything is logged. In ROM. */
__attribute__((section(".rodata.coldcode"), noinline)) int info_write_at(u32 sector, u32 off, const u16 *buf, u32 bytes, int erase) {
	int err = info_prog(sector, off, buf, bytes, erase);
	if (err != 1) return err;
	diag("info sector didn't read back: sector, words differing", 0, sector + off, iw_bad_n);
	diag("  first one: word", 0, iw_bad_i, -1);
	diag("  wanted, got", 0, iw_bad_want, iw_bad_got);
	for (int tries = 0; err == 1 && tries < 3; tries++) {
		err = info_prog(sector, off, buf, bytes, 0);
		diag("  those words programmed again: 0 = ok, words still off", 0, err, err == 1 ? (int)iw_bad_n : 0);
	}
	if (erase && (err == 1 || err == 4)) {
		err = info_prog(sector, 0, buf, bytes, 1);
		diag("  erased and written again: 0 = ok", 0, err, iw_bad_n);
	}
	return err;
}
int info_write(u32 sector, const u16 *buf, u32 bytes) { return info_write_at(sector, 0, buf, bytes, 1); }

/* the kernel's Block_Erase: one 128 KB block of the game area (the boot blocks at each
   64 MB chip's ends are four 32 KB sectors), then a check it reads blank. 0 done, 2 didn't
   finish, 3 not a game block, 4 not blank after */
int nor_erase_block(u32 addr) {
	if (addr < GAMES_START || addr >= GAMES_END || (addr & 0x1FFFF)) return 3;
	CART_BEGIN;
	int err = 0;
	flash_page(addr);
	u32 off = addr & 0x7FFFFF;
	int small = addr == 0x3FE0000 || addr == 0x4000000 || addr == 0x7FE0000;
	for (u32 s = 0; s < 0x20000 && !err; s += small ? 0x8000 : 0x20000) {
		volatile u16 *a = FLASH + (off + s) / 2;
		FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; FLASH[0x555] = 0x80;
		FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; a[0] = 0x30;
		if (settle(a)) err = 2;
	}
	FLASH[0] = 0xF0;
	nf_n = 0;
	for (u32 i = 0; i < 0x10000 && err != 2; i++) {   /* blank? */
		u16 v = FLASH[off / 2 + i];
		if (v != 0xFFFF) { if (!nf_n) { nf_at = i * 2; nf_want = 0xFFFF; nf_got = v; } nf_n++; err = 4; }
	}
	flash_page_home();
	CART_END;
	return err;
}

/* the game area, read only, within one 8 MB window. fast: at the speed games read it
   (WAITCNT 0x4317) instead of the cart's default. 0 done, 3 bad address */
int nor_read_game(u32 addr, u16 *dst, u32 bytes, int fast) {
	if (addr < GAMES_START || addr + bytes > GAMES_END || (addr >> 23) != ((addr + bytes - 1) >> 23)) return 3;
	CART_BEGIN;
	flash_page(addr);
	if (fast) WAITCNT_REG = 0x4317;
	volatile u16 *src = FLASH + (addr & 0x7FFFFF) / 2;
	for (u32 i = 0; i < bytes / 2; i++) dst[i] = src[i];
	WAITCNT_REG = 0;
	flash_page_home();
	CART_END;
	return 0;
}

/* the kernel's WriteFlash_with64word, inside one 128 KB block of the game area, then a
   read-back. bytes: a multiple of 64. fix = 1: instead, program again only the words that
   read back with 1s where 0s were wanted (one program command per word, no erase): a bit
   that didn't take the first time usually takes the second time. 0 done, 1 didn't read
   back, 2 didn't finish, 3 bad address, 4 (fix) a word needs a 0 turned back to 1 */
int nor_program_ex(u32 addr, const u16 *buf, u32 bytes, int fix) {
	if (addr < GAMES_START || addr + bytes > GAMES_END || (addr & 63) || (bytes & 63) ||
	    (addr >> 17) != ((addr + bytes - 1) >> 17)) return 3;
	CART_BEGIN;
	int err = 0;
	reg(0x09880000, 0x8000 + 1); FLASH[0] = 0xF0;      /* the kernel's Chip_Reset: both chips */
	reg(0x09880000, 0x0000 + 1); FLASH[0] = 0xF0;
	flash_page(addr);
	u32 off = addr & 0x7FFFFF;
	if (!fix) {
		for (u32 k = 0; k < bytes / 64 && !err; k++) {
			volatile u16 *a = FLASH + (off + k * 64) / 2;
			const u16 *b = buf + k * 32;
			FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55;
			a[0] = 0x25; a[0] = 31;                          /* write to buffer, 32 words */
			for (int i = 0; i < 32; i++) a[i] = b[i];
			a[0] = 0x29;                                     /* program the buffer */
			if (settle(a)) err = 2;
		}
	} else {
		for (u32 i = 0; i < bytes / 2 && !err; i++) {
			volatile u16 *a = FLASH + off / 2 + i;
			u16 got = *a, want = buf[i];
			if (got == want) continue;
			if ((got & want) != want) { err = 4; break; }
			FLASH[0x555] = 0xAA; FLASH[0x2AA] = 0x55; FLASH[0x555] = 0xA0;
			*a = want;
			if (settle(a)) err = 2;
		}
	}
	FLASH[0] = 0xF0;
	if (!err) {
		nf_n = 0;
		for (u32 i = 0; i < bytes / 2; i++) {
			u16 v = FLASH[off / 2 + i];
			if (v != buf[i]) { if (!nf_n) { nf_at = (off & 0x1FFFF) + i * 2; nf_want = buf[i]; nf_got = v; } nf_n++; err = 1; }
		}
	}
	flash_page_home();
	CART_END;
	return err;
}
int nor_program(u32 addr, const u16 *buf, u32 bytes) { return nor_program_ex(addr, buf, bytes, 0); }
#endif


/* ---------------------------------------------------------------- the save chip (the kernel's SetRampage, ReadSram, WriteSram) */
void sram_read(int bank, u32 off, u8 *dst, u32 n) {
	CART_BEGIN;
	reg(0x09C00000, bank);
	for (u32 i = 0; i < n; i++) dst[i] = *(volatile u8 *)(0x0E000000 + off + i);
	reg(0x09C00000, 0);
	CART_END;
}
void sram_write(int bank, u32 off, const u8 *src, u32 n) {
	CART_BEGIN;
	reg(0x09C00000, bank);
	for (u32 i = 0; i < n; i++) *(volatile u8 *)(0x0E000000 + off + i) = src[i];
	reg(0x09C00000, 0);
	CART_END;
}
/* the kernel's Bank_Switching(0), before it loads a save */
void flash_bank0(void) {
	CART_BEGIN;
	*(volatile u8 *)0x0E005555 = 0xAA;
	*(volatile u8 *)0x0E002AAA = 0x55;
	*(volatile u8 *)0x0E005555 = 0xB0;
	*(volatile u8 *)0x0E000000 = 0;
	CART_END;
}

/* the kernel's Send_FATbuffer(buffer, 1): 1 KB of parameters into the FPGA's buffer */
void fat_buffer_send(const u32 *buf) {
	CART_BEGIN;
	reg(0x09420000, 1);
	R16(0x040000DE) = 0;
	*(volatile u32 *)0x040000D4 = (u32)buf;
	*(volatile u32 *)0x040000D8 = 0x09E00000;
	*(volatile u32 *)0x040000DC = 0x80000000 | (0x400 / 2);   /* DMA3, 16-bit */
	while (R16(0x040000DE) & 0x8000) ;
	reg(0x09420000, 3);
	reg(0x09420000, 0);
	CART_END;
}
#endif

/* ---------------------------------------------------------------- starting a game (doesn't return) */
void air_ram_reset(u32 flags);
void air_soft_reset(void) __attribute__((noreturn));
void air_hard_reset(void) __attribute__((noreturn));
/* the kernel's SetRompageWithHardReset(page, bootmode) */
void game_launch(u16 rompage, int hard) {
	IME = 0;
	R16(0x040000BA) = 0; R16(0x040000C6) = 0; R16(0x040000D2) = 0; R16(0x040000DE) = 0;   /* DMAs off */
	WAITCNT_REG = 0;
#ifndef SD_FAKE
	reg(0x096A0000, 0);             /* Set_RTC_status(gl_ingame_RTC_open_status): the kernel leaves it 0 */
	reg(0x09880000, rompage);       /* SetRompage_MODE(page, SYSTEM_MODE_GAME) */
#else
	(void)rompage;                  /* emulator: the menu restarts, which tests the reset path */
#endif
	air_ram_reset(0x01 | 0x04 | 0x08 | 0x10 | 0x20 | 0x40 | 0x80);   /* EWRAM, palette, VRAM, OAM, SIO, sound, registers */
	if (hard) air_hard_reset();
	air_soft_reset();
}

int info_write(u32 sector, const u16 *buf, u32 bytes);
int save_info_write(const u16 *buf) { return info_write(0x780000, buf, 0x200); }
