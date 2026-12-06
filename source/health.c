/*
 * Oxygen - the cart's flash health: which 128 KB blocks of the game area are bad
 *
 * A block is marked bad when writing to it doesn't read back (or doesn't erase to blank),
 * or when "Check the cart's games" finds it differs from the ROM on the SD card or reads
 * differently twice in a row. Writing then steps over bad blocks: a game goes in the first
 * run of good blocks big enough for it (install.c's inst_room).
 *
 * The list is kept on the SD card, SD:/OxygenUI/nor-health.txt, one line per bad block,
 * so it can be read, and so keeping it never writes to the cart's flash. With it, the
 * flash chip's ID: the list belongs to one cart.
 *
 * Only the game area (8 MB to 128 MB) is tracked: the menu never writes below it.
 */
#include <string.h>
#include <gba_base.h>
#include "common.h"
#include "fatfs/ff.h"

#define GAMES_START 0x00800000
#define GAMES_END   0x08000000
#define HEALTH_TXT HOME "/nor-health.txt"
u16 nor_id(void);

static u8 bad[GAMES_END >> 17 >> 3] EWRAM_BSS;   /* a bit per 128 KB block, all 128 MB */
static u8 why_check[GAMES_END >> 17 >> 3] EWRAM_BSS;   /* found by the check (else by a write) */
int health_bad_n;

static int blk(u32 addr) { return addr >> 17; }
int health_is_bad(u32 addr) { int b = blk(addr); return addr >= GAMES_START && addr < GAMES_END && (bad[b >> 3] >> (b & 7) & 1); }

static u32 hex(const char *p) {
	u32 v = 0;
	if (p[0] == '0' && (p[1] | 0x20) == 'x') p += 2;
	for (;; p++) {
		int c = *p, d = c >= '0' && c <= '9' ? c - '0' : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1;
		if (d < 0) return v;
		v = v * 16 + d;
	}
}

/* at power-on, after the SD card is mounted */
void health_load(void) {
	memset(bad, 0, sizeof bad); memset(why_check, 0, sizeof why_check);
	health_bad_n = 0;
	if (!sd_ok) return;
	FIL f;
	if (f_open(&f, HEALTH_TXT, FA_READ) != FR_OK) return;
	char line[64];
	UINT got = 0, i = 0, n = 0;
	char b[128];
	for (;;) {
		if (i >= got) { if (f_read(&f, b, sizeof b, &got) != FR_OK || !got) break; i = 0; }
		char c = b[i++];
		if (c != '\n' && n < sizeof line - 1) { if (c != '\r') line[n++] = c; continue; }
		line[n] = 0; n = 0;
		if (!memcmp(line, "bad ", 4)) {
			u32 a = hex(line + 4);
			if (a >= GAMES_START && a < GAMES_END && !health_is_bad(a)) {
				int k = blk(a);
				bad[k >> 3] |= 1 << (k & 7); health_bad_n++;
				if (strstr(line, "check")) why_check[k >> 3] |= 1 << (k & 7);
			}
		}
	}
	f_close(&f);
	diag("flash health: bad blocks", 0, health_bad_n, -1);
}

static char *hex8(char *p, u32 v) { *p++ = '0'; *p++ = 'x'; for (int i = 7; i >= 0; i--) *p++ = "0123456789ABCDEF"[(v >> (4 * i)) & 15]; return p; }
static char *cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }

static void save(void) {
	if (!sd_ok) return;
	f_mkdir(HOME);
	if (!health_bad_n) { f_unlink(HEALTH_TXT); return; }
	FIL f; UINT done;
	if (f_open(&f, HEALTH_TXT, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return;
	char line[128], *p;   /* (80 was too small for the first line: alpha 6 and 6.1 wrote an empty file) */
	p = cat(line, "Oxygen: bad 128 KB blocks of this cart's flash (game area)\r\nflash id ");
	p = hex8(p, nor_id()); p = cat(p, "\r\n");
	f_write(&f, line, p - line, &done);
	for (int k = GAMES_START >> 17; k < GAMES_END >> 17; k++) {
		if (!(bad[k >> 3] >> (k & 7) & 1)) continue;
		p = hex8(cat(line, "bad "), (u32)k << 17);
		p = cat(p, (why_check[k >> 3] >> (k & 7) & 1) ? "  (check)\r\n" : "  (write)\r\n");
		f_write(&f, line, p - line, &done);
	}
	f_close(&f);
}

/* a bad block found: kept, and saved to the SD card */
void health_mark(u32 addr, int by_check) {
	if (addr < GAMES_START || addr >= GAMES_END || health_is_bad(addr)) return;
	int k = blk(addr);
	bad[k >> 3] |= 1 << (k & 7);
	if (by_check) why_check[k >> 3] |= 1 << (k & 7);
	health_bad_n++;
	diag("flash health: bad block, found by (1 check, 0 write)", 0, (int)(addr >> 17), by_check);
	save();
}

/* a block that took a write and read back right (a repair): not bad any more */
void health_unmark(u32 addr) {
	if (addr < GAMES_START || addr >= GAMES_END || !health_is_bad(addr)) return;
	int k = blk(addr);
	bad[k >> 3] &= ~(1 << (k & 7));
	why_check[k >> 3] &= ~(1 << (k & 7));
	health_bad_n--;
	diag("flash health: block unmarked (repaired)", 0, (int)(addr >> 17), -1);
	save();
}

void health_forget(void) {
	memset(bad, 0, sizeof bad); memset(why_check, 0, sizeof why_check);
	health_bad_n = 0;
	diag("flash health: list cleared", 0, -1, -1);
	save();
}

/* the first place at or after from (128 KB aligned) with need bytes of good blocks; 0 = none */
u32 health_room(u32 from, u32 need) {
	from = (from + 0x1FFFF) & ~0x1FFFFu;
	for (u32 a = from; a + need <= GAMES_END; ) {
		u32 b = a;
		while (b < a + need && !health_is_bad(b)) b += 0x20000;
		if (b >= a + need) return a;
		a = b + 0x20000;   /* past the bad block */
	}
	return 0;
}

/* bad blocks in [a, a + n) */
int health_bad_in(u32 a, u32 n) {
	int c = 0;
	for (u32 b = a & ~0x1FFFFu; b < a + n; b += 0x20000) c += health_is_bad(b);
	return c;
}
