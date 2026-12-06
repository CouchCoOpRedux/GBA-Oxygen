/*
 * Oxygen - the game list and the save note, without erasing the same sector every time
 *
 * The official kernel keeps the game table at the start of the sector at 0x7A0000 and the
 * "a game was played" save note at the start of 0x780000, and erases the whole 128 KB
 * sector every time either changes: an erase per install or delete, and two per play
 * session. Those two sectors can't move, and the 6.x logs showed the game-list sector is
 * the cart's weakest spot. So Oxygen writes each new copy to the next blank place in the
 * sector instead, and erases only when the sector is full:
 *
 * Game table (0x7A0000): 15 slots of 0x2100 bytes, and after them a status word per slot
 * (0xFFFF free, 0x5A5A in use, 0 old). The table in use is the highest slot marked in use;
 * with none marked, slot 0 (as the official kernel writes it). A change: the new table is
 * written to the next slot and read back, then marked in use, then the old one is marked
 * old. If the power goes in between, the old one (or both, and the newer wins) is still
 * there. When slot 0 stops being the one in use, its first word is zeroed, so the official
 * kernel (which reads only slot 0) sees an empty list rather than an old one. The 16th change
 * erases the sector and starts again at slot 0. 15 changes per erase instead of 1.
 *
 * Save note (0x780000): 256 slots of 0x200 bytes. The note in force is the first slot whose
 * first word is 0x11 (the official mark); 0 means a note already cleared, 0xFFFF a blank
 * slot (nothing after it). A new note goes in the first blank slot; clearing it programs
 * the slot to zeros (the official "cleared"). The sector is erased only when all 256 are
 * used: a play session needs no erase at all, instead of two.
 *
 * The official kernel reads only the first slot of each. Settings > Official kernel puts
 * both back where it looks (an erase each) before going back to it. Without that, it shows
 * no games, and doesn't see a save note left in a later slot: turn the cart on once with
 * Oxygen after playing (so the save is backed up) before switching kernels.
 */
#include <gba_base.h>
#include "common.h"

void nor_read(u32 offset, u16 *dst, u32 bytes);
int  info_write_at(u32 sector, u32 off, const u16 *buf, u32 bytes, int erase);

#define TBL_SEC   0x7A0000
#define TBL_BYTES 0x2100
#define TBL_SLOTS 15
#define TBL_STAT  (TBL_SLOTS * TBL_BYTES)   /* 0x1EF00 */
#define ST_FREE   0xFFFF
#define ST_LIVE   0x5A5A
#define ST_OLD    0x0000

#define SAV_SEC   0x780000
#define SAV_BYTES 0x200
#define SAV_SLOTS 256

static int tbl_slot = -1;   /* the slot of the table in use */
static u16 zeros[SAV_BYTES / 2] EWRAM_BSS, tmp[SAV_BYTES / 2] EWRAM_BSS;
static int sav_slot = -1;   /* the slot of the save note in force, or -1 */
int journal_tbl_writes, journal_sav_writes;   /* this power-on: writes, and how many needed an erase (below) */
int journal_tbl_erases, journal_sav_erases;

static u16 rd16(u32 a) { u16 v; nor_read(a, &v, 2); return v; }

static int blank(u32 a, u32 n) {
	u16 b[64];
	for (u32 o = 0; o < n; o += sizeof b) {
		u32 k = n - o < sizeof b ? n - o : sizeof b;
		nor_read(a + o, b, k);
		for (u32 i = 0; i < k / 2; i++) if (b[i] != 0xFFFF) return 0;
	}
	return 1;
}

/* ---------------------------------------------------------------- the game table */
static int tbl_find(void) {
	u16 st[TBL_SLOTS];
	nor_read(TBL_SEC + TBL_STAT, st, sizeof st);
	int live = 0;   /* none marked: slot 0, as the official kernel wrote it */
	for (int k = 0; k < TBL_SLOTS; k++) if (st[k] == ST_LIVE) live = k;
	return live;
}

int table_load(void *t) {
	tbl_slot = tbl_find();
	nor_read(TBL_SEC + (u32)tbl_slot * TBL_BYTES, t, TBL_BYTES);
	return tbl_slot;
}

int table_slot(void) { return tbl_slot; }

/* 0 written */
int table_save(const void *t) {
	u16 zero = 0, live = ST_LIVE, old = ST_OLD;   /* (on the stack: what's written must be in RAM, never the cart) */
	if (tbl_slot < 0) tbl_slot = tbl_find();
	int cur = tbl_slot, n = cur + 1;
	journal_tbl_writes++;
	if (n < TBL_SLOTS && rd16(TBL_SEC + TBL_STAT + n * 2) == ST_FREE && blank(TBL_SEC + (u32)n * TBL_BYTES, TBL_BYTES)) {
		int r = info_write_at(TBL_SEC, (u32)n * TBL_BYTES, t, TBL_BYTES, 0);
		if (!r) r = info_write_at(TBL_SEC, TBL_STAT + n * 2, &live, 2, 0);
		if (!r) {
			info_write_at(TBL_SEC, TBL_STAT + cur * 2, &old, 2, 0);   /* (if this fails, both are marked: the newer wins) */
			if (cur == 0) info_write_at(TBL_SEC, 0, &zero, 2, 0);     /* the official kernel's slot: an empty list now */
			tbl_slot = n;
			diag("game table written to slot (no erase)", 0, n, -1);
			return 0;
		}
		diag("game table: slot didn't take; erasing instead: slot, code", 0, n, r);
	}
	/* the sector is full (or a slot wouldn't take): erased, and the table at its start */
	journal_tbl_erases++;
	int r = info_write_at(TBL_SEC, 0, t, TBL_BYTES, 1);
	diag("game table written to slot 0 after an erase: 0 = ok", 0, r, -1);
	if (!r) tbl_slot = 0;
	return r;
}

/* ---------------------------------------------------------------- the save note */
/* 1 = a note is in force (copied to note) */
int savenote_read(u16 *note) {
	sav_slot = -1;
	for (int k = 0; k < SAV_SLOTS; k++) {
		u16 w = rd16(SAV_SEC + (u32)k * SAV_BYTES);
		if (w == 0xFFFF) break;
		if (w == 0x11) {
			nor_read(SAV_SEC + (u32)k * SAV_BYTES, note, SAV_BYTES);
			sav_slot = k;
			return 1;
		}
	}
	return 0;
}

int savenote_slot(void) { return sav_slot; }

/* the note in force (if any) cleared: its slot programmed to zeros. 0 = ok */
int savenote_clear(void) {
	if (sav_slot < 0 && !savenote_read(tmp)) return 0;
	for (int i = 0; i < SAV_BYTES / 2; i++) zeros[i] = 0;
	int r = info_write_at(SAV_SEC, (u32)sav_slot * SAV_BYTES, zeros, SAV_BYTES, 0);
	if (r) {   /* zeros always program; if they still don't read back, the old way */
		journal_sav_erases++;
		r = info_write_at(SAV_SEC, 0, zeros, SAV_BYTES, 1);
	}
	diag("save note cleared in slot: 0 = ok", 0, sav_slot, r);
	if (!r) sav_slot = -1;
	return r;
}

/* a note into blank slot k: everything but its first word, then the first word (the 0x11
   mark), so a note cut short by the power isn't taken for one */
static int note_put(int k, const u16 *note) {
	int r = info_write_at(SAV_SEC, (u32)k * SAV_BYTES + 2, note + 1, SAV_BYTES - 2, 0);
	if (!r) r = info_write_at(SAV_SEC, (u32)k * SAV_BYTES, note, 2, 0);
	return r;
}

/* a new note (the game being started). 0 = ok */
int savenote_write(const u16 *note) {
	if (savenote_read(tmp)) savenote_clear();   /* only one note in force */
	journal_sav_writes++;
	int k = 0;
	while (k < SAV_SLOTS && rd16(SAV_SEC + (u32)k * SAV_BYTES) != 0xFFFF) k++;
	if (k < SAV_SLOTS && blank(SAV_SEC + (u32)k * SAV_BYTES, SAV_BYTES)) {
		int r = note_put(k, note);
		if (!r) { sav_slot = k; diag("save note written to slot (no erase)", 0, k, -1); return 0; }
		diag("save note: slot didn't take; erasing instead: slot, code", 0, k, r);
	}
	journal_sav_erases++;
	u16 ff = 0xFFFF;
	int r = info_write_at(SAV_SEC, 0, &ff, 2, 1);   /* the erase (0xFFFF programs nothing) */
	if (!r) r = note_put(0, note);
	diag("save note written to slot 0 after an erase: 0 = ok", 0, r, -1);
	if (!r) sav_slot = 0;
	return r;
}

/* ---------------------------------------------------------------- for the official kernel */
/* 1 if both are already where the official kernel looks (nothing in later slots) */
int journal_official_ready(void) {
	u16 st[TBL_SLOTS];
	nor_read(TBL_SEC + TBL_STAT, st, sizeof st);
	for (int k = 0; k < TBL_SLOTS; k++) if (st[k] != ST_FREE) return 0;
	return rd16(SAV_SEC + SAV_BYTES) == 0xFFFF;
}

/* both sectors erased and written as the official kernel does: the table (t) at the start of
   its sector, and the save note in force (if any) at the start of its. 0 = ok */
int journal_official(const void *t) {
	u16 *note = tmp;
	int have = savenote_read(note);
	if (!have) for (int i = 0; i < SAV_BYTES / 2; i++) note[i] = 0;
	int r = info_write_at(SAV_SEC, 0, note, SAV_BYTES, 1);
	diag("official layout: save note at slot 0: 0 = ok, a note", 0, r, have);
	if (r) return r;
	sav_slot = have ? 0 : -1;
	r = info_write_at(TBL_SEC, 0, t, TBL_BYTES, 1);
	diag("official layout: game table at slot 0: 0 = ok", 0, r, -1);
	if (!r) tbl_slot = 0;
	return r;
}
