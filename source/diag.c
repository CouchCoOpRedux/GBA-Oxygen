/*
 * Oxygen - power-on log and restart record (alpha 3.2)
 *
 * Every step adds a line to a log in RAM. A few key points save it to
 * SD:/OxygenUI/boot.txt: each power-on is added to the end of the file, so it keeps the
 * history of power-ons, games started, writes and erases. Past 64 KB the file becomes
 * boot-old.txt (the one before is dropped) and a new boot.txt starts.
 *
 * The last 16 lines are also kept in a corner of RAM (the free IWRAM just past the
 * program's data, below the stack) that a restart doesn't clear but turning the GBA off
 * does. (EWRAM won't do: the start-up code clears all of it.) So if
 * the menu restarts by itself, the next power-on finds them there and writes them to
 * boot.txt, along with where the CPU came from if it jumped to the crash trap in
 * reset.s.
 */
#include <gba_base.h>
#include "common.h"
#include "fatfs/ff.h"

extern volatile u32 vbl_frames;
extern u32 sd_cmds;

extern u32 __data_end__[];
#define REC_AT (((u32)__data_end__ + 15) & ~15)
#define REC ((volatile u32 *)REC_AT)        /* [0] magic, [1] ~magic, [2] "TRAP", [3] lr, [4] sp, [5] cpsr, [6] r0, [7] next line */
#define REC_MAGIC 0x43524941               /* "AIRC" */
#define REC_LINES 16
#define REC_W 48
#define REC_TEXT ((volatile char *)(REC_AT + 64))
#define REC_SIZE (64 + REC_LINES * REC_W)    /* 832 bytes; the stack must never reach it (link_kernel.py checks the room) */

static char dlog[4096] EWRAM_BSS;
static int dlen, ready;
static char prev[REC_LINES * (REC_W + 8) + 256] EWRAM_BSS;   /* the record found at power-on */
static int prev_n;

static char *cat(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *num(char *p, u32 v) { char t[12]; int n = 0; do { t[n++] = '0' + v % 10; v /= 10; } while (v); while (n) *p++ = t[--n]; return p; }
static char *hex(char *p, u32 v) { p = cat(p, "0x"); for (int i = 7; i >= 0; i--) *p++ = "0123456789abcdef"[(v >> (i * 4)) & 15]; return p; }

#define BOOT_TXT HOME "/boot.txt"
#define BOOT_MAX (64 * 1024)
static u32 file_at;   /* where this power-on's lines start in boot.txt */

/* this power-on's lines (all of dlog) written at file_at, the file cut there */
void diag_save(void) {
	if (!ready || !sd_ok) return;
	FIL f; UINT done;
	if (f_open(&f, BOOT_TXT, FA_WRITE | FA_OPEN_ALWAYS) != FR_OK) return;
	if (f_lseek(&f, file_at) == FR_OK && f_write(&f, dlog, dlen, &done) == FR_OK) f_truncate(&f);
	f_close(&f);
}

static void add(const char *line, int n) {
	if (dlen + n > (int)sizeof dlog) {   /* full: save, then keep only the newest half in RAM */
		int cut = dlen / 2;
		while (cut < dlen && dlog[cut - 1] != '\n') cut++;
		if (ready && sd_ok) { diag_save(); file_at += cut; }   /* the dropped lines are in the file */
		for (int i = cut; i < dlen; i++) dlog[i - cut] = dlog[i];
		dlen -= cut;
	}
	for (int i = 0; i < n; i++) dlog[dlen++] = line[i];
}

void diag(const char *msg, const char *s, int a, int b) {
	char line[160], *p = line;
	p = num(p, vbl_frames * 1000 / 60); p = cat(p, " ms  ");
	p = num(p, sd_cmds); p = cat(p, " cmds  ");
	p = cat(p, msg);
	if (s) { *p++ = ' '; for (int i = 0; s[i] && i < 70; i++) *p++ = s[i]; }
	if (a >= 0) { *p++ = ' '; p = num(p, a); }
	if (b >= 0) { *p++ = ' '; p = num(p, b); }
	/* the restart record: this line, cut to fit */
	u32 k = REC[7] % REC_LINES;
	int n = p - line;
	for (int i = 0; i < REC_W - 1; i++) REC_TEXT[k * REC_W + i] = i < n ? line[i] : 0;
	REC_TEXT[k * REC_W + REC_W - 1] = 0;
	REC[7] = k + 1;
	p = cat(p, "\r\n");
	add(line, p - line);
}

/* first thing at power-on: was the record left by a restart? then start a new one */
void diag_boot(void) {
	if (REC[0] == REC_MAGIC && REC[1] == ~(u32)REC_MAGIC) {
		char *p = prev;
		p = cat(p, "!!! The menu restarted by itself last time. Its last steps:\r\n");
		u32 next = REC[7];
		for (u32 i = 0; i < REC_LINES; i++) {
			u32 k = (next + i) % REC_LINES;
			if (!REC_TEXT[k * REC_W]) continue;
			p = cat(p, "    ");
			for (int j = 0; j < REC_W && REC_TEXT[k * REC_W + j]; j++) *p++ = REC_TEXT[k * REC_W + j];
			p = cat(p, "\r\n");
		}
		if (REC[2] == 0x50415254) {
			p = cat(p, "    It jumped to the crash trap: lr "); p = hex(p, REC[3]);
			p = cat(p, " sp "); p = hex(p, REC[4]); p = cat(p, " cpsr "); p = hex(p, REC[5]);
			p = cat(p, " r0 "); p = hex(p, REC[6]); p = cat(p, "\r\n");
		} else p = cat(p, "    (not through the crash trap)\r\n");
		prev_n = p - prev;
	}
	for (int i = 0; i < 16; i++) if (i != 14) REC[i] = 0;   /* (14: the emulator trap test's flag) */
	for (int i = 0; i < REC_LINES * REC_W; i++) REC_TEXT[i] = 0;
	REC[0] = REC_MAGIC; REC[1] = ~(u32)REC_MAGIC;
}

/* after the SD card is mounted: this power-on goes on the end of boot.txt */
void diag_ready(void) {
	static char keep[sizeof dlog / 2 + 1] EWRAM_BSS;
	int pending = dlen < (int)sizeof keep - 1 ? dlen : (int)sizeof keep - 1;
	for (int i = 0; i < pending; i++) keep[i] = dlog[i];
	file_at = 0;
	if (sd_ok) {
		FIL f;
		if (f_open(&f, BOOT_TXT, FA_READ) == FR_OK) { file_at = f_size(&f); f_close(&f); }
		if (file_at > BOOT_MAX) {   /* start a new file; the old one is kept once */
			f_unlink(HOME "/boot-old.txt");
			if (f_rename(BOOT_TXT, HOME "/boot-old.txt") == FR_OK) file_at = 0;
		}
		f_mkdir(HOME);
	}
	dlen = 0;
	const char *h = "\r\n=== power-on, Oxygen beta 1\r\n";
	int hn = 0; while (h[hn]) hn++;
	add(h, hn);
	if (prev_n) add(prev, prev_n);
	add(keep, pending);
	ready = 1;
	diag_save();
}

#ifdef TRAP_TEST
int diag_trap_test_once(void) { if (REC[14] == 0x1234) return 0; REC[14] = 0x1234; return 1; }
#endif
