#include <string.h>
/*
 * Oxygen - our own files on the SD card, all in SD:/OxygenUI/
 *
 *   settings.txt   the menu's settings, one "name=value" per line
 *   library.txt    the Library, in the order things were added:
 *                    G <path>   a game added on its own
 *                    F <path>   a folder: every .gba in it (and 3 levels of
 *                               folders below) is in the Library
 *                    J <code> <version> <color> <save> <path or file name>
 *                               what's known about a game: the 4-letter code and
 *                               version byte (hex) from its ROM header (read once),
 *                               its Cart color (0 Auto, k = color k - 1) and Save
 *                               type (0 Auto). Alpha 3's "I <code> <color> <path>"
 *                               lines are still read.
 *   labels/        .lbl label files (see gamedb.iwram.c)
 *   cache/         half-size labels made from them, so they're made only once
 *
 * Files are written as name.tmp first, then swapped in, so a power cut never
 * leaves half a file. Nothing outside SD:/OxygenUI/ is ever written: every
 * write goes through put_file(), which refuses any other path.
 */
#include <gba_base.h>
#include "common.h"
#include "fatfs/ff.h"
#include "fatfs/diskio.h"
FATFS *air_fs(void);

#define MAX_DIRS 16
static char dirs[MAX_DIRS][PATH_MAX_LEN] EWRAM_BSS;
static int dir_n;
static char text[20480] EWRAM_BSS;   /* file contents being read or written */

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int starts_with(const char *s, const char *p) { while (*p) if (lower(*s++) != lower(*p++)) return 0; return 1; }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int same(const char *a, const char *b);
static char *scpy(char *d, const char *s) { while ((*d = *s)) { d++; s++; } return d; }
static char *num(char *p, int v) { char t[12]; int n = 0; do { t[n++] = '0' + v % 10; v /= 10; } while (v); while (n) *p++ = t[--n]; *p = 0; return p; }

/* ---------------------------------------------------------------- writing (SD:/OxygenUI only) */
static int trace;   /* log each step (not for boot.txt itself) */
static void step(const char *what, int r) { if (trace) diag(what, 0, r, -1); }
/* the file on the card already holds exactly this: no need to write it */
static int same_on_card(const char *path, const char *data, int n) {
	FIL f; UINT got;
	u8 buf[256];
	if (f_open(&f, path, FA_READ) != FR_OK) return 0;
	int same = (int)f_size(&f) == n;
	for (int at = 0; same && at < n; at += got) {
		if (f_read(&f, buf, sizeof buf, &got) != FR_OK || !got) { same = 0; break; }
		for (UINT i = 0; i < got && same; i++) if (buf[i] != (u8)data[at + i]) same = 0;
	}
	f_close(&f);
	return same;
}

static int put_file(const char *path, const char *data, int n) {
	if (!sd_ok || !starts_with(path, HOME "/") ) return 1;
	char tmp[64];
	if (slen(path) > 50) return 1;
	if (same_on_card(path, data, n)) { step("    put_file: unchanged, not written", n); return 0; }
	scpy(scpy(tmp, path), ".tmp");
	f_mkdir(HOME);
	FIL f; UINT done;
	FRESULT r = f_open(&f, tmp, FA_WRITE | FA_CREATE_ALWAYS);
	step("    put_file: open .tmp, bytes", n);
	step("    put_file: open result", r);
	if (r != FR_OK) return 1;
	r = f_write(&f, data, n, &done);
	step("    put_file: write result", r);
	int bad = r != FR_OK || (int)done != n;
	r = f_close(&f);
	step("    put_file: close result", r);
	if (r != FR_OK) bad = 1;
	if (bad) { f_unlink(tmp); return 1; }
	r = f_unlink(path);
	step("    put_file: unlink old result", r);
	r = f_rename(tmp, path);
	step("    put_file: rename result", r);
	return r != FR_OK;
}

int store_put_text(const char *path, const char *data, int n) { return put_file(path, data, n); }
/* the end of a text file, at most max - 1 bytes (whole lines) */
int store_get_text(const char *path, char *out, int max) {
	if (!sd_ok) return -1;
	FIL f; UINT got = 0;
	if (f_open(&f, path, FA_READ) != FR_OK) return -1;
	FSIZE_t sz = f_size(&f);
	if (sz > (FSIZE_t)(max - 1)) f_lseek(&f, sz - (max - 1));
	f_read(&f, out, max - 1, &got);
	f_close(&f);
	int start = 0;
	if (sz > (FSIZE_t)(max - 1)) { while (start < (int)got && out[start] != '\n') start++; if (start < (int)got) start++; }
	for (int i = start; i < (int)got; i++) out[i - start] = out[i];
	return got - start;
}

/* a cache file: written in place (a damaged one fails its checks and is made again) */
int store_put_cache(const char *path, const void *a, int na, const void *b, int nb, const void *c, int nc) {
	if (!sd_ok || !starts_with(path, HOME "/cache/")) return 1;
	f_mkdir(HOME);
	f_mkdir(HOME "/cache");
	FIL f; UINT done;
	if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return 1;
	int bad = 0;
	const void *part[3] = { a, b, c }; int len[3] = { na, nb, nc };
	for (int i = 0; i < 3 && !bad; i++) bad = f_write(&f, part[i], len[i], &done) != FR_OK || (int)done != len[i];
	if (f_close(&f) != FR_OK) bad = 1;
	if (bad) f_unlink(path);
	return bad;
}

static int get_file(const char *path, char *out, int max) {
	FIL f; UINT got = 0;
	char tmp[64];
	if (f_open(&f, path, FA_READ) != FR_OK) {   /* a swap that didn't finish: the new file is still there */
		if (slen(path) > 50) return -1;
		scpy(scpy(tmp, path), ".tmp");
		if (f_open(&f, tmp, FA_READ) != FR_OK) return -1;
	}
	f_read(&f, out, max - 1, &got);
	f_close(&f);
	out[got] = 0;
	return got;
}

/* ---------------------------------------------------------------- settings */
static const struct { const char *name; u8 *v; u8 count; } knobs[] = {
	{ "theme", &cfg.theme, 3 }, { "accent", &cfg.accent, 4 }, { "bars", &cfg.bars, 2 },
	{ "speed", &cfg.speed, 3 }, { "float", &cfg.float_on, 2 }, { "order", &cfg.order, 3 },
	{ "avoid", &cfg.avoid, 3 },
	{ "backup", &cfg.backup, 2 },   /* Save backup: 0 on boot, 1 ask first (Oxygen's own; the official kernel keeps its) */
};
#define KNOBS (int)(sizeof knobs / sizeof knobs[0])

void store_save_settings(void) {
	char *p = scpy(text, "# Oxygen settings\r\n");
	for (int i = 0; i < KNOBS; i++) { p = scpy(p, knobs[i].name); *p++ = '='; p = num(p, *knobs[i].v); p = scpy(p, "\r\n"); }
	put_file(HOME "/settings.txt", text, p - text);
}

static void load_settings(void) {
	if (get_file(HOME "/settings.txt", text, sizeof text) <= 0) return;
	for (char *line = text; *line; ) {
		char *end = line;
		while (*end && *end != '\n') end++;
		char keep = *end; *end = 0;
		for (int i = 0; i < KNOBS; i++) {
			int n = slen(knobs[i].name);
			if (starts_with(line, knobs[i].name) && line[n] == '=') {
				int v = 0;
				for (char *q = line + n + 1; *q >= '0' && *q <= '9'; q++) v = v * 10 + *q - '0';
				if (v < knobs[i].count) *knobs[i].v = v;
			}
		}
		*end = keep;
		line = *end ? end + 1 : end;
	}
}

/* ---------------------------------------------------------------- folders */
static int is_rom(const char *name) {
	int n = slen(name);
	return n > 4 && starts_with(name + n - 4, ".gba");
}

/* path a inside folder d (or d itself)? */
static int inside(const char *a, const char *d) {
	int n = slen(d);
	if (!starts_with(a, d)) return 0;
	return a[n] == 0 || a[n] == '/' || (n == 1 && d[0] == '/');
}

static int is_lbl(const char *name) {
	int n = slen(name);
	return n > 4 && starts_with(name + n - 4, ".lbl");
}

/* ---- labels beside ROMs. A folder is read once at power-on; the .lbl files seen on the
   way are noted here, then matched to the folder's games when the pass is over (a label
   can come before its ROM in the folder). */
static u8 lbl_seen[6144] EWRAM_BSS;   /* per label: size (4), date (2), time (2), name, 0 */
static int lbl_seen_n;

static void lbl_note(const FILINFO *fi) {
	int L = slen(fi->fname);
	if (lbl_seen_n + 8 + L + 1 > (int)sizeof lbl_seen) { labels_beside_missed = 1; return; }
	u8 *p = lbl_seen + lbl_seen_n;
	u32 sz = (u32)fi->fsize;
	p[0] = sz; p[1] = sz >> 8; p[2] = sz >> 16; p[3] = sz >> 24;
	p[4] = fi->fdate; p[5] = fi->fdate >> 8; p[6] = fi->ftime; p[7] = fi->ftime >> 8;
	scpy((char *)p + 8, fi->fname);
	lbl_seen_n += 8 + L + 1;
}

static char join_buf[PATH_MAX_LEN + 8] EWRAM_BSS;
static char *join(const char *folder, const char *name) {
	char *p = scpy(join_buf, folder);
	if (p[-1] != '/') *p++ = '/';
	scpy(p, name);
	return join_buf;
}

/* labels noted since mark, for the games in folder */
static void lbl_match(const char *folder, int mark) {
	static char lp[PATH_MAX_LEN + 8] EWRAM_BSS;
	for (int i = mark; i < lbl_seen_n; ) {
		const u8 *p = lbl_seen + i;
		const char *name = (const char *)p + 8;
		int L = slen(name);
		i += 8 + L + 1;
		if (slen(folder) + L + 2 >= PATH_MAX_LEN) continue;
		scpy(lp, join(folder, name));                      /* the label's path */
		scpy(join_buf + slen(join_buf) - 4, ".gba");       /* its ROM's path */
		int g = gamedb_find_path(join_buf);
		if (g < 0) continue;
		game_set_label_beside(g, lp, p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24, p[4] | p[5] << 8, p[6] | p[7] << 8);
	}
}

/* ---- game codes, read straight from a ROM's first sector while its folder is being read
   (no second search of the folder). Only for games whose code isn't saved yet. */
int store_codes_new;                      /* codes read that library.txt doesn't have yet */
static u32 saved_codes[GAME_COUNT] EWRAM_BSS;   /* while loading: path hashes of games library.txt has codes for */
static int saved_n, loading;
static u32 sector_buf[128] __attribute__((section(".sbss")));

static void code_from_entry(int g, const FILINFO *fi) {
	if (g < 0 || game_id_known(g) || fi->fsize < 0xC0) return;
	if (loading) { u32 h = gamedb_hash(game_path(g)); for (int i = 0; i < saved_n; i++) if (saved_codes[i] == h) return; }
	LBA_t sec = f_first_sector(air_fs(), fi->fclust);
	if (!sec || disk_read(0, (BYTE *)sector_buf, sec, 1) != RES_OK) return;
	char c[4];
	for (int i = 0; i < 4; i++) { c[i] = ((const char *)sector_buf)[0xAC + i]; if (c[i] <= ' ' || c[i] >= 127) c[i] = '_'; }
	game_set_code(g, c);
	game_set_ver(g, ((const u8 *)sector_buf)[0xBC]);
	store_codes_new++;
}

static char walk[PATH_MAX_LEN + 4] EWRAM_BSS;
static int scan(int depth) {   /* adds the .gba files under walk[] to the Library */
	DIR dir; FILINFO fi;
	int added = 0, n = slen(walk), mark = lbl_seen_n;
	if (f_opendir(&dir, walk) != FR_OK) return 0;
	while (f_readdir_quick(&dir, &fi) == FR_OK && fi.fname[0]) {
		if (fi.fattrib & (AM_HID | AM_SYS)) continue;
		int fl = slen(fi.fname);
		if (n + 1 + fl >= PATH_MAX_LEN) continue;
		if (!(fi.fattrib & AM_DIR) && is_lbl(fi.fname)) { lbl_note(&fi); continue; }
		char *p = walk + n;
		if (n > 1) *p++ = '/';
		scpy(p, fi.fname);
		if (fi.fattrib & AM_DIR) { if (depth < 3) added += scan(depth + 1); }
		else if (is_rom(fi.fname)) {
			int g = gamedb_add_file(walk, (u32)fi.fsize);
			if (g >= 0 && !lib_has(g)) { lib_add(g); added++; }
			code_from_entry(g, &fi);
		}
		walk[n] = 0;
	}
	f_closedir(&dir);
	lbl_match(walk, mark);
	lbl_seen_n = mark;
	return added;
}

int lib_dir_n(void) { return dir_n; }
const char *lib_dir(int i) { return dirs[i]; }
static int same(const char *a, const char *b) { return slen(a) == slen(b) && starts_with(a, b); }
int lib_dir_has(const char *path) { for (int i = 0; i < dir_n; i++) if (same(dirs[i], path)) return 1; return 0; }

int lib_dir_add(const char *path) {
	if (lib_dir_has(path) || dir_n >= MAX_DIRS || slen(path) >= PATH_MAX_LEN) return -1;
	scpy(dirs[dir_n++], path);
	scpy(walk, path);
	return scan(0);
}

int lib_dir_remove(const char *path) {
	int k = -1;
	for (int i = 0; i < dir_n; i++) if (same(dirs[i], path)) k = i;
	if (k < 0) return 0;
	for (int i = k; i < dir_n - 1; i++) scpy(dirs[i], dirs[i + 1]);
	dir_n--;
	int removed = 0;
	for (int i = lib_n - 1; i >= 0; i--) {
		int g = lib_list[i];
		const char *p = game_path(g);
		if (lib_own[g] || !p || !inside(p, path)) continue;
		int other = 0;
		for (int d = 0; d < dir_n; d++) if (inside(p, dirs[d])) other = 1;
		if (!other) { lib_remove(g); removed++; }
	}
	return removed;
}

/* ---------------------------------------------------------------- Browser file changes */
int gamedb_repath(const char *from, const char *to);

/* from was renamed or moved to to: Library games and folders under it follow */
void lib_paths_moved(const char *from, const char *to) {
	int changed = gamedb_repath(from, to), n = slen(from), nt = slen(to);
	for (int i = 0; i < dir_n; i++)
		if (inside(dirs[i], from) && nt + slen(dirs[i] + n) < PATH_MAX_LEN) {
			char t[PATH_MAX_LEN];
			scpy(scpy(t, to), dirs[i] + n);
			scpy(dirs[i], t);
			changed++;
		}
	if (changed) store_save_library();
}

/* path was deleted (or replaced): its games leave the Library, its folders stop being
   Library folders */
void lib_paths_gone(const char *path) {
	int changed = 0;
	for (int i = dir_n - 1; i >= 0; i--)
		if (inside(dirs[i], path)) { char t[PATH_MAX_LEN]; scpy(t, dirs[i]); lib_dir_remove(t); changed = 1; }
	for (int i = lib_n - 1; i >= 0; i--) {
		int g = lib_list[i];
		const char *p = game_path(g);
		if (p && inside(p, path)) { lib_remove(g); changed = 1; }
	}
	if (changed) store_save_library();
}

/* ---------------------------------------------------------------- the Library */
void store_save_library(void) {
	char *p = scpy(text, "# Oxygen Library: G = a game, F = a folder\r\n");
	char *end = text + sizeof text - PATH_MAX_LEN - 8;
	for (int i = 0; i < dir_n && p < end; i++) { p = scpy(scpy(p, "F "), dirs[i]); p = scpy(p, "\r\n"); }
	for (int i = 0; i < lib_n && p < end; i++) {
		int g = lib_list[i];
		if (!lib_own[g] || !game_path(g)) continue;
		p = scpy(scpy(p, "G "), game_path(g)); p = scpy(p, "\r\n");
	}
	for (int i = 0; i < lib_n && p < end; i++) {   /* what's known about each game */
		int g = lib_list[i];
		if (!game_code_known(g) && !game_shell_opt(g) && !save_override[g]) continue;
		const char *c = game_code_known(g) ? game_code(g) : "____";
		p = scpy(p, "J ");
		for (int k = 0; k < 4; k++) *p++ = (c[k] > ' ' && c[k] < 127) ? c[k] : '_';
		*p++ = ' ';
		int v = game_ver(g);
		*p++ = "0123456789ABCDEF"[(v >> 4) & 15]; *p++ = "0123456789ABCDEF"[v & 15];
		*p++ = ' ';
		p = num(p, game_shell_opt(g));
		*p++ = ' ';
		p = num(p, save_override[g]);
		*p++ = ' ';
		p = scpy(p, game_key_text(g)); p = scpy(p, "\r\n");
	}
	if (put_file(HOME "/library.txt", text, p - text)) diag("library.txt: couldn't save it, bytes", 0, p - text, -1);
}

/* The Library's own games ("G" lines) are found with one read of each folder they're in,
   not one search per game: a folder of 450 ROMs takes about a tenth of a second either
   way, so 40 games in it cost one pass instead of 40. */
typedef struct { const char *path; u32 fhash; s16 g; u16 state, folder_len; } Pend;
static Pend pend[GAME_COUNT] EWRAM_BSS;

static int folder_len(const char *path) { int k = 0; for (int i = 0; path[i]; i++) if (path[i] == '/') k = i; return k; }

static void find_games(int n) {
	static char folder[PATH_MAX_LEN] EWRAM_BSS;
	for (int i = 0; i < n; i++) {
		if (pend[i].state) continue;
		int fl = pend[i].folder_len;
		for (int k = 0; k < fl; k++) folder[k] = pend[i].path[k];
		folder[fl ? fl : 1] = 0;
		if (!fl) folder[0] = '/';
		for (int j = i; j < n; j++)   /* every game waiting in this folder */
			if (!pend[j].state && pend[j].folder_len == fl && starts_with(pend[j].path, folder)) pend[j].state = 1;
		DIR dir; FILINFO fi;
		int mark = lbl_seen_n;
		if (f_opendir(&dir, folder) == FR_OK) {
			while (f_readdir_quick(&dir, &fi) == FR_OK && fi.fname[0]) {
				if (fi.fattrib & AM_DIR) continue;
				if (is_lbl(fi.fname)) { lbl_note(&fi); continue; }
				if (!is_rom(fi.fname)) continue;
				u32 h = gamedb_hash(fi.fname);   /* one hash per file, then whole-number compares */
				for (int j = i; j < n; j++)
					if (pend[j].fhash == h && pend[j].state == 1 && pend[j].g < 0 && same(pend[j].path + fl + 1, fi.fname)) {
						pend[j].g = gamedb_add_file(pend[j].path, (u32)fi.fsize);
						code_from_entry(pend[j].g, &fi);
					}
			}
			f_closedir(&dir);
		}

		lbl_match(folder, mark);
		lbl_seen_n = mark;
		for (int j = i; j < n; j++) if (pend[j].state == 1) pend[j].state = 2;
	}
}

/* "J AXVE 01 3 0 /path": the parts */
static int hexd(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
static int hexv(const char *s) { int a = hexd(s[0]), b = hexd(s[1]); return a < 0 || b < 0 ? 0xFF : a * 16 + b; }
static const char *skip_num(const char *s) { while (*s >= '0' && *s <= '9') s++; return s; }
static int numv(const char *s) { int v = 0; if (*s < '0' || *s > '9') return 999; while (*s >= '0' && *s <= '9') v = v * 10 + *s++ - '0'; return v; }
static const char *j_key(const char *line) {   /* the path or file name, or 0 when the line isn't right */
	if (slen(line) < 15 || line[6] != ' ' || line[9] != ' ') return 0;
	const char *s = skip_num(line + 10);
	if (*s != ' ') return 0;
	s = skip_num(s + 1);
	if (*s != ' ' || !s[1]) return 0;
	return s + 1;
}

static void load_library(void) {
	int len = get_file(HOME "/library.txt", text, sizeof text);
	if (len <= 0) return;
	for (int i = 0; i < len; i++) if (text[i] == '\r' || text[i] == '\n') text[i] = 0;   /* lines -> strings */
	char *stop = text + len;
	int n = 0;
	saved_n = 0;
	for (char *line = text; line < stop; line += slen(line) + 1)   /* games whose codes are saved: not read again */
		if (line[0] == 'J' && line[1] == ' ' && (line[2] != '_' || !(line[7] == 'F' && line[8] == 'F')) && saved_n < GAME_COUNT) {
			/* (a code of ____ with a version: a ROM with no code in its header, already read) */
			const char *k = j_key(line);
			if (k && k[0] == '/') saved_codes[saved_n++] = gamedb_hash(k);
		}
	loading = 1;
	/* first the folders, then the games on their own in the order they were added, then what's known about them */
	for (int pass = 0; pass < 3; pass++) {
		for (char *line = text; line < stop; line += slen(line) + 1) {
			if (pass == 0 && line[0] == 'F' && line[1] == ' ' && line[2] == '/') lib_dir_add(line + 2);
			if (pass == 1 && line[0] == 'G' && line[1] == ' ' && line[2] == '/' && n < GAME_COUNT) {
				Pend *q = &pend[n++];
				q->path = line + 2; q->state = 0;
				q->g = gamedb_find_path(q->path);   /* already there from a folder */
				q->folder_len = folder_len(q->path);
				q->fhash = gamedb_hash(q->path + q->folder_len + 1);
				if (q->g >= 0 || q->folder_len >= 255) q->state = 2;
			}
			if (pass == 2 && line[0] == 'J' && line[1] == ' ') {
				const char *k = j_key(line);
				int g = k ? gamedb_find_key(k) : -1;
				if (g >= 0) {
					if (line[2] != '_' && !game_code_known(g)) { game_set_code(g, line + 2); game_set_ver(g, hexv(line + 7)); }
					else if (line[2] == '_' && !(line[7] == 'F' && line[8] == 'F') && !game_code_known(g)) {   /* no code in its header */
						game_set_code(g, "____"); game_set_ver(g, hexv(line + 7));
					}
					else if (line[2] != '_' && game_ver(g) == 0xFF && !memcmp(game_code(g), line + 2, 4)) game_set_ver(g, hexv(line + 7));   /* installed: the table has no version */
					int c = numv(line + 10), sv = numv(skip_num(line + 10) + 1);
					if (c <= SHELL_PICKABLE) game_set_shell_opt(g, c);
					if (sv < SO_COUNT) save_override[g] = sv;
				}
			}
			if (pass == 2 && line[0] == 'I' && line[1] == ' ' && slen(line) > 9 && line[6] == ' ') {   /* alpha 3 */
				int v = 0; char *k = line + 7;
				while (*k >= '0' && *k <= '9') v = v * 10 + *k++ - '0';
				if (*k == ' ') {
					int g = gamedb_find_key(k + 1);
					if (g >= 0) {
						/* (its code is read again, with the version this time) */
						if (v <= SHELL_PICKABLE && !game_shell_opt(g)) game_set_shell_opt(g, v);
					}
				}
			}
		}
		if (pass == 1) {

			find_games(n);

			for (int i = 0; i < n; i++) if (pend[i].g >= 0) { lib_add(pend[i].g); lib_own[pend[i].g] = 1; }
		}
	}
	loading = 0;
}

void store_load(void) {
	dir_n = 0;
	if (!sd_ok) return;
	load_settings();
	load_library();
}
