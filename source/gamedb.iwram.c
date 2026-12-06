/*
 * Oxygen - the games the menu knows, and their labels
 *
 * A game is a ROM in the Library (a path on the SD card), a game in the
 * cart's flash (an entry in the official kernel's table), or both: they are
 * matched by file name, the way the official kernel names its entries.
 *
 * Labels are .lbl files on the SD card (format below). For a ROM at
 * SD:/GBA ROMS/Mario Kart (U).gba the menu looks, in order, for:
 *   1. SD:/GBA ROMS/Mario Kart (U).lbl        next to the ROM
 *   2. SD:/OxygenUI/labels/Mario Kart (U).lbl
 *   3. any .lbl in SD:/OxygenUI/labels whose name matches once both are
 *      tidied: tags like (U) [!] (V1.1) dropped, case, spaces and punctuation
 *      ignored, and a region letter left at the end of a label's name allowed
 *      ("Pokemon_-_Emerald_Version_U.lbl" matches "Pokemon - Emerald Version (U).gba").
 * A game without one gets a blank label, drawn from its name.
 *
 * .lbl: "AIRL", u16 width 156, u16 height 81, u16 colors (<= 208), u16 0,
 * the colors (BGR555), then 156x81 pixels, one byte each: 1..colors, 0 for
 * the four rounded corners. The cart template has the label slot empty;
 *   center cart  the label's colors go to palette 8..215 as they are
 *   half size    halved, and cut to 47 colors (median cut, done here once per
 *                game and kept for the last few games)
 *   thumb        sampled, palette 41..248
 *
 * Runs from IWRAM as ARM code; FatFs reads happen here too.
 */
#include <gba_base.h>
#include "common.h"
/* run once or rarely: kept in ROM, so IWRAM is left for the stack */
#define COLD __attribute__((section(".rodata.coldcode"), noinline))   /* (".text" from an .iwram.c file would go to IWRAM) */
#include "draw.h"
#include "fatfs/ff.h"

Game games[GAME_COUNT] EWRAM_BSS;
int game_n;

typedef struct {
	u16 path, file, lbl;     /* offsets in the name pool; NONE = not set */
	u32 bytes;
	s8 nor;
	u8 label;                /* 0 not looked up yet, 1 .lbl, 2 blank */
	u8 tint;
	u8 half_sd;              /* 1 = its half-size label is saved in SD:/OxygenUI/cache */
	u8 shell_opt;            /* 0 auto (from the game code), else a shell picked in the Library */
	char code[4];            /* the ROM header's game code; code[0] == 0: not read yet */
	u8 ver;                  /* the header's version byte (0xBC); 0xFF: not known */
	u32 phash, fhash;        /* gamedb_hash of the path and the file name: quick compares */
	u32 lstamp;              /* the .lbl's size and date: a changed file makes a new cache */
} GameX;
#define NONE 0xFFFF
static GameX gx[GAME_COUNT] EWRAM_BSS;
static char pool[40960] EWRAM_BSS;
static int pool_n;

static u8 lbl_buf[13064] EWRAM_BSS __attribute__((aligned(4)));
static int lbl_owner = -1;
#define LBL_PAL ((const u16 *)(lbl_buf + 12))
static int lbl_colors(void) { return lbl_buf[8] | (lbl_buf[9] << 8); }
static const u8 *lbl_px(void) { return lbl_buf + 12 + 2 * lbl_colors(); }

typedef struct { s16 owner; u16 age; u8 px[HALF_LABEL_W * HALF_LABEL_H]; u16 pal[HALF_LABEL_COLORS]; } HalfCache;
#define HC 6
static HalfCache hc[HC] EWRAM_BSS;
static u16 hc_clock;

static u8 lbuf[LABEL_W * LABEL_H] EWRAM_BSS;   /* blank labels are drawn here */
static u8 strip_buf[8 * 512] EWRAM_BSS;
static int strip_owner = -1;
static int labels_scanned;
int labels_beside_missed;

/* label colors for blank labels: 0 background, 1 dots, 2 tint, 3 ink */
enum { L_BG, L_DOT, L_TINT, L_INK };
#define RGB15(r, g, b) (((r) >> 3) | (((g) >> 3) << 5) | (((b) >> 3) << 10))
static const u16 tints[6] = {
	RGB15(0xA8, 0xCC, 0xF5), RGB15(0xF2, 0xB3, 0x3D), RGB15(0xFF, 0x8C, 0x7A),
	RGB15(0x7F, 0xDC, 0xE3), RGB15(0x8F, 0xD6, 0xA0), RGB15(0xB9, 0xB4, 0xD9),
};
static const u16 c_bg = RGB15(0x1E, 0x22, 0x46), c_dot = RGB15(0x30, 0x35, 0x5E), c_ink = RGB15(0xFF, 0xF4, 0xDC);

/* ---------------------------------------------------------------- names */
static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int same_name(const char *a, const char *b) {
	while (*a && lower(*a) == lower(*b)) { a++; b++; }
	return lower(*a) == lower(*b);
}
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static char *scpy(char *d, const char *s) { while ((*d = *s)) { d++; s++; } return d; }

static u16 pool_add(const char *s) {
	int n = slen(s) + 1;
	if (pool_n + n > (int)sizeof pool) return NONE;
	u16 at = pool_n;
	scpy(pool + pool_n, s);
	pool_n += n;
	return at;
}
static const char *P(u16 at) { return at == NONE ? 0 : pool + at; }

static const char *base_name(const char *path) {
	const char *b = path;
	for (const char *p = path; *p; p++) if (*p == '/') b = p + 1;
	return b;
}

/* "Castlevania - Aria of Sorrow (U) [!].gba" -> "Castlevania - Aria of Sorrow" */
COLD static void tidy(const char *file, char *out, int max) {
	int len = 0, dot = -1;
	while (file[len]) { if (file[len] == '.') dot = len; len++; }
	if (dot > 0) len = dot;
	int n = 0, depth = 0, space = 0;
	for (int i = 0; i < len && n < max - 1; i++) {
		char c = file[i];
		if (c == '(' || c == '[') { depth++; continue; }
		if (c == ')' || c == ']') { if (depth) depth--; continue; }
		if (depth) continue;
		if (c == '_') c = ' ';
		if (c == ' ') { space = 1; continue; }
		if (space && n) out[n++] = ' ';
		space = 0;
		if (n < max - 1) out[n++] = c;
	}
	out[n] = 0;
	if (!n) { for (n = 0; n < len && n < max - 1; n++) out[n] = file[n]; out[n] = 0; }
}

/* lowercase letters and digits only */
static void squash(const char *s, char *out, int max) {
	int n = 0;
	for (; *s && n < max - 1; s++) {
		int c = lower(*s);
		if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = c;
	}
	out[n] = 0;
}

/* a label name may end in a region and version left over from its tags: drop one of each */
static void drop_region(char *s) {
	int n = slen(s), k = n;
	while (k > 0 && s[k - 1] >= '0' && s[k - 1] <= '9') k--;
	if (k < n && k > 0 && s[k - 1] == 'v') { n = k - 1; s[n] = 0; }
	static const char *const tags[] = { "usa", "eur", "jpn", "ue", "u", "e", "j" };
	for (int i = 0; i < 7; i++) {
		int t = slen(tags[i]);
		if (n > t + 3 && same_name(s + n - t, tags[i])) { s[n - t] = 0; return; }
	}
}

static int glyph(char ch) { int i = (u8)ch - 32; return (i < 0 || i > 95) ? 0 : i; }

/* ---------------------------------------------------------------- registry */
void gamedb_init(void) {
	game_n = 0; pool_n = 0; lbl_owner = -1; strip_owner = -1; labels_scanned = 0;
	for (int i = 0; i < HC; i++) hc[i].owner = -1;
}

/* FNV-1a of the lowercased name: compared before the names themselves */
u32 gamedb_hash(const char *s) {
	u32 h = 2166136261u;
	for (; *s; s++) h = (h ^ (u8)lower(*s)) * 16777619u;
	return h;
}

static u32 name_hash(const char *s) {
	u32 h = 5381;
	for (; *s; s++) h = h * 33 + (u8)lower(*s);
	return h;
}

COLD static int new_game(const char *file, u32 bytes) {
	if (game_n >= GAME_COUNT) return -1;
	char t[64];
	tidy(file, t, sizeof t);
	u16 fo = pool_add(file), to = pool_add(t);
	if (fo == NONE || to == NONE) return -1;
	int g = game_n++;
	GameX *x = &gx[g];
	x->path = NONE; x->file = fo; x->lbl = NONE; x->bytes = bytes; x->nor = -1; x->label = 0; x->half_sd = 0; x->lstamp = 0;
	x->shell_opt = 0; x->code[0] = 0; x->ver = 0xFF;
	x->fhash = gamedb_hash(file); x->phash = 0;
	u32 h = name_hash(t);
	x->tint = h % 6;
	Game *gm = &games[g];
	gm->title = pool + to;
	gm->installed = 0;
	gm->tiles = blank_tiles;
	gm->bg_pal = blank_bgpal;
	gm->half_pal = blank_halfpal;
	gm->half[0] = blank_half0; gm->half[1] = blank_half1; gm->half[2] = blank_half2; gm->half[3] = blank_half3;
	gm->strip = strip_buf;
	int sw = 0;
	for (const char *p = gm->title; *p; p++) sw += font_adv[glyph(*p >= 'a' && *p <= 'z' ? *p - 32 : *p)];
	gm->strip_w = sw + 2 > 510 ? 510 : sw + 2;
	gm->strip_h = 7;
	gm->band = blank_band;
	gm->thumb = blank_thumb;
	gm->thumb_pal = blank_thumbpal;
	gm->blocks = (bytes + 0x1FFFF) >> 17;
	if (gm->blocks < 1) gm->blocks = 1;
	gm->shell = blank_shell;
	gm->theme_slot = (h >> 8) % 4;
	return g;
}

/* the label buffer, lent out for big jobs (install.c): whatever label it held is dropped */
COLD void *gamedb_scratch(void) { lbl_owner = -1; return lbl_buf; }
COLD void game_set_nor(int g, int nor) { if (g >= 0 && g < game_n) gx[g].nor = nor; }

int gamedb_find_path(const char *path) {
	u32 h = gamedb_hash(path);
	for (int g = 0; g < game_n; g++) if (gx[g].path != NONE && gx[g].phash == h && same_name(P(gx[g].path), path)) return g;
	return -1;
}

COLD int gamedb_add_file(const char *path, u32 bytes) {
	int g = gamedb_find_path(path);
	if (g >= 0) return g;
	const char *file = base_name(path);
	u32 fh = gamedb_hash(file);
	for (g = 0; g < game_n; g++)   /* a game in flash with this file name: same game */
		if (gx[g].path == NONE && gx[g].fhash == fh && same_name(P(gx[g].file), file)) break;
	if (g == game_n) { g = new_game(file, bytes); if (g < 0) return -1; }
	gx[g].path = pool_add(path);
	gx[g].phash = gamedb_hash(path);
	if (gx[g].label == 2) gx[g].label = 0;   /* now there's a folder to look in too */
	return g;
}

/* a file or folder on the SD card was renamed or moved: the games and labels under it
   follow. Their titles stay until the next power-on. Returns games changed. */
static int under(const char *a, const char *d, int n) {   /* a is d, or inside it */
	for (int i = 0; i < n; i++) if (lower(a[i]) != lower(d[i])) return 0;
	return a[n] == 0 || a[n] == '/';
}
COLD int gamedb_repath(const char *from, const char *to) {
	static char np[PATH_MAX_LEN + 4] EWRAM_BSS;
	int nf = slen(from), nt = slen(to), changed = 0;
	for (int g = 0; g < game_n; g++) {
		for (int k = 0; k < 2; k++) {
			u16 *at = k ? &gx[g].lbl : &gx[g].path;
			const char *p = P(*at);
			if (!p || !under(p, from, nf) || nt + slen(p + nf) >= (int)sizeof np) continue;
			scpy(scpy(np, to), p + nf);
			u16 o = pool_add(np);
			if (o == NONE) continue;
			*at = o;
			if (!k) { gx[g].phash = gamedb_hash(np); changed++; }
		}
	}
	return changed;
}

COLD int gamedb_add_nor(int idx, const char *file, u32 bytes) {
	int g;
	u32 fh = gamedb_hash(file);
	for (g = 0; g < game_n; g++) if (gx[g].fhash == fh && same_name(P(gx[g].file), file)) break;
	if (g == game_n) { g = new_game(file, bytes); if (g < 0) return -1; }
	gx[g].nor = idx;
	gx[g].bytes = bytes;
	{   /* the table keeps the header's title and game code: 12 + 4 letters */
		const char *c = nor_table[idx].gamename + 12;
		if (c[0] > ' ' && c[0] < 127) for (int i = 0; i < 4; i++) gx[g].code[i] = c[i];
	}
	games[g].blocks = (bytes + 0x1FFFF) >> 17;
	games[g].installed = 1;
	return g;
}

const char *game_path(int g) { return P(gx[g].path); }

/* ---- shells and game codes */
int game_code_known(int g) { return gx[g].code[0] != 0; }
/* code and version both known (the flash table gives an installed game's code but not its version) */
int game_id_known(int g) { return gx[g].code[0] != 0 && gx[g].ver != 0xFF; }
const char *game_code(int g) { return gx[g].code; }
void game_set_code(int g, const char *c) { for (int i = 0; i < 4; i++) gx[g].code[i] = c[i] ? c[i] : ' '; }
int game_ver(int g) { return gx[g].ver; }
void game_set_ver(int g, int v) { gx[g].ver = v; }
int game_shell_opt(int g) { return gx[g].shell_opt; }
void game_set_shell_opt(int g, int opt) { if (g >= 0 && g < game_n) gx[g].shell_opt = opt; }
/* a game by its path, or by file name for a game only in flash (store.c's "I" lines) */
COLD int gamedb_find_key(const char *key) {
	if (key[0] == '/') return gamedb_find_path(key);
	for (int g = 0; g < game_n; g++) if (gx[g].path == NONE && same_name(P(gx[g].file), key)) return g;
	return -1;
}
const char *game_key_text(int g) { return gx[g].path != NONE ? P(gx[g].path) : P(gx[g].file); }
int game_shell(int g) {   /* the shell actually shown */
	if (g < 0 || g >= game_n) return 0;
	if (gx[g].shell_opt) return gx[g].shell_opt <= SHELL_PICKABLE ? gx[g].shell_opt - 1 : 0;   /* opt k: shell k - 1 */
	if (gx[g].code[0])
		for (int i = 0; i < SHELL_CODE_COUNT; i++)
			if (gx[g].code[0] == shell_codes[i][0] && gx[g].code[1] == shell_codes[i][1] && gx[g].code[2] == shell_codes[i][2])
				return shell_codes[i][3];
	return 0;
}
/* swap a template's grey shell colors (pal[0 .. n-1]) for the game's shell */
static void recolor(int g, u16 *pal, int n) {
	int sh = game_shell(g);
	if (!sh) return;
	for (int i = 0; i < n; i++) {
		u16 c = pal[i];
		int r = c & 31, gg = (c >> 5) & 31, b = (c >> 10) & 31;
		int mx = r > gg ? (r > b ? r : b) : (gg > b ? gg : b), mn = r < gg ? (r < b ? r : b) : (gg < b ? gg : b);
		int L = (mx + mn) * 63 / 62;   /* lightness 0..63 */
		pal[i] = shell_ramps[sh][L > 63 ? 63 : L];
	}
}
const char *game_file(int g) { return P(gx[g].file); }
int game_nor(int g) { return gx[g].nor; }
u32 game_bytes(int g) { return gx[g].bytes; }

/* ---------------------------------------------------------------- finding labels */
static u32 stamp_of(const FILINFO *fi) { return (u32)fi->fsize ^ ((u32)fi->fdate << 16 | fi->ftime); }
static int found(int g, const char *path) {
	FILINFO fi;
	if (f_stat(path, &fi) != FR_OK || (fi.fattrib & AM_DIR)) return 0;
	gx[g].lbl = pool_add(path); gx[g].label = 1; gx[g].lstamp = stamp_of(&fi); gx[g].half_sd = 0;
	return 1;
}

/* path with its extension swapped for .lbl */
static void lbl_beside(const char *path, char *out) {
	char *e = scpy(out, path), *dot = 0;
	for (char *p = out; p < e; p++) { if (*p == '.') dot = p; if (*p == '/') dot = 0; }
	scpy(dot ? dot : e, ".lbl");
}

/* a pass over a ROM folder found "<rom name>.lbl" beside it */
COLD void game_set_label_beside(int g, const char *lbl_path, u32 size, u16 fdate, u16 ftime) {
	if (g < 0 || g >= game_n || gx[g].label == 1) return;
	FILINFO fi; fi.fsize = size; fi.fdate = fdate; fi.ftime = ftime;
	gx[g].lbl = pool_add(lbl_path); gx[g].label = 1; gx[g].lstamp = stamp_of(&fi); gx[g].half_sd = 0;
}

COLD static int lookup_direct(int g) {
	char p[PATH_MAX_LEN + 8];
	if (gx[g].path != NONE && slen(P(gx[g].path)) < PATH_MAX_LEN) {
		lbl_beside(P(gx[g].path), p);
		if (found(g, p)) return 1;
	}
	char *q = scpy(p, HOME "/labels/");
	if (slen(P(gx[g].file)) < 200) {
		lbl_beside(P(gx[g].file), q);
		if (found(g, p)) return 1;
	}
	return 0;
}

/* One pass over SD:/OxygenUI/labels for the games in want[] (n of them). A label named
   by game code wins over one found by name:
     AXVE-1.lbl  that code and version (the header's version byte, in decimal)
     AXVE.lbl    that code, any version
     Pokemon - Ruby Version (U).lbl   the game's tidied name, letters and digits only,
                 with or without a trailing region or version tag
   Names are compared by hash, so it's one quick pass however many games and labels. */
COLD static void scan_labels(const s16 *want, int n) {
	u32 *nh = (u32 *)lbl_buf;          /* name hashes, then priorities: lbl_buf as scratch */
	u8 *prio = (u8 *)(nh + 256);
	lbl_owner = -1;
	if (n > 256) n = 256;
	char a[64], b[64], t[96], p[PATH_MAX_LEN + 20];
	for (int i = 0; i < n; i++) { squash(games[want[i]].title, a, sizeof a); nh[i] = gamedb_hash(a); prio[i] = 0; }
	DIR dir; FILINFO fi;
	if (f_opendir(&dir, HOME "/labels") != FR_OK) return;
	while (f_readdir_quick(&dir, &fi) == FR_OK && fi.fname[0]) {
		if (fi.fattrib & AM_DIR) continue;
		int len = slen(fi.fname);
		if (len < 5 || !same_name(fi.fname + len - 4, ".lbl")) continue;
		int stem = len - 4, ver = -1, by_code = stem == 4;
		if (stem >= 6 && fi.fname[4] == '-') {   /* AXVE-1 */
			ver = 0; by_code = 1;
			for (int k = 5; k < stem; k++) {
				char c = fi.fname[k];
				if (c < '0' || c > '9') { by_code = 0; break; }
				ver = ver * 10 + c - '0';
			}
		}
		for (int k = 0; k < 4 && by_code; k++) {
			char c = fi.fname[k];
			if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) by_code = 0;
		}
		u32 ha = 0, hb = 0;
		if (!by_code) {
			tidy(fi.fname, t, sizeof t);
			squash(t, a, sizeof a);
			scpy(b, a);
			drop_region(b);
			ha = gamedb_hash(a); hb = gamedb_hash(b);
		}
		for (int i = 0; i < n; i++) {
			int g = want[i], pr = 0;
			if (by_code) {
				const char *c = gx[g].code;
				if (c[0] && lower(c[0]) == lower(fi.fname[0]) && lower(c[1]) == lower(fi.fname[1]) &&
				    lower(c[2]) == lower(fi.fname[2]) && lower(c[3]) == lower(fi.fname[3]))
					pr = ver < 0 ? 2 : ver == gx[g].ver ? 3 : 0;
			} else if (nh[i] == ha || nh[i] == hb) pr = 1;
			if (pr > prio[i]) {
				prio[i] = pr;
				scpy(scpy(p, HOME "/labels/"), fi.fname);
				gx[g].lbl = pool_add(p); gx[g].label = 1; gx[g].lstamp = stamp_of(&fi); gx[g].half_sd = 0;
			}
		}
	}
	f_closedir(&dir);
}

/* The labels pass's results are kept in SD:/OxygenUI/cache/labels.txt with a fingerprint
   of the labels folder's raw entries (names, sizes, dates): while the folder and the games
   are the same, power-on reads that instead of matching every label again. */
#define LCACHE HOME "/cache/labels.txt"
COLD static u32 lkey(int g) {   /* the game, its code and version: labels by code depend on them */
	u32 k = gx[g].path != NONE ? gx[g].phash : gx[g].fhash ^ 0x9E3779B9;
	u32 c = (u8)gx[g].code[0] | (u8)gx[g].code[1] << 8 | (u8)gx[g].code[2] << 16 | (u32)(u8)gx[g].code[3] << 24;
	return (k ^ c * 0x01000193u) + gx[g].ver * 0x9E3779B1u;
}
static char *hex8(char *p, u32 v) { for (int i = 7; i >= 0; i--) *p++ = "0123456789ABCDEF"[(v >> (4 * i)) & 15]; return p; }
COLD static u32 unhex(const char **pp) {
	const char *p = *pp; u32 v = 0;
	for (;;) {
		char c = *p;
		int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		if (d < 0) break;
		v = v * 16 + d; p++;
	}
	while (*p == ' ') p++;
	*pp = p;
	return v;
}

/* the folder's fingerprint; 0 = no folder */
COLD static int labels_sig(u32 *sig, u32 *entries) {
	DIR dir;
	if (f_opendir(&dir, HOME "/labels") != FR_OK) return 0;
	UINT n = 0; DWORD h = 0;
	FRESULT r = f_dirsig(&dir, &h, &n);
	f_closedir(&dir);
	*sig = h; *entries = n;
	return r == FR_OK;
}

/* 1 = every game in want[] was in the cache (and has its label set) */
COLD static int lcache_load(u32 sig, u32 entries, const s16 *want, int n) {
	FIL f; UINT got = 0;
	if (f_open(&f, LCACHE, FA_READ) != FR_OK) return 0;
	char *b = (char *)lbl_buf;
	lbl_owner = -1;
	f_read(&f, b, sizeof lbl_buf - 1, &got);
	f_close(&f);
	b[got] = 0;
	const char *p = b;
	if (got < 5 || b[0] != 'A' || b[1] != 'I' || b[2] != 'R' || b[3] != 'L') return 0;
	p += 5;
	if (unhex(&p) != sig || unhex(&p) != entries) return 0;
	static u8 hit[GAME_COUNT] EWRAM_BSS;
	for (int i = 0; i < n; i++) hit[i] = 0;
	int hits = 0;
	char path[PATH_MAX_LEN + 20];
	while (*p) {
		while (*p == '\r' || *p == '\n') p++;
		if (!*p) break;
		u32 k = unhex(&p), st = unhex(&p);
		const char *nm = p;
		while (*p && *p != '\r' && *p != '\n') p++;
		int len = p - nm;
		for (int i = 0; i < n; i++) {
			int g = want[i];
			if (hit[i] || lkey(g) != k) continue;
			hit[i] = 1; hits++;
			if (len == 1 && nm[0] == '-') break;   /* no label */
			if (len > 200) break;
			char *q = scpy(path, HOME "/labels/");
			for (int j = 0; j < len; j++) q[j] = nm[j];
			q[len] = 0;
			gx[g].lbl = pool_add(path); gx[g].label = 1; gx[g].lstamp = st; gx[g].half_sd = 0;
			break;
		}
	}
	if (hits == n) return 1;
	for (int i = 0; i < n; i++) if (gx[want[i]].label == 1) gx[want[i]].label = 0;   /* half a match: redo them all */
	return 0;
}

COLD static void lcache_save(u32 sig, u32 entries, const s16 *want, int n) {
	char *b = (char *)lbl_buf, *p = b, *end = b + sizeof lbl_buf - 8;
	lbl_owner = -1;
	p = scpy(p, "AIRL ");
	p = hex8(p, sig); *p++ = ' '; p = hex8(p, entries); p = scpy(p, "\r\n");
	for (int i = 0; i < n; i++) {
		int g = want[i];
		const char *nm = "-";
		if (gx[g].label == 1 && gx[g].lbl != NONE) {
			const char *lp = P(gx[g].lbl);
			const char *pre = HOME "/labels/";
			int k = 0;
			while (pre[k] && lower(lp[k]) == lower(pre[k])) k++;
			if (pre[k]) return;   /* not from the labels folder: don't cache */
			nm = lp + k;          /* after "/OxygenUI/labels/" */
		}
		if (p + 20 + slen(nm) > end) return;   /* too big to keep */
		p = hex8(p, lkey(g)); *p++ = ' ';
		p = hex8(p, gx[g].label == 1 ? gx[g].lstamp : 0); *p++ = ' ';
		p = scpy(p, nm); p = scpy(p, "\r\n");
	}
	store_put_cache(LCACHE, b, p - b, 0, 0, 0, 0);
}

COLD void gamedb_match_labels(void) {
	static s16 want[GAME_COUNT] EWRAM_BSS;
	int n = 0;
	if (!sd_ok) { for (int g = 0; g < game_n; g++) if (!gx[g].label) gx[g].label = 2; return; }
	for (int g = 0; g < game_n; g++)   /* labels beside ROMs were found by the folder passes */
		if (!gx[g].label && (!labels_beside_missed || !lookup_direct(g))) want[n++] = g;
	if (n) {
		u32 sig = 0, entries = 0;
		int have = labels_sig(&sig, &entries);
		if (have && lcache_load(sig, entries, want, n)) diag("labels: from the cache, games", 0, n, -1);
		else {
			scan_labels(want, n);
			for (int i = 0; i < n; i++) if (gx[want[i]].label != 1) gx[want[i]].label = 2;
			if (have) lcache_save(sig, entries, want, n);
			diag("labels: folder matched, games, entries", 0, n, entries);
		}
	}
	for (int i = 0; i < n; i++) if (gx[want[i]].label != 1) gx[want[i]].label = 2;
	labels_scanned = 1;
#ifdef LBL_TEST   /* emulator: match again, which should come from the cache just saved */
	static int again;
	if (!again++) {
		int k0 = 0; u32 h0 = 0;
		for (int i = 0; i < n; i++) if (gx[want[i]].label == 1) { k0++; h0 += gamedb_hash(P(gx[want[i]].lbl)) * (i + 1); }
		diag("  test: labels found first, hash", 0, k0, h0 & 0x7FFFFFFF);
		for (int i = 0; i < n; i++) { gx[want[i]].label = 0; gx[want[i]].lbl = NONE; }
		gamedb_match_labels();
		int k = 0; u32 h = 0;
		for (int i = 0; i < n; i++) if (gx[want[i]].label == 1) { k++; h += gamedb_hash(P(gx[want[i]].lbl)) * (i + 1); }
		diag("  test: labels found again, hash", 0, k, h & 0x7FFFFFFF);
	}
#endif
}

int game_has_label(int g) {
	if (g < 0 || g >= game_n) return 0;
	if (!gx[g].label) {
		if (!sd_ok) gx[g].label = 2;
		else if (!lookup_direct(g)) {
			s16 one = g;
			scan_labels(&one, 1);
			if (gx[g].label != 1) gx[g].label = 2;
		}
	}
	return gx[g].label == 1;
}

/* read the game's .lbl into lbl_buf; 0 = not usable (the game falls back to a blank label) */
static int load_lbl(int g) {
	if (lbl_owner == g) return 1;
	if (!game_has_label(g)) return 0;
	lbl_owner = -1;
	FIL f; UINT got = 0;
	int ok = f_open(&f, P(gx[g].lbl), FA_READ) == FR_OK;
	if (ok) { ok = f_read(&f, lbl_buf, sizeof lbl_buf, &got) == FR_OK; f_close(&f); }
	int n = lbl_buf[8] | (lbl_buf[9] << 8);
	ok = ok && lbl_buf[0] == 'A' && lbl_buf[1] == 'I' && lbl_buf[2] == 'R' && lbl_buf[3] == 'L' &&
	     (lbl_buf[4] | (lbl_buf[5] << 8)) == LABEL_W && (lbl_buf[6] | (lbl_buf[7] << 8)) == LABEL_H &&
	     n >= 1 && n <= 208 && got >= (UINT)(12 + 2 * n + LABEL_W * LABEL_H);
	if (!ok) { gx[g].label = 2; return 0; }
	const u8 *px = lbl_px();
	for (int i = 0; i < LABEL_W * LABEL_H; i++) if (px[i] > n) { gx[g].label = 2; return 0; }
	lbl_owner = g;
	return 1;
}

/* ---------------------------------------------------------------- half size: halve, then 47 colors */
static u8 cr[209], cg[209], cb[209];
static u8 cl[209];   /* brightness 0..124: picks the pixel closest to a 2x2 block's average */
#ifdef PERF_TEST
u32 perf_t[4];
#define PT(i) perf_t[i] += (REG16(0x04000108) | (REG16(0x0400010C) << 16))
#define PS(i) perf_t[i] -= (REG16(0x04000108) | (REG16(0x0400010C) << 16))
#else
#define PT(i)
#define PS(i)
#endif   /* the label's colors, split (IWRAM: read a lot) */

/* The hot arrays live in IWRAM (this file's plain statics); the label itself stays in
   EWRAM, so it is read a word at a time, and two rows at a time for halving. */
static u16 count[209];
static u8 map[209], ent[208];
static u8 bs[HALF_LABEL_COLORS], be[HALF_LABEL_COLORS], bch[HALF_LABEL_COLORS];
static int bscore[HALF_LABEL_COLORS];
static u32 rows2[2 * LABEL_W / 4 + 2];

static void box_score(int b) {
	if (be[b] - bs[b] < 2) { bscore[b] = -1; return; }
	int lr = 31, hr = 0, lg = 31, hg = 0, lb = 31, hb = 0, w = 0;
	for (int k = bs[b]; k < be[b]; k++) {
		int e = ent[k];
		int r = cr[e], gg = cg[e], bl = cb[e];
		if (r < lr) lr = r;
		if (r > hr) hr = r;
		if (gg < lg) lg = gg;
		if (gg > hg) hg = gg;
		if (bl < lb) lb = bl;
		if (bl > hb) hb = bl;
		w += count[e];
	}
	int ch = 0, range = hr - lr;
	if (hg - lg > range) { ch = 1; range = hg - lg; }
	if (hb - lb > range) { ch = 2; range = hb - lb; }
	bch[b] = ch;
	bscore[b] = (range + 1) * (w > 4000 ? 4000 : w);
}

/* ---- the half-size label saved on the SD card, so it's made once:
   SD:/OxygenUI/cache/<8 hex digits of the .lbl's path>.hlf
     "AIRH", u32 stamp of the .lbl (size and date), 47 colors, 78x40 pixels */
#define HLF_HEAD 8
static u32 cache_hash(int g) {
	u32 h = 2166136261u;
	for (const char *p = P(gx[g].lbl); *p; p++) h = (h ^ (u8)lower(*p)) * 16777619u;
	return h;
}
static int idx_dirty;   /* a half-size label was saved (or found) that the index doesn't list */
static void cache_name(int g, char *out) {
	u32 h = cache_hash(g);
	char *q = scpy(out, HOME "/cache/");
	for (int i = 7; i >= 0; i--) *q++ = "0123456789abcdef"[(h >> (i * 4)) & 15];
	scpy(q, ".hlf");
}

static HalfCache *cache_slot(void) {   /* an empty entry, or the one used longest ago */
	HalfCache *c = 0;
	for (int i = 0; i < HC && !c; i++) if (hc[i].owner < 0) c = &hc[i];
	if (!c) { c = &hc[0]; for (int i = 1; i < HC; i++) if ((u16)(hc_clock - hc[i].age) > (u16)(hc_clock - c->age)) c = &hc[i]; }
	return c;
}

static int cache_read(int g, HalfCache *c) {
	char name[40]; FIL f; UINT got; u8 head[HLF_HEAD];
	cache_name(g, name);
	if (f_open(&f, name, FA_READ) != FR_OK) return 0;
	int ok = f_read(&f, head, HLF_HEAD, &got) == FR_OK && got == HLF_HEAD &&
	         head[0] == 'A' && head[1] == 'I' && head[2] == 'R' && head[3] == 'H' &&
	         (head[4] | head[5] << 8 | head[6] << 16 | (u32)head[7] << 24) == gx[g].lstamp &&
	         f_read(&f, c->pal, sizeof c->pal, &got) == FR_OK && got == sizeof c->pal &&
	         f_read(&f, c->px, sizeof c->px, &got) == FR_OK && got == sizeof c->px;
	f_close(&f);
	return ok;
}

static void cache_write(int g, const HalfCache *c) {
	char name[40];
	u8 head[HLF_HEAD] = { 'A', 'I', 'R', 'H', gx[g].lstamp, gx[g].lstamp >> 8, gx[g].lstamp >> 16, gx[g].lstamp >> 24 };
	cache_name(g, name);
	if (!store_put_cache(name, head, HLF_HEAD, c->pal, sizeof c->pal, c->px, sizeof c->px)) { gx[g].half_sd = 1; idx_dirty = 1; }
}

/* ---- the cache index, SD:/OxygenUI/cache/index.bin: the label path hash and stamp of every
   half-size label saved. Read once per power-on, so games already done aren't opened one by
   one to check (that took a few seconds with 74 games). If a listed file turns out missing
   or damaged, the side cart is just made again when it's shown. */
#define IDX_PATH HOME "/cache/index.bin"
#define IDX_MAGIC 0x49524941   /* "AIRI" */
COLD void cache_index_load(void) {
	static int loaded;
#ifdef IDX_TEST
	extern int idx_test_reload; if (idx_test_reload) { loaded = 0; idx_test_reload = 0; }
#endif
	if (loaded || !sd_ok) return;
	loaded = 1;
	u32 *buf = (u32 *)lbl_buf;
	lbl_owner = -1;
	FIL f; UINT got = 0;
	if (f_open(&f, IDX_PATH, FA_READ) != FR_OK) return;
	f_read(&f, buf, sizeof lbl_buf, &got);
	f_close(&f);
	if (got < 8 || buf[0] != IDX_MAGIC) return;
	u32 n = buf[1];
	if (n > (got - 8) / 8) n = (got - 8) / 8;
	for (int g = 0; g < game_n; g++) {
		if (gx[g].label != 1 || gx[g].half_sd) continue;
		u32 h = cache_hash(g);
		for (u32 i = 0; i < n; i++)
			if (buf[2 + 2 * i] == h && buf[3 + 2 * i] == gx[g].lstamp) { gx[g].half_sd = 1; break; }
	}
}
#ifdef IDX_TEST
/* emulator test: forget which games are done, then ask the index; returns how many it vouched for */
int cache_index_selftest(void) {
	for (int g = 0; g < game_n; g++) gx[g].half_sd = 0;
	extern int idx_test_reload; idx_test_reload = 1;
	cache_index_load();
	int n = 0;
	for (int g = 0; g < game_n; g++) n += gx[g].half_sd;
	return n;
}
int idx_test_reload;
#endif
COLD void cache_index_save(void) {
	if (!idx_dirty || !sd_ok) return;
	idx_dirty = 0;
	u32 *buf = (u32 *)lbl_buf;
	lbl_owner = -1;
	int n = 0, max = sizeof lbl_buf / 8 - 1;
	for (int g = 0; g < game_n && n < max; g++)
		if (gx[g].label == 1 && gx[g].half_sd) { buf[2 + 2 * n] = cache_hash(g); buf[3 + 2 * n] = gx[g].lstamp; n++; }
	buf[0] = IDX_MAGIC; buf[1] = n;
	store_put_cache(IDX_PATH, buf, 8 + 8 * n, 0, 0, 0, 0);
}

static HalfCache *half_make(int g, HalfCache *c);

static HalfCache *half_for(int g) {
	for (int i = 0; i < HC; i++) if (hc[i].owner == g) { hc[i].age = ++hc_clock; return &hc[i]; }
	if (!game_has_label(g)) return 0;
	HalfCache *c = cache_slot();
	c->owner = -1;
	if (cache_read(g, c)) { gx[g].half_sd = 1; idx_dirty = 1; c->owner = g; c->age = ++hc_clock; return c; }
	if (!half_make(g, c)) return 0;
	cache_write(g, c);
	return c;
}

/* make sure the game's half-size label is on the SD card; 1 = it had to be made now */
int game_prepare(int g) {
	if (g < 0 || g >= game_n || gx[g].half_sd || !game_has_label(g)) return 0;
	HalfCache *c = cache_slot();
	c->owner = -1;
	if (cache_read(g, c)) { gx[g].half_sd = 1; idx_dirty = 1; c->owner = g; c->age = ++hc_clock; return 0; }
	if (half_make(g, c)) cache_write(g, c);
	return 1;
}
#ifdef CACHE_SELFTEST
/* emulator test only: make it, save it, read it back, compare. 1 = same */
int game_cache_check(int g) {
	static HalfCache a EWRAM_BSS, b EWRAM_BSS;
	if (!game_has_label(g)) return 1;
	if (!half_make(g, &a)) return 0;
	cache_write(g, &a);
	if (!cache_read(g, &b)) return 0;
	for (u32 i = 0; i < sizeof a.px; i++) if (a.px[i] != b.px[i]) return 0;
	for (int i = 0; i < HALF_LABEL_COLORS; i++) if (a.pal[i] != b.pal[i]) return 0;
	return 1;
}
#endif
int game_prepared(int g) { return g < 0 || g >= game_n || gx[g].half_sd || (gx[g].label == 2); }

static HalfCache *half_make(int g, HalfCache *c) {
	if (!load_lbl(g)) return 0;
	PS(0);
	const u16 *pal = LBL_PAL;
	const u8 *px = lbl_px();
	int n = lbl_colors();
	for (int i = 1; i <= n; i++) { u16 v = pal[i - 1]; cr[i] = v & 31; cg[i] = (v >> 5) & 31; cb[i] = (v >> 10) & 31; cl[i] = cr[i] + 2 * cg[i] + cb[i]; }
	/* how often each color is used (the pixels start 2-byte aligned: read them in halfwords) */
	for (int i = 0; i <= n; i++) count[i] = 0;
	const u16 *p16 = (const u16 *)px;
	for (int i = 0; i < LABEL_W * LABEL_H / 2; i++) { u16 v = p16[i]; count[v & 0xFF]++; count[v >> 8]++; }
	int m = 0;
	for (int i = 1; i <= n; i++) if (count[i]) ent[m++] = i;
	PT(0); PS(1);
	/* median cut over the label's own colors, weighted by use */
	int nb = 1; bs[0] = 0; be[0] = m;
	box_score(0);
	while (nb < HALF_LABEL_COLORS) {
		int best = -1, best_score = 0;
		for (int b = 0; b < nb; b++) if (bscore[b] > best_score) { best_score = bscore[b]; best = b; }
		if (best < 0) break;
		const u8 *key = bch[best] == 0 ? cr : bch[best] == 1 ? cg : cb;
		int s0 = bs[best], e0 = be[best], total = 0;
		{   /* sort the box by its widest channel: counting sort, the channel is 5 bits */
			static u8 tmp[208]; static u8 pos[33];
			for (int k = 0; k < 33; k++) pos[k] = 0;
			for (int i = s0; i < e0; i++) pos[key[ent[i]] + 1]++;
			for (int k = 1; k < 33; k++) pos[k] += pos[k - 1];
			for (int i = s0; i < e0; i++) tmp[pos[key[ent[i]]]++] = ent[i];
			for (int i = s0; i < e0; i++) ent[i] = tmp[i - s0];
		}
		for (int i = s0; i < e0; i++) total += count[ent[i]];
		int acc = 0, cut = e0 - 1;   /* split at the weighted middle */
		for (int i = s0; i < e0 - 1; i++) { acc += count[ent[i]]; if (acc * 2 >= total) { cut = i + 1; break; } }
		be[nb] = e0; bs[nb] = cut; be[best] = cut;
		box_score(best); box_score(nb);
		nb++;
	}
	for (int b = 0; b < nb; b++) {
		u32 r = 0, gg = 0, bl = 0, w = 0;
		for (int k = bs[b]; k < be[b]; k++) {
			int e = ent[k]; u32 cw = count[e];
			r += cr[e] * cw; gg += cg[e] * cw; bl += cb[e] * cw; w += cw;
			map[e] = b + 1;
		}
		if (!w) w = 1;
		c->pal[b] = (r / w) | ((gg / w) << 5) | ((bl / w) << 10);
	}
	for (int b = nb; b < HALF_LABEL_COLORS; b++) c->pal[b] = 0;
	map[0] = 0;
	PT(1); PS(2);
	/* halve: of each 2x2 block, keep the pixel whose brightness is closest to the block's */
	static const u8 recip[5] = { 0, 255, 128, 85, 64 };
	u8 *out = c->px;
	const u8 *r0 = (const u8 *)rows2, *r1 = r0 + LABEL_W;
	for (int y = 0; y < HALF_LABEL_H; y++) {
		const u16 *src = (const u16 *)(px + 2 * y * LABEL_W);   /* two rows into IWRAM */
		u16 *dst = (u16 *)rows2;
		for (int i = 0; i < LABEL_W; i++) dst[i] = src[i];
		for (int x = 0; x < HALF_LABEL_W; x++) {
			int q0 = r0[2 * x], q1 = r0[2 * x + 1], q2 = r1[2 * x], q3 = r1[2 * x + 1];
			int k = (q0 != 0) + (q1 != 0) + (q2 != 0) + (q3 != 0);
			if (!k) { *out++ = 0; continue; }
			int avg = (cl[q0] + cl[q1] + cl[q2] + cl[q3]) * recip[k] >> 8;   /* cl[0] is 0 */
			int bd = 1 << 30, pick = 0, d;
#define TRY(Q) if (Q) { d = cl[Q] - avg; if (d < 0) d = -d; if (d < bd) { bd = d; pick = Q; } }
			TRY(q0) TRY(q1) TRY(q2) TRY(q3)
#undef TRY
			*out++ = map[pick];
		}
	}
	PT(2);
	c->owner = g;
	c->age = ++hc_clock;
	return c;
}

void game_prefetch(int g) { if (g >= 0 && g < game_n && game_has_label(g)) half_for(g); }

/* ---------------------------------------------------------------- blank labels */
static int measure(const char *s, int n, int scale);
/* big letters keep a 1 px gap, not a doubled one */
static int adv_of(char ch, int scale, int bold) {
	int a = bold ? font_bold_adv[glyph(ch)] : font_adv[glyph(ch)];
	return a * scale - (scale - 1);
}
static int measure(const char *s, int n, int scale) {
	int w = 0;
	for (int i = 0; i < n; i++) w += adv_of(s[i], scale, 1);
	return n ? w - 1 : 0;   /* the last letter's gap doesn't count */
}

enum { K_CENTER, K_HALF, K_THUMB };

static void lfill(int w, int x0, int y0, int x1, int y1, int c) {
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) lbuf[y * w + x] = c;
}

/* one glyph, scaled; capitals land on rows y+2*scale .. y+6*scale */
static int lglyph(int w, int h, int x, int y, char ch, int c, int scale, int bold) {
	int gi = glyph(ch);
	const u16 *rows = bold ? &font_bold_rows[gi * 10] : &font_rows[gi * 10];
	for (int r = 0; r < 10; r++) {
		u16 bits = rows[r];
		for (int bx = 0; bits; bx++, bits >>= 1) {
			if (!(bits & 1)) continue;
			for (int sy = 0; sy < scale; sy++)
				for (int sx = 0; sx < scale; sx++) {
					int X = x + bx * scale + sx, Y = y + r * scale + sy;
					if (X >= 0 && X < w && Y >= 0 && Y < h) lbuf[Y * w + X] = c;
				}
		}
	}
	return adv_of(ch, scale, bold);
}

static void ltext(int w, int h, int x, int y, const char *s, int n, int c, int scale, int bold) {
	for (int i = 0; i < n && s[i]; i++) x += lglyph(w, h, x, y, s[i], c, scale, bold);
}

/* break the title into lines no wider than maxw; returns the number of lines */
static int wrap(const char *t, int maxw, int scale, int *start, int *len, int max_lines, int *cut) {
	int nl = 0, pos = 0;
	while (t[pos] && nl < max_lines) {
		while (t[pos] == ' ') pos++;
		if (!t[pos]) break;
		int s = pos, fit = -1, i = pos;
		for (;;) {
			int j = i;
			while (t[j] && t[j] != ' ') j++;
			if (measure(t + s, j - s, scale) > maxw) break;
			fit = j;
			if (!t[j]) break;
			i = j;
			while (t[i] == ' ') i++;
		}
		if (fit < 0) {   /* one word wider than the line: cut it */
			*cut = 1;
			fit = s + 1;
			while (t[fit] && t[fit] != ' ' && measure(t + s, fit + 1 - s, scale) <= maxw) fit++;
		}
		start[nl] = s; len[nl] = fit - s; nl++;
		pos = fit;
	}
	if (t[pos] && nl) {   /* more than fits: end the last line with ".." */
		while (t[pos] == ' ') pos++;
		if (t[pos]) len[nl - 1] = -len[nl - 1];
	}
	return nl;
}

static void render(int kind, int g) {
	const char *title = games[g].title;
	int w = kind == K_CENTER ? LABEL_W : kind == K_HALF ? HALF_LABEL_W : THUMB_LABEL_W;
	int h = kind == K_CENTER ? LABEL_H : kind == K_HALF ? HALF_LABEL_H : THUMB_LABEL_H;
	int band = kind == K_CENTER ? 13 : kind == K_HALF ? 6 : 4;
	int top = kind == K_CENTER ? 2 : 1;
	lfill(w, 0, 0, w - 1, h - 1, L_BG);
	if (kind == K_CENTER)
		for (int y = 2; y < h - band; y += 4)
			for (int x = 1; x < w; x += 4) lbuf[y * w + x] = L_DOT;
	lfill(w, 0, 0, w - 1, top - 1, L_TINT);
	lfill(w, 0, h - band, w - 1, h - 1, L_TINT);

	if (kind == K_CENTER) {   /* ROM size in the band */
		char s[12], *p = s;
		int kb = (int)((gx[g].bytes + 1023) / 1024);
		if (kb >= 1024) { int mb = kb / 1024, t = (kb % 1024) * 10 / 1024;
			char d[8]; int n = 0; do { d[n++] = '0' + mb % 10; mb /= 10; } while (mb);
			while (n) *p++ = d[--n];
			if (t) { *p++ = '.'; *p++ = '0' + t; }
			*p++ = ' '; *p++ = 'M'; *p++ = 'B'; }
		else { char d[8]; int n = 0, v = kb; do { d[n++] = '0' + v % 10; v /= 10; } while (v);
			while (n) *p++ = d[--n];
			*p++ = ' '; *p++ = 'K'; *p++ = 'B'; }
		*p = 0;
		ltext(w, h, 5, h - band + 1, s, 12, L_BG, 1, 0);
		ltext(w, h, w - 5 - measure("GBA", 3, 1), h - band + 1, "GBA", 3, L_BG, 1, 1);
	}

	/* the name, as big as fits */
	int margin = kind == K_CENTER ? 7 : kind == K_HALF ? 3 : 2;
	int y0 = top + (kind == K_CENTER ? 3 : 1), y1 = h - band - (kind == K_CENTER ? 3 : 1);
	int start[8], len[8], nl = 0, scale = kind == K_CENTER ? 2 : 1, pitch = 0;
	for (;;) {
		pitch = scale == 2 ? 15 : kind == K_CENTER ? 9 : 7;
		int lines = (y1 - y0 + 1 - 5 * scale) / pitch + 1;
		if (lines > 8) lines = 8;
		int cut = 0;
		nl = wrap(title, w - 2 * margin, scale, start, len, lines, &cut);
		if (scale == 1 || (len[nl - 1] >= 0 && !cut)) break;   /* big letters only when every word fits whole */
		scale = 1;
	}
	int block = (nl - 1) * pitch + 5 * scale;
	int y = y0 + (y1 - y0 + 1 - block) / 2 - 2 * scale;
	for (int i = 0; i < nl; i++, y += pitch) {
		int n = len[i] < 0 ? -len[i] : len[i];
		int lw = measure(title + start[i], n, scale) + (len[i] < 0 ? measure("..", 2, scale) + 1 : 0);
		int x = (w - lw) / 2;
		const char *s = title + start[i];
		if (kind != K_THUMB) {   /* shadow in the tint, one pixel down-right */
			ltext(w, h, x + 1, y + 1, s, n, L_TINT, scale, 1);
			if (len[i] < 0) ltext(w, h, x + 2 + measure(s, n, scale), y + 1, "..", 2, L_TINT, scale, 1);
		}
		ltext(w, h, x, y, s, n, L_INK, scale, 1);
		if (len[i] < 0) ltext(w, h, x + 1 + measure(s, n, scale), y, "..", 2, L_INK, scale, 1);
	}
}


/* ---------------------------------------------------------------- into VRAM (16-bit writes only) */
static int is_corner(int x, int y) {
	int cx = x < 2 ? x : x >= LABEL_W - 2 ? LABEL_W - 1 - x : 9;
	int cy = y < 2 ? y : y >= LABEL_H - 2 ? LABEL_H - 1 - y : 9;
	return cx + cy <= 1;
}

static void put8(volatile u16 *base, int off, int c) {
	volatile u16 *p = &base[off >> 1];
	u16 v = *p;
	*p = (off & 1) ? (v & 0x00FF) | (c << 8) : (v & 0xFF00) | c;
}

static void blank_colors(int g, u16 *pal, int first) {   /* first = palette index of L_BG */
	const u16 colors[4] = { c_bg, c_dot, tints[gx[g].tint], c_ink };
	for (int c = 0; c < 4; c++) pal[first - 1 + c] = colors[c];
}

void game_center(int g, u16 *pal) {
	for (int i = 0; i < CART_PAL_COUNT; i++) pal[i] = blank_bgpal[i];
	recolor(g, pal, 7);            /* shell: 1..7 */
	volatile u16 *base = (volatile u16 *)(VRAM_ADDR + 64);   /* cart tiles start at tile 1 */
	const u8 *src;
	int add;
	if (load_lbl(g)) {
		src = lbl_px(); add = CART_LABEL_BASE - 1;
		int n = lbl_colors();
		for (int i = 1; i <= n; i++) pal[CART_LABEL_BASE - 2 + i] = LBL_PAL[i - 1];
	} else {
		render(K_CENTER, g); src = lbuf; add = CART_LABEL_BASE;
		blank_colors(g, pal, CART_LABEL_BASE);
	}
	int lbl = src != lbuf;
	for (int y = 0; y < LABEL_H; y++) {
		int Y = LABEL_Y + y;
		for (int x = 0; x < LABEL_W; x += 2) {
			int X = LABEL_X + x;   /* even */
			int off = ((Y >> 3) * 25 + (X >> 3)) * 64 + (Y & 7) * 8 + (X & 7);
			volatile u16 *p = &base[off >> 1];
			u16 v = *p;
			int lo = v & 0xFF, hi = v >> 8;
			int a = src[y * LABEL_W + x], b = src[y * LABEL_W + x + 1];
			if (lbl ? a != 0 : !is_corner(x, y)) lo = a + add;
			if (lbl ? b != 0 : !is_corner(x + 1, y)) hi = b + add;
			*p = lo | (hi << 8);
		}
	}
}

void game_half(void *dst, int pal_add, int g, u16 *pal) {
	for (int i = 0; i < HALF_PAL_COUNT; i++) pal[i] = blank_halfpal[i];
	recolor(g, pal, HALF_LABEL_BASE - 1);   /* shell: 1..14 (pal[k] is index k + 1) */
	volatile u16 *base = (volatile u16 *)dst;
	HalfCache *c = game_has_label(g) ? half_for(g) : 0;
	const u8 *src;
	int add;
	if (c) {
		src = c->px; add = HALF_LABEL_BASE - 1;
		for (int i = 0; i < HALF_LABEL_COLORS; i++) pal[HALF_LABEL_BASE - 1 + i] = c->pal[i];
	} else {
		render(K_HALF, g); src = lbuf; add = HALF_LABEL_BASE;
		blank_colors(g, pal, HALF_LABEL_BASE);
	}
	for (int y = 0; y < HALF_LABEL_H; y++)
		for (int x = 0; x < HALF_LABEL_W; x++) {
			int v = src[y * HALF_LABEL_W + x];
			int corner = (x == 0 || x == HALF_LABEL_W - 1) && (y == 0 || y == HALF_LABEL_H - 1);
			if (c ? !v : corner) continue;
			int X = HALF_LABEL_X + x, Y = HALF_LABEL_Y + y;
			int tile = (X >= 64 ? 64 : 0) + (Y >> 3) * 8 + ((X & 63) >> 3);
			put8(base, tile * 64 + (Y & 7) * 8 + (X & 7), v + add + pal_add);
		}
}

void game_thumb(void *dst, int g, u16 *pal) {
	for (int i = 0; i < 255; i++) pal[i] = blank_thumbpal[i];
	recolor(g, pal, THUMB_LABEL_BASE - 1);  /* shell: 1..40 (pal[k] is index k + 1) */
	volatile u16 *base = (volatile u16 *)dst;
	if (load_lbl(g)) {
		const u8 *px = lbl_px();
		int n = lbl_colors();
		for (int i = 1; i <= n; i++) pal[THUMB_LABEL_BASE - 2 + i] = LBL_PAL[i - 1];
		for (int y = 0; y < THUMB_LABEL_H; y++)
			for (int x = 0; x < THUMB_LABEL_W; x++) {
				int v = px[((y * LABEL_H + LABEL_H / 2) / THUMB_LABEL_H) * LABEL_W + (x * LABEL_W + LABEL_W / 2) / THUMB_LABEL_W];
				int corner = (x == 0 || x == THUMB_LABEL_W - 1) && (y == 0 || y == THUMB_LABEL_H - 1);
				if (!v || corner) continue;
				int X = THUMB_LABEL_X + x, Y = THUMB_LABEL_Y + y;
				put8(base, ((Y >> 3) * 8 + (X >> 3)) * 64 + (Y & 7) * 8 + (X & 7), v + THUMB_LABEL_BASE - 1);
			}
		return;
	}
	render(K_THUMB, g);
	blank_colors(g, pal, THUMB_LABEL_BASE);
	for (int y = 0; y < THUMB_LABEL_H; y++)
		for (int x = 0; x < THUMB_LABEL_W; x++) {
			int X = THUMB_LABEL_X + x, Y = THUMB_LABEL_Y + y;
			int corner = (x == 0 || x == THUMB_LABEL_W - 1) && (y == 0 || y == THUMB_LABEL_H - 1);
			if (!corner) put8(base, ((Y >> 3) * 8 + (X >> 3)) * 64 + (Y & 7) * 8 + (X & 7), THUMB_LABEL_BASE + lbuf[y * THUMB_LABEL_W + x]);
		}
}

/* the name along the top of the cart: 6 = letter, 2 = its shadow (shell ramp indices) */
void game_strip(int g) {
	if (g < 0 || g >= game_n || strip_owner == g) return;
	strip_owner = g;
	const Game *gm = &games[g];
	int w = gm->strip_w;
	for (int i = 0; i < 7 * w; i++) strip_buf[i] = 0;
	int x = 0;
	for (const char *p = gm->title; *p; p++) {
		char ch = (*p >= 'a' && *p <= 'z') ? *p - 32 : *p;
		int gi = glyph(ch);
		for (int r = 0; r < 6; r++) {
			u16 bits = font_rows[gi * 10 + 2 + r];
			for (int bx = 0; bits; bx++, bits >>= 1) {
				if (!(bits & 1)) continue;
				int X = x + bx;
				if (X + 1 >= w) continue;
				strip_buf[r * w + X] = 6;
				if (strip_buf[(r + 1) * w + X + 1] != 6) strip_buf[(r + 1) * w + X + 1] = 2;
			}
		}
		x += font_adv[gi];
	}
}
