/*
 * Oxygen - cheat files
 *
 * The official kernel's .cht files (showcht.c): INI-like text, one [section] per cheat,
 * then its values, "ON=..." for a plain cheat or several "name=..." to pick from, and a
 * [GameInfo] section with the cheat file's own details. A value is
 * "address,byte,byte,...;address,..." in hex.
 *
 * Which file (the first found):
 *   1. SD:/OxygenUI/cheats/NNNN.cht   (fixed or translated copies; the cheat pack stays as it is)
 *   2. SD:/CHEAT/<ROM file name>.cht
 *   3. SD:/CHEAT/Eng/<range>/NNNN.cht
 * NNNN comes from SD:/CHEAT/GameID2cht.bin by game code. When a code has more than one
 * number (versions, regions), the one whose GameInfo Name= best fits the ROM's version
 * byte and region is taken (the official kernel takes the first).
 *
 * The cheats picked for a game are kept in SD:/OxygenUI/cheats/on/<code>-<version>.txt,
 * one "[cheat] value name" per line, so they last and can be read. They are found again
 * by name (spaces and case don't matter).
 *
 * The cheats screen keeps the file open and reads names when they're shown, so a file
 * of any size works with little memory: per cheat, where it is in the file (Sec).
 */
#include <string.h>
#include <gba_base.h>
#include "common.h"
#include "fatfs/ff.h"
#include "addons.h"
#include "cht.h"
#include "ui4.h"

extern FIL inst_fil;          /* install.c's file: never open there while open here */
void *gamedb_scratch(void);   /* 13 KB */

#define MAX_SECS 600       /* the most in the cheat pack: 520 */
#define MAX_OPTS 600       /* values in one cheat; the pack's most: 449 */
#define MAX_SEL 64
typedef struct { u32 off, sh, k1off; u16 nk, pad; } Sec;   /* name at off; its hash; its first value's place; values */
typedef struct { u32 sh, kh, koff; s16 sec; u16 pad; } Sel;

static Sel sel[MAX_SEL] EWRAM_BSS;
static int sel_n, sel_game = -1, sel_dirty;
static char cht_file[112] EWRAM_BSS;   /* the open cheat file */

static u8 *rbuf;      /* scratch: 512-byte read buffer */
static Sec *secs;     /* scratch: the cheats */
static u32 *opts;     /* scratch: one cheat's values */
static int sec_n, opt_n, opt_sec = -1, is_open;

/* ---------------------------------------------------------------- hashing: case and spaces don't matter */
#define H0 2166136261u
static u32 hstep(u32 h, int c) {
	if (c == ' ' || c == '\t' || c == '\r') return h;
	if (c >= 'A' && c <= 'Z') c += 32;
	return (h ^ (u8)c) * 16777619u;
}
static u32 hstr(const char *s) { u32 h = H0; while (*s) h = hstep(h, *s++); return h; }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* ---------------------------------------------------------------- reading a file a character at a time */
typedef struct { FIL *f; u8 *b; u32 base; UINT n, i; } Rd;
static void rd_seek(Rd *r, u32 pos) { f_lseek(r->f, pos); r->base = pos; r->n = r->i = 0; }
static int rd_get(Rd *r) {
	if (r->i >= r->n) {
		r->base += r->n; r->i = 0;
		if (f_read(r->f, r->b, 512, &r->n) != FR_OK) r->n = 0;
		if (!r->n) return -1;
	}
	return r->b[r->i++];
}
static u32 rd_pos(Rd *r) { return r->base + r->i; }   /* the next character's place */

/* the scan: calls back for each section and each value. on_sec returning -1 stops it;
   on_key returning 1 gets the value's characters */
typedef struct {
	int (*on_sec)(void *ctx, u32 off, u32 h);
	int (*on_key)(void *ctx, u32 off, u32 h);
	void (*val_char)(void *ctx, int c);
	void (*val_end)(void *ctx);
} Scan;

static void scan(Rd *r, const Scan *s, void *ctx) {
	int c = rd_get(r), comment = 0;
	while (c >= 0) {
		while (c == ' ' || c == '\t' || c == '\r') c = rd_get(r);
		if (c == '\n') { c = rd_get(r); continue; }
		if (c < 0) break;
		u32 off = rd_pos(r) - 1;
		if (comment || c == '/') {   /* comment blocks; "//" lines */
			int prev = 0, first = c;
			c = rd_get(r);
			if (!comment && first == '/' && c == '*') comment = 1;
			while (c >= 0 && c != '\n') { if (prev == '*' && c == '/') comment = 0; prev = c; c = rd_get(r); }
			continue;
		}
		if (c == '#' || c == '=' || c == ';') { while (c >= 0 && c != '\n') c = rd_get(r); continue; }
		if (c == '[') {
			u32 h = H0;
			c = rd_get(r);
			while (c >= 0 && c != ']' && c != '\n') { h = hstep(h, c); c = rd_get(r); }
			if (s->on_sec(ctx, off + 1, h) < 0) return;
			while (c >= 0 && c != '\n') c = rd_get(r);
			continue;
		}
		u32 h = H0;
		while (c >= 0 && c != '=' && c != '\n') { h = hstep(h, c); c = rd_get(r); }
		if (c != '=') continue;
		int want = s->on_key(ctx, off, h);
		c = rd_get(r);
		while (c >= 0 && c != '\n') { if (want) s->val_char(ctx, c); c = rd_get(r); }
		if (want) s->val_end(ctx);
	}
}

/* ---------------------------------------------------------------- which file */
static char *cat(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *num4(char *p, int n) { for (int d = 1000; d; d /= 10) *p++ = '0' + n / d % 10; *p = 0; return p; }
static int exists(const char *path) {
	if (f_open(&inst_fil, path, FA_READ) != FR_OK) return 0;
	f_close(&inst_fil);
	return 1;
}

/* how well a cheat file's GameInfo Name= fits the ROM (its end holds GameInfo) */
static int name_score(const char *path, int ver, char region, u8 *b) {
	if (f_open(&inst_fil, path, FA_READ) != FR_OK) return -1;
	u32 sz = f_size(&inst_fil);
	UINT got = 0;
	f_lseek(&inst_fil, sz > 511 ? sz - 511 : 0);
	f_read(&inst_fil, b, 511, &got);
	f_close(&inst_fil);
	b[got] = 0;
	char *n = 0;
	for (UINT i = 0; i + 5 <= got; i++) if (!memcmp(b + i, "Name=", 5)) n = (char *)b + i + 5;
	if (!n) return 0;
	int score = 0, tag = -1;
	for (char *p = n; *p && *p != '\r' && *p != '\n'; p++) {
		char c = *p | 0x20;
		/* "v1.1", "Ver 1.1", "Rev 1", "Rev A" */
		if ((c == 'v' && (p[1] == '1' || p[1] == '.' )) || ((c == 'v' || c == 'r') && ((p[1] | 0x20) == 'e') && ((p[2] | 0x20) == 'r' || (p[2] | 0x20) == 'v'))) {
			char *q = p + 1;
			while (*q && (*q < '0' || *q > '9') && *q != '\r' && *q != '\n' && q < p + 5) q++;
			if (*q >= '0' && *q <= '9') {
				if (q[1] == '.' && q[2] >= '0' && q[2] <= '9') tag = q[2] - '0';
				else if (c == 'r') tag = *q - '0';
			}
		}
		if (*p == '(' && p[1] == region && p[2] == ')') score += 1;
		if (*p == '(' && region == 'E' && p[1] == 'U' && p[2] == 'E' && p[3] == ')') score += 1;
	}
	if (ver != 0xFF) {
		if (tag < 0 ? ver == 0 : tag == ver) score += 4;
	}
	return score;
}

/* the cheat file for a game: 1 found (path in out) */
static int locate(int g, char *out, u8 *b) {
	if (!sd_ok || !game_path(g)) return 0;
	int nums[8], nn = 0;
	if (game_code_known(g) && f_open(&inst_fil, "/CHEAT/GameID2cht.bin", FA_READ) == FR_OK) {
		const char *c = game_code(g);
		UINT got;
		while (nn < 8 && f_read(&inst_fil, b, 512, &got) == FR_OK && got >= 8) {
			for (UINT i = 0; i + 8 <= got && nn < 8; i += 8)
				if (!memcmp(b + i, c, 4)) {
					int n = 0, ok = 1;
					for (int k = 4; k < 8; k++) { if (b[i + k] < '0' || b[i + k] > '9') ok = 0; n = n * 10 + b[i + k] - '0'; }
					if (ok) nums[nn++] = n;
				}
			if (got < 512) break;
		}
		f_close(&inst_fil);
	}
	char region = 0;
	if (game_code_known(g)) switch (game_code(g)[3]) {
		case 'E': region = 'U'; break; case 'P': region = 'E'; break; case 'J': region = 'J'; break;
		case 'D': region = 'G'; break; case 'F': region = 'F'; break; case 'I': region = 'I'; break; case 'S': region = 'S'; break;
	}
	int best = -1, best_score = -2, best_mine = 0;
	if (game_code_known(g)) {
		char cv[5];
		memcpy(cv, game_code(g), 4); cv[4] = 0;
		diag("cheats: game code, version (255 = not known), files", cv, game_ver(g), nn);
	}
	char p[64];
	for (int i = 0; i < nn; i++) {
		int mine = 1;
		cat(num4(cat(p, HOME "/cheats/"), nums[i]), ".cht");
		int s = name_score(p, game_ver(g), region, b);
		if (s < 0) {
			mine = 0;
			int r = nums[i] >= 2800 ? 2800 : nums[i] / 200 * 200;
			char *q = num4(cat(p, "/CHEAT/Eng/"), r); *q++ = '/';
			cat(num4(q, nums[i]), ".cht");
			s = name_score(p, game_ver(g), region, b);
		}
		diag("cheats: file for the game, score", p, nums[i], s);
		if (s > best_score) { best = nums[i]; best_score = s; best_mine = mine; }
	}
	if (best >= 0 && best_mine) { cat(num4(cat(out, HOME "/cheats/"), best), ".cht"); return 1; }
	/* the ROM's own: /CHEAT/<name>.cht */
	const char *f = game_file(g);
	int n = slen(f), dot = n;
	for (int i = 0; i < n; i++) if (f[i] == '.') dot = i;
	if (dot < 100) {
		char *q = cat(out, "/CHEAT/");
		memcpy(q, f, dot); cat(q + dot, ".cht");
		if (exists(out)) return 1;
	}
	if (best >= 0) {
		int r = best >= 2800 ? 2800 : best / 200 * 200;
		char *q = num4(cat(out, "/CHEAT/Eng/"), r); *q++ = '/';
		cat(num4(q, best), ".cht");
		return 1;
	}
	return 0;
}

/* ---------------------------------------------------------------- the picks file */
static void pick_path(int g, char *p) {
	char *q = cat(p, HOME "/cheats/on/");
	if (game_code_known(g)) {
		const char *c = game_code(g);
		for (int i = 0; i < 4; i++) *q++ = c[i] > ' ' && c[i] < 127 && c[i] != '/' && c[i] != '\\' ? c[i] : '_';
		if (game_ver(g) != 0xFF) { *q++ = '-'; q = ui_int(q, game_ver(g)); }
	} else {
		u32 h = gamedb_hash(game_file(g));
		*q++ = 'H';
		for (int i = 7; i >= 0; i--) *q++ = "0123456789ABCDEF"[(h >> (4 * i)) & 15];
	}
	cat(q, ".txt");
}

/* read the picks: "[cheat] value" lines, as hashes */
static void picks_load(int g) {
	sel_n = 0; sel_game = g; sel_dirty = 0;
	if (!sd_ok) return;
	char p[48];
	pick_path(g, p);
	FIL f;
	if (f_open(&f, p, FA_READ) != FR_OK) {
		/* alpha 5 named installed games' picks without the version ("AMKE.txt") */
		int n = slen(p);
		while (n > 0 && p[n - 1] != '-' && p[n - 1] != '/') n--;
		if (n <= 0 || p[n - 1] != '-') return;
		cat(p + n - 1, ".txt");
		if (f_open(&f, p, FA_READ) != FR_OK) return;
		sel_dirty = 1;   /* saved under the new name when the cheats screen closes */
	}
	char b[64];
	UINT got = 0, i = 0;
	int state = 0;   /* 0 line start, 1 in [cheat], 2 after ], 3 value, 4 skip line */
	u32 sh = H0, kh = H0;
	for (;;) {
		if (i >= got) { if (f_read(&f, b, sizeof b, &got) != FR_OK || !got) break; i = 0; }
		int c = b[i++];
		if (c == '\n') {
			if (state == 3 && sel_n < MAX_SEL) { Sel *s = &sel[sel_n++]; s->sh = sh; s->kh = kh; s->koff = 0; s->sec = -1; }
			state = 0; continue;
		}
		switch (state) {
		case 0: if (c == '[') { state = 1; sh = H0; } else if (c != ' ' && c != '\r') state = 4; break;
		case 1: if (c == ']') state = 2; else sh = hstep(sh, c); break;
		case 2: if (c != ' ') { state = 3; kh = hstep(H0, c); } break;
		case 3: kh = hstep(kh, c); break;
		}
	}
	if (state == 3 && sel_n < MAX_SEL) { Sel *s = &sel[sel_n++]; s->sh = sh; s->kh = kh; s->koff = 0; s->sec = -1; }
	f_close(&f);
}

int cheat_count(int g) {
	if (g < 0 || g >= game_n) return 0;
	if (g != sel_game) {
		if (is_open) return 0;   /* the cheats screen has another game's picks */
		picks_load(g);
	}
	return sel_n;
}

/* ---------------------------------------------------------------- the cheats screen */
static u32 gameinfo_h;
static int cur;
static u32 cur_sh;

static int open_sec(void *ctx, u32 off, u32 h) {
	(void)ctx;
	cur = -1; cur_sh = h;
	if (h == gameinfo_h || sec_n >= MAX_SECS) return 0;
	cur = sec_n++;
	Sec *s = &secs[cur];
	s->off = off; s->sh = h; s->k1off = 0; s->nk = 0;
	return 0;
}
static int open_key(void *ctx, u32 off, u32 h) {
	(void)ctx;
	if (cur < 0) return 0;
	Sec *s = &secs[cur];
	if (s->nk == 0) s->k1off = off;
	if (s->nk < 0xFFFF) s->nk++;
	for (int i = 0; i < sel_n; i++)
		if (sel[i].sec < 0 && sel[i].sh == cur_sh && sel[i].kh == h) { sel[i].sec = cur; sel[i].koff = off; }
	return 0;
}
static void no_char(void *ctx, int c) { (void)ctx; (void)c; }
static void no_end(void *ctx) { (void)ctx; }

/* -1 no SD / no file, else the number of cheats */
int cht_open(int g) {
	cht_close();
	u8 *b = gamedb_scratch();
	rbuf = b; secs = (Sec *)(b + 512); opts = (u32 *)(b + 512 + MAX_SECS * sizeof(Sec));
	sec_n = 0; opt_n = 0; opt_sec = -1;
	gameinfo_h = hstr("GameInfo");
	if (!locate(g, cht_file, rbuf)) { cht_file[0] = 0; return -1; }
	if (f_open(&inst_fil, cht_file, FA_READ) != FR_OK) { cht_file[0] = 0; return -1; }
	is_open = 1;
	if (sel_game != g) picks_load(g);
	for (int i = 0; i < sel_n; i++) { sel[i].sec = -1; sel[i].koff = 0; }
	Rd r = { &inst_fil, rbuf, 0, 0, 0 };
	rd_seek(&r, 0);
	static const Scan sc = { open_sec, open_key, no_char, no_end };
	scan(&r, &sc, 0);
	diag("cheats: file, cheats, picks", cht_file, sec_n, sel_n);
	return sec_n;
}
const char *cht_path(void) { return cht_file; }
int cht_n(void) { return sec_n; }
int cht_nopts(int i) { return i >= 0 && i < sec_n ? secs[i].nk : 0; }

/* a name from the file: up to ']' for a cheat, '=' for a value */
static int read_name(u32 off, char *out, int max, int stop) {
	UINT got = 0;
	f_lseek(&inst_fil, off);
	f_read(&inst_fil, out, max - 1, &got);
	int n = 0, wide = 0;
	while (n < (int)got && out[n] != stop && out[n] != '\r' && out[n] != '\n') { if ((u8)out[n] >= 0x80) wide = 1; n++; }
	while (n > 0 && out[n - 1] == ' ') n--;
	out[n] = 0;
	return wide;
}

void cht_name(int i, char *out, int max) {
	if (i < 0 || i >= sec_n) { out[0] = 0; return; }
	if (read_name(secs[i].off, out, max, ']') || !out[0]) {
		char *p = ui_int(cat(out, "Cheat "), i + 1);
		cat(p, " (untranslated)");
	}
}

static Sel *sel_of(int i) {
	for (int k = 0; k < sel_n; k++) if (sel[k].sec == i) return &sel[k];
	return 0;
}

/* 0 off; 1 on (a plain cheat); 2 a value picked, its name in out */
int cht_value(int i, char *out, int max) {
	Sel *s = sel_of(i);
	if (!s) return 0;
	if (secs[i].nk <= 1) return 1;
	if (read_name(s->koff, out, max, '=') || !out[0]) cat(out, "PICKED");   /* a name it can't show */
	return 2;
}

int cht_on_count(void) {
	int n = 0;
	for (int k = 0; k < sel_n; k++) n += sel[k].sec >= 0;
	return n;
}

void cht_off(int i) {
	for (int k = 0; k < sel_n; k++)
		if (sel[k].sec == i) { sel[k] = sel[--sel_n]; sel_dirty = 1; return; }
}

static void pick(int i, u32 kh, u32 koff) {
	Sel *s = sel_of(i);
	if (!s) {
		if (sel_n >= MAX_SEL) return;
		s = &sel[sel_n++];
		s->sec = i; s->sh = secs[i].sh;
	}
	s->kh = kh; s->koff = koff;
	sel_dirty = 1;
}

/* the hash of the value name at off */
static u32 key_hash(u32 off) {
	char nm[64];
	UINT got = 0;
	f_lseek(&inst_fil, off);
	f_read(&inst_fil, nm, sizeof nm, &got);
	u32 h = H0;
	for (UINT j = 0; j < got && nm[j] != '=' && nm[j] != '\n'; j++) h = hstep(h, nm[j]);
	return h;
}

/* a plain cheat on / off; returns 0 if it has values to pick from instead */
int cht_toggle(int i) {
	if (i < 0 || i >= sec_n || secs[i].nk != 1) return 0;
	if (sel_of(i)) cht_off(i);
	else pick(i, key_hash(secs[i].k1off), secs[i].k1off);
	return 1;
}

/* one cheat's values, for picking one */
static int opt_sec_seen;
static int opts_sec(void *ctx, u32 off, u32 h) { (void)ctx; (void)off; (void)h; return opt_sec_seen++ ? -1 : 0; }
static int opts_key(void *ctx, u32 off, u32 h) { (void)ctx; (void)h; if (opt_n < MAX_OPTS) opts[opt_n++] = off; return 0; }
int cht_load_opts(int i) {
	if (i == opt_sec) return opt_n;
	opt_n = 0; opt_sec = i; opt_sec_seen = 0;
	if (i < 0 || i >= sec_n) return 0;
	Rd r = { &inst_fil, rbuf, 0, 0, 0 };
	rd_seek(&r, secs[i].off - 1);
	static const Scan sc = { opts_sec, opts_key, no_char, no_end };
	scan(&r, &sc, 0);
	return opt_n;
}
void cht_opt_name(int k, char *out, int max) {
	if (k < 0 || k >= opt_n) { out[0] = 0; return; }
	if (read_name(opts[k], out, max, '=') || !out[0]) {
		char *p = ui_int(cat(out, "Value "), k + 1);
		cat(p, " (untranslated)");
	}
}
int cht_opt_chosen(int i) {
	Sel *s = sel_of(i);
	if (!s) return -1;
	for (int k = 0; k < opt_n; k++) if (opts[k] == s->koff) return k;
	return -1;
}
void cht_choose(int i, int k) {
	if (k >= 0 && k < opt_n) pick(i, key_hash(opts[k]), opts[k]);
}

/* the picks saved; the file closed */
void cht_close(void) {
	if (!is_open) return;
	if (sel_dirty && sd_ok) {
		char p[48];
		pick_path(sel_game, p);
		f_mkdir(HOME);
		f_mkdir(HOME "/cheats");
		f_mkdir(HOME "/cheats/on");
		int n = 0;
		for (int k = 0; k < sel_n; k++) if (sel[k].sec >= 0) sel[n++] = sel[k];
		sel_n = n;
		FIL f; UINT done;
		if (!n) f_unlink(p);
		else if (f_open(&f, p, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
			char line[140];
			for (int k = 0; k < n; k++) {
				char *q = cat(line, "[");
				read_name(secs[sel[k].sec].off, q, 64, ']');
				q = cat(q + slen(q), "] ");
				read_name(sel[k].koff, q, 64, '=');
				cat(q + slen(q), "\r\n");
				f_write(&f, line, slen(line), &done);
			}
			f_close(&f);
		}
		diag("cheats: picks saved", p, n, -1);
	}
	sel_dirty = 0;
	f_close(&inst_fil);
	is_open = 0;
}

/* ---------------------------------------------------------------- for writing: the picks as runs of bytes */
static RunBuilder *rb_cur;
static int build_hits;
static u8 sel_used[MAX_SEL];
static int build_sec(void *ctx, u32 off, u32 h) { (void)ctx; (void)off; cur_sh = h == gameinfo_h ? 0 : h; return 0; }
static int build_key(void *ctx, u32 off, u32 h) {
	(void)ctx; (void)off;
	if (!cur_sh) return 0;
	for (int i = 0; i < sel_n; i++)
		if (!sel_used[i] && sel[i].sh == cur_sh && sel[i].kh == h) { sel_used[i] = 1; build_hits++; rb_value_begin(rb_cur); return 1; }
	return 0;
}
static void build_char(void *ctx, int c) { (void)ctx; rb_char(rb_cur, c); }
static void build_end(void *ctx) { (void)ctx; rb_value_end(rb_cur); }

/* the game's picked cheats into out (runs for patch_stub.s). Returns the bytes (0 none),
   or -1 if they don't fit; *count: the cheats found */
int cht_build(int g, u8 *rd512, u8 *out, u32 max, int *count) {
	*count = 0;
	cht_close();
	picks_load(g);
	if (!sel_n) return 0;
	gameinfo_h = hstr("GameInfo");
	if (!locate(g, cht_file, rd512)) return 0;
	if (f_open(&inst_fil, cht_file, FA_READ) != FR_OK) return 0;
	RunBuilder rb;
	rb_start(&rb, out, max);
	rb_cur = &rb; build_hits = 0; cur_sh = 0;
	memset(sel_used, 0, sizeof sel_used);
	Rd r = { &inst_fil, rd512, 0, 0, 0 };
	rd_seek(&r, 0);
	static const Scan sc = { build_sec, build_key, build_char, build_end };
	scan(&r, &sc, 0);
	f_close(&inst_fil);
	int n = rb_finish(&rb);
	*count = build_hits;
	diag("cheats for writing: file, found, bytes", cht_file, build_hits, n);
	return n;
}
