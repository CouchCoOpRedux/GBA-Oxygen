/*
 * Oxygen demo - Browser tab
 *
 * The SD card's files. Its main job is choosing what's in the Library:
 * A adds a ROM to the Library or removes it. A opens a folder, ".." or B goes
 * up a folder.
 *
 * Select opens the options for the highlighted item:
 *   Write to NOR clean, Add to / Remove from Library
 *   Cut, Copy, Paste
 *   Rename, New folder, Delete
 * Only what fits is offered. Paste checks the folder for the name first: if it
 * is taken, it asks for a new name on the keyboard. Moving something into the
 * folder it's already in does nothing, so Paste is greyed out there.
 *
 * The SD card's real folders, read at power-on's mount. Cut, Copy, Paste, Rename,
 * New folder and Delete change the card (fileops.c does the work, a step at a time
 * for copies and deletes, with a progress box). The clipboard is a path, so it
 * survives moving between folders. Pasting where the name is taken asks: a new name
 * (the keyboard, with "Name (2)" ready) or Replace (not offered when it would replace
 * the thing itself, something it's inside, or a file with a folder or the other way).
 * The root's OxygenUI and SAVER folders can't be cut, renamed or deleted from here.
 *
 * Text files (.txt .cht .ini .log .md .cfg .nfo .csv) open in the reader (text.c).
 * Without an SD card there's an empty "SD:" and nothing can change.
 *
 * Folders can join the Library too: A on a folder's Select item adds every
 * game in it (and in its folders) that has cart art; removing the folder takes
 * those games back out, except ones you added on their own.
 *
 * Firmware: .bin files get an orange "*". A (or Select > Install firmware)
 * asks twice, then shows the firmware screen. Demo: nothing is written.
 *
 * ROMs with label art in the demo are matched by file name; any other ROM gets
 * a blank label (blank.iwram.c) when it joins the Library or is written.
 */
#include <gba_base.h>
#include "ui4.h"
#include "fatfs/ff.h"
#include <gba_systemcalls.h>

enum { N_DIR, N_ROM, N_OTHER, N_FW, N_TEXT };
#define NAME_MAX 160
typedef struct {
	char *name;              /* in name_pool */
	u8 used, kind, pinned;   /* pinned: folders only; ROMs are pinned when their game is in the Library */
	s8 game;                 /* index into games[], -1 = no art in the demo */
	s16 parent;
	u16 kb;
} Node;

#define MAX_ITEMS 1000          /* per folder */
#define MAX_NODES (MAX_ITEMS + 64) /* the folder's items, and the folders above it */
#define GAME_UNKNOWN (-2)   /* a ROM not looked up in the game list yet (ngame) */
static Node nodes[MAX_NODES] EWRAM_BSS;
/* names are kept at their real length, so 1000 fit in the GBA's 256 KB with everything else */
#ifndef NAME_POOL_KB
#define NAME_POOL_KB 40
#endif
static char name_pool[NAME_POOL_KB * 1024] EWRAM_BSS;
static int pool_used, free_hint;

static char *pool_name(const char *name) {
	int n = 0;
	while (name[n] && n < NAME_MAX) n++;
	if (pool_used + n + 1 > (int)sizeof name_pool) return 0;
	char *p = name_pool + pool_used;
	for (int k = 0; k < n; k++) p[k] = name[k];
	p[n] = 0;
	pool_used += n + 1;
	return p;
}

/* after a folder change: keep only the names still in use, packed at the start */
static void pool_compact(void) {
	static char keep[16 * (NAME_MAX + 1)] EWRAM_BSS;
	int k = 0, idx[16], m = 0;
	for (int i = 0; i < MAX_NODES && m < 16; i++)
		if (nodes[i].used) {
			int L = 0; while (nodes[i].name[L]) L++;
			for (int c = 0; c <= L; c++) keep[k + c] = nodes[i].name[c];
			nodes[i].name = keep + k; k += L + 1; idx[m++] = i;
		}
	pool_used = 0;
	for (int j = 0; j < m; j++) nodes[idx[j]].name = pool_name(nodes[idx[j]].name);
}
static int sd_mode;          /* 1 = the SD card mounted at power-on */
static int list_full;        /* a folder had more entries than the list keeps */
static int cwd = 0;
static int inited;

static int add_node(int parent, const char *name, int kind, int game, int kb) {
	for (int t = 0; t < MAX_NODES; t++) {
		int i = (free_hint + t) % MAX_NODES;
		if (!nodes[i].used) {
			Node *n = &nodes[i];
			n->name = pool_name(name);
			if (!n->name) return -1;
			n->used = 1; n->kind = kind; n->parent = parent; n->game = game; n->kb = kb; n->pinned = 0;
			free_hint = i + 1;
			return i;
		}
	}
	return -1;
}


/* ---------------------------------------------------------------- the real SD card */
static int ends_with(const char *s, const char *e) {
	int ls = 0, le = 0;
	while (s[ls]) ls++;
	while (e[le]) le++;
	if (le > ls) return 0;
	for (int i = 0; i < le; i++) {
		int a = s[ls - le + i], b = e[i];
		if (a >= 'A' && a <= 'Z') a += 32;
		if (a != b) return 0;
	}
	return 1;
}

static int is_text(const char *name) {
	static const char *const ext[] = { ".txt", ".cht", ".ini", ".log", ".md", ".cfg", ".nfo", ".csv" };
	for (unsigned i = 0; i < sizeof ext / sizeof ext[0]; i++) if (ends_with(name, ext[i])) return 1;
	return 0;
}

static void node_path(int n, char *out) {
	int chain[16], k = 0;
	for (int d = n; d > 0 && k < 16; d = nodes[d].parent) chain[k++] = d;
	char *p = out;
	if (!k) p = ui_cat(p, "/");
	while (k--) { p = ui_cat(p, "/"); p = ui_cat(p, nodes[chain[k]].name); }
}

/* A ROM's game in the game list, looked up the first time it's needed (a folder of
   hundreds of ROMs is listed without looking each one up). */
static int ngame(int n) {
	if (nodes[n].game == GAME_UNKNOWN) {
		static char gp[PATH_MAX_LEN + NAME_MAX + 4] EWRAM_BSS;
		node_path(n, gp);
		nodes[n].game = gamedb_find_path(gp);
	}
	return nodes[n].game;
}

/* Keep only the folders from the root down to n, then read n's entries. */
#ifdef READDIR_TEST   /* emulator: f_readdir_quick against f_readdir, field by field */
static void readdir_test(const char *p) {
	static DIR a, b; static FILINFO x, y;
	int n = 0, bad = 0;
	if (f_opendir(&a, p) != FR_OK || f_opendir(&b, p) != FR_OK) return;
	for (;;) {
		FRESULT ra = f_readdir(&a, &x), rb = f_readdir_quick(&b, &y);
		int same = ra == rb && x.fattrib == y.fattrib && x.fsize == y.fsize && x.fclust == y.fclust && x.fdate == y.fdate && x.ftime == y.ftime;
		for (int i = 0; same; i++) { if (x.fname[i] != y.fname[i]) same = 0; if (!x.fname[i]) break; }
		if (!same) { bad++; diag("  readdir differs: slow, quick", x.fname, 0, 0); diag("  ", y.fname, ra, rb); }
		if (!x.fname[0] || !y.fname[0] || ra || rb) break;
		n++;
	}
	diag("readdir test: entries, differences", p, n, bad);
	f_closedir(&a); f_closedir(&b);
}
#endif

static void sd_load(int n) {
	for (int i = 1; i < MAX_NODES; i++) {
		if (!nodes[i].used) continue;
		int keep = 0;
		for (int d = n; d > 0; d = nodes[d].parent) if (d == i) keep = 1;
		if (!keep) nodes[i].used = 0;
	}
	pool_compact();
	free_hint = 0;
	int items = 0;
	static char p[PATH_MAX_LEN + NAME_MAX + 4] EWRAM_BSS;
	static char q[PATH_MAX_LEN + NAME_MAX + 4] EWRAM_BSS;
	node_path(n, p);
#ifdef READDIR_TEST
	readdir_test(p);
#endif
	list_full = 0;
	DIR dir;
	FILINFO fno;
	if (f_opendir(&dir, p) != FR_OK) return;
	while (f_readdir_quick(&dir, &fno) == FR_OK && fno.fname[0]) {
		if (fno.fattrib & (AM_HID | AM_SYS)) continue;
		if (fno.fname[0] == '.') continue;
		int dirent = (fno.fattrib & AM_DIR) != 0;
		int rom = !dirent && ends_with(fno.fname, ".gba");
		int fw = !dirent && ends_with(fno.fname, ".bin");
		int txt = !dirent && is_text(fno.fname);
		u32 kb = (u32)((fno.fsize + 1023) / 1024);
		{ int L = 0; while (fno.fname[L]) L++; if (L > NAME_MAX) continue; }   /* too long to keep a path to */
		int c = items >= MAX_ITEMS ? -1 :
		        add_node(n, fno.fname, dirent ? N_DIR : rom ? N_ROM : fw ? N_FW : txt ? N_TEXT : N_OTHER, rom ? GAME_UNKNOWN : -1,
		                 kb > 65535 ? 65535 : kb);
		if (c < 0) { list_full = 1; break; }
		items++;
		if (dirent) {   /* its path, for whether it's a Library folder */
			char *e = ui_cat(q, p);
			if (e[-1] != '/') e = ui_cat(e, "/");
			ui_cat(e, fno.fname);
			nodes[c].pinned = lib_dir_has(q);
		}
	}
	f_closedir(&dir);

}

static void sd_try_mount(void) {
	sd_mode = sd_ok;   /* mounted at power-on (air.c) */
	if (!sd_mode) return;
	add_node(-1, "SD:", N_DIR, -1, 0);
	cwd = 0;
	sd_load(0);
	for (int i = 1; i < MAX_NODES; i++)   /* start in the GBA folder when there is one */
		if (nodes[i].used && nodes[i].parent == 0 && nodes[i].kind == N_DIR && ends_with(nodes[i].name, "gba") && nodes[i].name[3] == 0) {
			cwd = i; sd_load(i); break;
		}
	inited = 1;
}

/* ---------------------------------------------------------------- the listing */
#define UP_ROW -2
static s16 list[MAX_NODES + 1] EWRAM_BSS;
static int list_n, sel, top;

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int name_cmp(const char *a, const char *b) {
	while (*a && lower(*a) == lower(*b)) { a++; b++; }
	return lower(*a) - lower(*b);
}
static int same_name(const char *a, const char *b) { return name_cmp(a, b) == 0; }

static void build_list(void) {
	list_n = 0;
	if (nodes[cwd].parent >= 0) list[list_n++] = UP_ROW;
	int start = list_n;
	for (int i = 0; i < MAX_NODES; i++)
		if (nodes[i].used && nodes[i].parent == cwd) list[list_n++] = i;
	/* folders first, then files, each A to Z (shell sort: folders can hold hundreds of ROMs) */
	int n = list_n - start;
	for (int gap = n / 2; gap > 0; gap /= 2)
		for (int i = start + gap; i < list_n; i++) {
			s16 t = list[i];
			int j = i;
			for (; j >= start + gap; j -= gap) {
				Node *a = &nodes[list[j - gap]], *b = &nodes[t];
				int after = (a->kind != N_DIR && b->kind == N_DIR) ||
				            ((a->kind == N_DIR) == (b->kind == N_DIR) && name_cmp(a->name, b->name) > 0);
				if (!after) break;
				list[j] = list[j - gap];
			}
			list[j] = t;
		}
	if (sel >= list_n) sel = list_n - 1;
	if (sel < 0) sel = 0;
}

static int is_pinned(int n) {
	if (n < 0) return 0;
	if (nodes[n].kind == N_ROM) return ngame(n) >= 0 && lib_has(nodes[n].game);
	return nodes[n].pinned;
}

static int lib_total(void) { return lib_n; }

static void path(char *out) {
	int chain[16], k = 0;
	for (int n = cwd; n >= 0 && k < 16; n = nodes[n].parent) chain[k++] = n;
	char *p = out;
	while (k--) {
		if (p - out > 120) { ui_cat(p, "..."); return; }   /* long enough for the title bar */
		p = ui_cat(p, nodes[chain[k]].name); if (k || chain[0] == 0) p = ui_cat(p, "/");
	}
}

/* ---------------------------------------------------------------- state */
enum { V_LIST, V_MENU, V_DELETE, V_CONFLICT, V_BUSY };
static int view, menu_sel, hold, hold_timer, dirty = 1;
#define PN (PATH_MAX_LEN + NAME_MAX + 8)
static char clip_path[PN] EWRAM_BSS;   /* what was cut or copied, on the SD card; "" = nothing */
static int clip_cut, clip_dir;
static char toast[40];
static int toast_timer;
static int marquee, marquee_timer, marquee_phase;
enum { KB_NONE, KB_RENAME, KB_NEWDIR, KB_PASTE };
static int kb_purpose, kb_node;
static int conflict_sel;
enum { JOB_PASTE, JOB_DELETE };
static int job_kind, job_cut, job_sel;
static char job_name[NAME_MAX + 24] EWRAM_BSS;
static char here[PN] EWRAM_BSS, tmp2[PN] EWRAM_BSS;

static void say(const char *m) { ui_cat(toast, m); toast_timer = 110; dirty = 1; }
static void reset_marquee(void) { marquee = 0; marquee_timer = 0; marquee_phase = 0; }

static int cur(void) { return list_n ? list[sel] : UP_ROW; }

static int clip_on(void) { return clip_path[0] != 0; }
static const char *clip_name(void) {
	const char *b = clip_path;
	for (const char *p = clip_path; *p; p++) if (*p == '/') b = p + 1;
	return b;
}

/* a is d, or inside it (names compared without case, as the card does) */
static int path_inside(const char *a, const char *d) {
	int n = 0;
	while (d[n]) { if (lower(a[n]) != lower(d[n])) return 0; n++; }
	return a[n] == 0 || a[n] == '/' || (n == 1 && d[0] == '/');
}
static int path_join(char *out, const char *dir, const char *name) {
	int a = 0, b = 0;
	while (dir[a]) a++;
	while (name[b]) b++;
	if (a + b + 2 >= PN) return 0;
	char *p = ui_cat(out, dir);
	if (p[-1] != '/') p = ui_cat(p, "/");
	ui_cat(p, name);
	return 1;
}
static void parent_of(const char *p, char *out) {
	int cut = 0;
	for (int i = 0; p[i]; i++) if (p[i] == '/') cut = i;
	for (int i = 0; i < cut; i++) out[i] = p[i];
	out[cut ? cut : 1] = 0;
	if (!cut) out[0] = '/';
}

/* the root's OxygenUI and SAVER folders stay where they are */
static int kept(int n) {
	return n >= 0 && nodes[n].parent == 0 && nodes[n].kind == N_DIR &&
	       (same_name(nodes[n].name, HOME + 1) || same_name(nodes[n].name, "SAVER"));
}

/* ---------------------------------------------------------------- menu */
enum { M_READ, M_WRITE, M_LIB, M_CUT, M_COPY, M_PASTE, M_RENAME, M_NEWDIR, M_DELETE, M_SEP };
static u8 menu[12];
static int menu_n;

static int paste_off(void) {
	if (!sd_mode || !clip_on()) return 1;
	node_path(cwd, here);
	parent_of(clip_path, tmp2);
	if (clip_cut && same_name(tmp2, here)) return 1;                 /* already here */
	if (clip_dir && path_inside(here, clip_path)) return 1;          /* into itself */
	return 0;
}

static void build_menu(void) {
	int n = cur(), rom = n >= 0 && nodes[n].kind == N_ROM, dir = n >= 0 && nodes[n].kind == N_DIR;
	menu_n = 0;
	if (n >= 0 && nodes[n].kind == N_TEXT) menu[menu_n++] = M_READ;
	if (rom) menu[menu_n++] = M_WRITE;
	if (rom || dir) menu[menu_n++] = M_LIB;
	if (menu_n) menu[menu_n++] = M_SEP;
	if (n >= 0) { menu[menu_n++] = M_CUT; menu[menu_n++] = M_COPY; }
	menu[menu_n++] = M_PASTE;
	menu[menu_n++] = M_SEP;
	if (n >= 0) menu[menu_n++] = M_RENAME;
	menu[menu_n++] = M_NEWDIR;
	if (n >= 0) menu[menu_n++] = M_DELETE;
}

static int menu_off(int i) {
	int m = menu[i];
	if (m == M_SEP) return 1;
	if (m >= M_CUT && !sd_mode) return 1;
	if ((m == M_CUT || m == M_RENAME || m == M_DELETE) && kept(cur())) return 1;
	return m == M_PASTE && paste_off();
}

static void menu_first(void) {
	menu_sel = 0;
	while (menu_sel < menu_n && menu_off(menu_sel)) menu_sel++;
}

static const char *menu_label(int item) {
	int n = cur();
	switch (item) {
	case M_READ: return "Read";
	case M_WRITE: return "Write to NOR clean";
	case M_LIB: return is_pinned(n) ? "Remove from Library" : "Add to Library";
	case M_CUT: return "Cut";
	case M_COPY: return "Copy";
	case M_PASTE: return "Paste";
	case M_RENAME: return "Rename";
	case M_NEWDIR: return "New folder";
	case M_DELETE: return "Delete";
	}
	return "";
}

/* ---------------------------------------------------------------- drawing */
#define LIST_Y 30
#define ROW_P  11
#define NAME_X 14
#define NAME_X1 182

static int rows_visible(void) { return clip_on() ? 9 : 10; }

static void size_text(char *b, int kb) {
	if (kb >= 1024) ui_cat(ui_int(b, kb / 1024), "M");
	else ui_cat(ui_int(b, kb), "K");
}

static void mb_text(char *b, u32 bytes) {
	if (bytes < 1024 * 1024) { ui_cat(ui_int(b, (int)(bytes >> 10)), " KB"); return; }
	char *p = ui_int(b, (int)(bytes >> 20));
	*p++ = '.';
	ui_cat(ui_int(p, (int)((bytes & 0xFFFFF) * 10 >> 20)), " MB");
}

static void row_name(int n, char *b) {
	if (n == UP_ROW) { ui_cat(b, ".."); return; }
	char *p = ui_cat(b, nodes[n].name);
	if (nodes[n].kind == N_DIR) ui_cat(p, "/");
}

static void draw_list(void) {
	char buf[NAME_MAX + 8];
	/* folder icon + path, and how much is in the Library */
	fill(4, 19, 7, 19, C_ACC); fill(8, 20, 12, 20, C_ACC); fill(4, 19, 4, 24, C_ACC);
	fill(12, 20, 12, 24, C_ACC); fill(4, 24, 12, 24, C_ACC);
	path(buf);
	t_fit(16, 17, buf, C_MUTED, 0, 150);
	ui_cat(ui_int(buf, lib_total()), " in Library");
	t_right(235, 17, buf, C_MUTED, 0);
	fill(4, 27, 235, 27, C_LINE);

	int rows = rows_visible();
	for (int i = top; i < list_n && i < top + rows; i++) {
		int n = list[i], y = LIST_Y + (i - top) * ROW_P, on = i == sel;
		int kind = n == UP_ROW ? -1 : nodes[n].kind;
		if (on) rbox(4, y, 233, y + 9, 2, C_ACC);
		const char *icon = kind < 0 ? "<" : kind == N_DIR ? "#" : kind == N_ROM ? ">" : kind == N_FW ? "*" : kind == N_TEXT ? "=" : "-";
		t_text(7, y, icon, on ? C_NAVY : kind == N_DIR || kind < 0 ? C_ACC : kind == N_FW ? C_ORANGE : C_TEAL, 0);
		row_name(n, buf);
		int ink = on ? C_NAVY : kind == N_OTHER ? C_MUTED : C_INK;
		if (on && text_w(buf, 0) > NAME_X1 - NAME_X + 1)
			text_clip(NAME_X - marquee, y, buf, ink, 0, NAME_X, NAME_X1);
		else t_fit(NAME_X, y, buf, ink, 0, NAME_X1 - NAME_X + 1);
		if (n >= 0 && kind != N_DIR) { size_text(buf, nodes[n].kb); t_right(205, y, buf, on ? C_NAVY : C_MUTED, 0); }
		if (is_pinned(n)) {
			rbox(210, y + 1, 229, y + 8, 2, on ? C_NAVY : C_TEAL);
			t_text(210 + (20 - text_w("LIB", 1)) / 2, y, "LIB", on ? C_ACC : C_NAVY, 1);
		}
	}
	ui4_scrollbar(236, LIST_Y, rows * ROW_P - 1, list_n, rows, top);
	if (rows == 9) {   /* what is waiting to be pasted */
		for (int x = 4; x < 236; x += 2) fill(x, 135, x, 135, C_LINE);
		int x = t_text(4, 137, clip_cut ? "Cut" : "Copy", C_ACC, 0) + 4;
		const char *hint = paste_off() ? "Open a folder to paste" : "Paste: Sel";
		int hw = text_w(hint, 0);
		ui_cat(ui_cat(buf, clip_name()), clip_dir ? "/" : "");
		t_fit(x, 137, buf, C_INK, 0, 236 - hw - 6 - x);
		t_right(235, 137, hint, C_MUTED, 0);
	}
}

static void draw_bar(void) {
	if (toast_timer > 0) { ui4_toast(toast); return; }
	int n = cur();
	const char *a = 0;
	if (n == UP_ROW) a = "Up";
	else if (nodes[n].kind == N_DIR) a = "Open";
	else if (nodes[n].kind == N_ROM) a = is_pinned(n) ? "Remove" : "Add";
	else if (nodes[n].kind == N_TEXT) a = "Read";
	ui4_buttons(nodes[cwd].parent >= 0 ? "Up" : 0, "Options", a);
}

static void draw_menu(void) {
	int h = 3 + 12;
	for (int i = 0; i < menu_n; i++) h += menu[i] == M_SEP ? 3 : 12;
	h += 3;
	int x0 = 56, x1 = 183, y0 = 16 + (130 - h) / 2, y1 = y0 + h - 1;
	ring_box(x0, y0, x1, y1, C_ACC);
	ui4_window(x0, y0, x1, y1);
	char buf[NAME_MAX + 8];
	row_name(cur(), buf);
	t_fit(x0 + 5, y0 + 3, buf, C_MUTED, 0, x1 - x0 - 9);
	int y = y0 + 15;
	for (int i = 0; i < menu_n; i++) {
		if (menu[i] == M_SEP) { fill(x0 + 6, y + 1, x1 - 6, y + 1, C_LINE); y += 3; continue; }
		int off = menu_off(i), danger = menu[i] == M_DELETE;
		int ink = off ? C_LINE : danger ? C_CORAL : C_INK;
		if (i == menu_sel) { rbox(x0 + 4, y, x1 - 4, y + 10, 2, danger ? C_CORAL : C_ACC); ink = C_NAVY; }
		t_text(x0 + 8, y + 1, menu_label(menu[i]), ink, 0);
		y += 12;
	}
}

/* why Replace isn't offered for the paste, or 0 */
static const char *replace_why(void) {
	node_path(cwd, here);
	if (!path_join(tmp2, here, clip_name())) return "Can't replace: name too long";
	if (same_name(tmp2, clip_path)) return "Can't replace it with itself";
	if (path_inside(clip_path, tmp2)) return "Can't replace: it's inside it";
	for (int i = 0; i < MAX_NODES; i++)
		if (nodes[i].used && nodes[i].parent == cwd && same_name(nodes[i].name, clip_name())) {
			int dir = nodes[i].kind == N_DIR;
			if (dir && !clip_dir) return "A file can't replace a folder";
			if (!dir && clip_dir) return "A folder can't replace a file";
		}
	return 0;
}

static void draw_conflict(void) {
	int x0 = 24, y0 = 36, x1 = 215, y1 = 121;
	ring_box(x0, y0, x1, y1, C_ACC);
	ui4_window(x0, y0, x1, y1);
	char buf[NAME_MAX + 8];
	t_text(x0 + 6, y0 + 5, "Name already used", C_ACC, 1);
	ui_cat(ui_cat(buf, clip_name()), clip_dir ? "/" : "");
	t_fit(x0 + 6, y0 + 17, buf, C_INK, 0, x1 - x0 - 12);
	t_text(x0 + 6, y0 + 27, "is already in this folder.", C_MUTED, 0);
	const char *why = replace_why();
	for (int k = 0; k < 2; k++) {
		int y = y0 + 41 + k * 12, on = conflict_sel == k;
		const char *label = k == 0 ? (clip_cut ? "Move it with a new name" : "Give the copy a new name")
		                           : why ? why : "Replace the one here";
		int ink = k == 1 && why ? C_LINE : k == 1 ? C_CORAL : C_INK;
		if (on) { rbox(x0 + 4, y, x1 - 4, y + 10, 2, k ? C_CORAL : C_ACC); ink = C_NAVY; }
		t_text(x0 + 8, y + 1, label, ink, 0);
	}
	ui4_button(x0 + 6, y1 - 14, "B", "Cancel");
	ui4_button(x1 - 5 - ui4_button_w("A", "Choose"), y1 - 14, "A", "Choose");
}

static void draw_delete(void) {
	int x0 = 24, y0 = 42, x1 = 215, y1 = 115;
	ring_box(x0, y0, x1, y1, C_CORAL);
	ui4_window(x0, y0, x1, y1);
	char buf[NAME_MAX + 8];
	int n = cur();
	t_text(x0 + 6, y0 + 5, "Delete from SD card?", C_CORAL, 1);
	row_name(n, buf);
	t_fit(x0 + 6, y0 + 17, buf, C_INK, 0, x1 - x0 - 12);
	t_text(x0 + 6, y0 + 29, nodes[n].kind == N_DIR ? "The folder and everything" : "This can't be undone.", C_MUTED, 0);
	if (nodes[n].kind == N_DIR) t_text(x0 + 6, y0 + 39, "in it. Can't be undone.", C_MUTED, 0);
	ui4_button(x0 + 6, y1 - 14, "B", "Cancel");
	ui4_button(x1 - 5 - ui4_button_w("A", "Delete"), y1 - 14, "A", "Delete");
}

static void draw_busy(void) {
	int x0 = 24, y0 = 46, x1 = 215, y1 = 113;
	ring_box(x0, y0, x1, y1, job_kind == JOB_DELETE ? C_CORAL : C_ACC);
	ui4_window(x0, y0, x1, y1);
	char buf[48];
	const char *what = job_kind == JOB_DELETE ? "Deleting" : fop_phase_counting() ? "Counting files" :
	                   job_cut ? "Moving" : fop_phase_copying() ? "Copying" : "Finishing";
	t_text(x0 + 6, y0 + 5, what, job_kind == JOB_DELETE ? C_CORAL : C_ACC, 1);
	t_fit(x0 + 6, y0 + 17, job_name, C_INK, 0, x1 - x0 - 12);
	if (job_kind == JOB_PASTE && !job_cut) {
		int bx0 = x0 + 6, bx1 = x1 - 6, by0 = y0 + 30, by1 = y0 + 38;
		rbox(bx0, by0, bx1, by1, 3, C_INK);
		rbox(bx0 + 1, by0 + 1, bx1 - 1, by1 - 1, 2, C_BAR);
		u32 tot = fop_total ? fop_total : 1, dn = fop_done > tot ? tot : fop_done;
		int w = (int)((u32)(bx1 - bx0 - 1) * (dn >> 8) / ((tot >> 8) + 1));
		if (w > 0) rbox(bx0 + 1, by0 + 1, bx0 + w, by1 - 1, 2, C_TEAL);
		char *p = buf;
		mb_text(p, fop_done); while (*p) p++;
		p = ui_cat(p, " of ");
		mb_text(p, fop_total);
		t_text(bx0, y0 + 41, buf, C_MUTED, 0);
		ui4_button(x0 + 6, y1 - 14, "B", "Stop");
	} else if (job_kind == JOB_DELETE) {
		ui_cat(ui_int(buf, fop_files), fop_files == 1 ? " file" : " files");
		t_text(x0 + 6, y0 + 31, buf, C_MUTED, 0);
	}
}

static void draw(void) {
	ui4_begin(browser_bg);
	ui4_clock();
	draw_list();
	draw_bar();
	int dim = view != V_LIST;
	if (dim) {
		ink_ofs = 0x80;
		if (view == V_MENU) draw_menu();
		else if (view == V_CONFLICT) draw_conflict();
		else if (view == V_DELETE) draw_delete();
		else draw_busy();
	}
	ui4_present(dim);
	dirty = 0;
}

/* ---------------------------------------------------------------- actions */

static void busy(const char *msg) {   /* a frame to look at while the card is read */
	ui4_begin(browser_bg);
	ui4_clock();
	t_center(70, msg, C_MUTED, 0);
	ui4_present(0);
	VBlankIntrWait(); ui4_vblank();
}

static char tmp_path[PATH_MAX_LEN + NAME_MAX + 4] EWRAM_BSS;

/* the ROM's game, made the first time it's needed */
static int node_game(int n) {
	if (nodes[n].kind != N_ROM) return -1;
	if (ngame(n) < 0) {
		node_path(n, tmp_path);
		nodes[n].game = gamedb_add_file(tmp_path, (u32)nodes[n].kb * 1024);
	}
	return nodes[n].game;
}
#define NO_ROOM "The Library is full (128 games)"

static void toggle_folder(int dir) {
	char m[40];
	node_path(dir, tmp_path);
	busy("Reading folders...");
	if (!lib_dir_has(tmp_path)) {
		int added = lib_dir_add(tmp_path);
		if (added < 0) { say("Too many folders in the Library"); return; }
		nodes[dir].pinned = 1;
		ui_cat(ui_int(m, added), added == 1 ? " game added" : " games added");
	} else {
		int n = lib_dir_remove(tmp_path);
		nodes[dir].pinned = 0;
		ui_cat(ui_cat(ui_int(m, n), n == 1 ? " game" : " games"), " left the Library");
	}
	store_save_library();
	for (int i = 0; i < MAX_NODES; i++)   /* ROMs that just joined: link them to their games */
		if (nodes[i].used && nodes[i].kind == N_ROM && nodes[i].game < 0) { node_path(i, tmp_path); nodes[i].game = gamedb_find_path(tmp_path); }
	say(m);
}

static void toggle_library(int n) {
	if (nodes[n].kind == N_DIR) { toggle_folder(n); return; }
	int g = node_game(n);
	if (g < 0) { say(NO_ROOM); return; }
	if (lib_has(g)) { lib_remove(g); say("Removed from Library"); }
	else { lib_add(g); lib_own[g] = 1; say("Added to Library"); }
	store_save_library();
}

static void open_dir(int n) {
	if (sd_mode) {
		busy("Reading folder...");
		sd_load(n);
		if (list_full) { say("Showing the first 1000 items"); }
	}
	cwd = n; sel = 0; top = 0;
	build_list();
	reset_marquee();
	dirty = 1;
}

static void go_up(void) {
	int from = cwd;
	if (nodes[cwd].parent < 0) return;
	open_dir(nodes[cwd].parent);
	for (int i = 0; i < list_n; i++) if (list[i] == from) sel = i;
	if (sel >= top + rows_visible()) top = sel - rows_visible() + 1;
}

static void open_text(int n) {
	node_path(n, tmp_path);
	text_open(tmp_path, nodes[n].name);
}

/* the folder changed on the card: read it again, and highlight name (or keep the row) */
static void after_change(const char *name) {
	if (sd_mode) sd_load(cwd);
	build_list();
	if (name) for (int i = 0; i < list_n; i++) if (list[i] >= 0 && same_name(nodes[list[i]].name, name)) sel = i;
	if (sel >= list_n) sel = list_n - 1;
	if (sel < 0) sel = 0;
	if (sel < top) top = sel;
	if (sel >= top + rows_visible()) top = sel - rows_visible() + 1;
	if (top > 0 && top + rows_visible() > list_n) top = list_n > rows_visible() ? list_n - rows_visible() : 0;
	reset_marquee();
	dirty = 1;
}

static void start_job(int kind, const char *err) {
	if (err) { say(err); view = V_LIST; after_change(0); return; }
	job_kind = kind; job_cut = clip_cut; job_sel = sel;
	view = V_BUSY; toast_timer = 0; dirty = 1;
}

static void job_finished(void) {
	view = V_LIST;
	if (job_kind == JOB_PASTE) {
		if (!fop_error) { clip_path[0] = 0; say(job_cut ? "Moved here" : "Copied here"); }
		else say(fop_error);
		after_change(fop_error ? 0 : job_name);
	} else {
		say(fop_error ? fop_error : "Deleted");
		sel = job_sel;
		after_change(0);
	}
}

static void paste(const char *name, int replace) {
	node_path(cwd, here);
	ui_cat(job_name, name);
	const char *err = clip_cut ? fop_move_begin(clip_path, here, name, replace)
	                           : fop_copy_begin(clip_path, here, name, replace);
	start_job(JOB_PASTE, err);
}

int browser_name_free(const char *name) {
	for (int i = 0; i < MAX_NODES; i++)
		if (nodes[i].used && nodes[i].parent == cwd && same_name(nodes[i].name, name) &&
		    !(kb_purpose == KB_RENAME && i == kb_node)) return 0;
	return 1;
}

/* split "Cars (U).gba" into "Cars (U)" and ".gba" for the keyboard (folders: no extension) */
static void split_name(const char *nm, int dir, char *base, char *ext) {
	int len = 0, dot = -1;
	while (nm[len]) { if (nm[len] == '.') dot = len; len++; }
	if (dir || dot <= 0 || len - dot > 15) dot = len;
	for (int i = 0; i < dot; i++) base[i] = nm[i];
	base[dot] = 0;
	ui_cat(ext, nm + dot);
}

static char kb_ext[16];

/* OK on the keyboard; the keyboard has checked the name is free */
void browser_keyboard_done(const char *base) {
	char full[NAME_MAX + 24];
	char *e = ui_cat(ui_cat(full, base), kb_ext);
	while (e > full && (e[-1] == '.' || e[-1] == ' ')) *--e = 0;   /* the card drops these */
	int purpose = kb_purpose;
	kb_purpose = KB_NONE;
	view = V_LIST;
	if (!full[0]) { say("Type a name first"); return; }
	if (purpose == KB_PASTE) { paste(full, 0); return; }
	node_path(cwd, here);
	if (!path_join(tmp2, here, full)) { say("The name is too long"); return; }
	const char *err = 0;
	if (purpose == KB_RENAME) {
		node_path(kb_node, tmp_path);
		int same = 1;
		for (int i = 0; same && (tmp_path[i] || tmp2[i]); i++) if (tmp_path[i] != tmp2[i]) same = 0;
		if (!same) err = fop_rename(tmp_path, tmp2);
		if (!err && clip_on() && path_inside(clip_path, tmp_path)) clip_path[0] = 0;
		say(err ? err : "Renamed");
	} else if (purpose == KB_NEWDIR) {
		err = fop_mkdir(tmp2);
		say(err ? err : "Folder created");
	}
	after_change(err ? 0 : full);
}

static void open_keyboard(int purpose, const char *title, int n) {
	char base[NAME_MAX + 24];
	kb_purpose = purpose; kb_node = n;
	kb_ext[0] = 0; base[0] = 0;
	if (purpose == KB_RENAME) split_name(nodes[n].name, nodes[n].kind == N_DIR, base, kb_ext);
	if (purpose == KB_PASTE) {   /* suggest the first free "Name (2)" */
		char b0[NAME_MAX + 24], t[NAME_MAX + 32];
		split_name(clip_name(), clip_dir, b0, kb_ext);
		ui_cat(base, b0);
		for (int k = 2; k < 100; k++) {
			char *p = ui_cat(ui_cat(base, b0), " (");
			ui_cat(ui_int(p, k), ")");
			ui_cat(ui_cat(t, base), kb_ext);
			if (browser_name_free(t)) break;
		}
	}
	view = V_LIST;
	keyboard_open(title, base, kb_ext);
}

static void menu_do(int item) {
	int n = cur();
	view = V_LIST;
	switch (item) {
	case M_READ: open_text(n); return;
	case M_WRITE:
		if (node_game(n) < 0) { say(NO_ROOM); break; }
		if (write_start(ngame(n), 0, TAB_BROWSER) < 0) say(inst_short_why(write_why));
		break;
	case M_LIB: toggle_library(n); break;
	case M_CUT: case M_COPY:
		node_path(n, clip_path);
		clip_cut = item == M_CUT; clip_dir = nodes[n].kind == N_DIR;
		if (sel >= top + rows_visible()) top = sel - rows_visible() + 1;
		say(clip_cut ? "Cut: open a folder, then Paste" : "Copied: open a folder, then Paste");
		break;
	case M_PASTE:
		if (!browser_name_free(clip_name())) { view = V_CONFLICT; conflict_sel = 0; }
		else paste(clip_name(), 0);
		break;
	case M_RENAME: open_keyboard(KB_RENAME, "Rename", n); break;
	case M_NEWDIR: open_keyboard(KB_NEWDIR, "New folder", -1); break;
	case M_DELETE: view = V_DELETE; break;
	}
	dirty = 1;
}

/* ---------------------------------------------------------------- entry points */
void browser_enter(void) {
	ui4_enter();
	if (!inited) {
		ui4_begin(browser_bg);   /* mounting can take a moment when nothing answers */
		ui4_clock();
		t_center(70, "Looking for the SD card...", C_MUTED, 0);
		ui4_present(0);
		VBlankIntrWait(); ui4_vblank();
		VBlankIntrWait();
		sd_try_mount();
		if (!sd_mode) {
			add_node(-1, "SD:", N_DIR, -1, 0);
			inited = 1;
			char m[40];
			ui_cat(ui_int(ui_cat(m, "No SD card (code "), sd_code), ")");
			say(m);
			toast_timer = 600;
		}
	}
	build_list();
	if (view != V_BUSY) view = V_LIST;
	dirty = 1;
	draw();
}

void browser_vblank(void) { ui4_vblank(); }

/* Rows to move while a direction is held: one, a pause, then repeats that get closer
   together and then move several rows at once, the longer it's held. The Scroll speed
   setting stretches or shrinks the whole curve, like the Library's. */
static int list_steps(u16 keys, u16 pressed, u16 key) {
	static const u8 first_wait[3] = { 12, 16, 22 };
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if (!(keys & key) || hold != key) return 0;
	int t = ++hold_timer - first_wait[cfg.speed];
	if (t < 0) return 0;
	int scale = cfg.speed + 2;                         /* 2 fast, 3 normal, 4 slow */
	if (t < 20 * scale / 3) return t % 5 == 0;         /* every 5 frames */
	if (t < 50 * scale / 3) return t % 2 == 0;         /* every 2 */
	if (t < 100 * scale / 3) return 1;                 /* every frame */
	return 3;                                          /* 3 rows a frame */
}

static int repeat(u16 keys, u16 pressed, u16 key) {
	if (pressed & key) { hold = key; hold_timer = 0; return 1; }
	if ((keys & key) && hold == key && ++hold_timer >= 18 && (hold_timer - 18) % 5 == 0) return 1;
	return 0;
}

static void step_marquee(void) {
	if (view != V_LIST || !list_n) return;
	char buf[NAME_MAX + 8];
	row_name(cur(), buf);
	int over = text_w(buf, 0) - (NAME_X1 - NAME_X + 1);
	if (over <= 0) return;
	marquee_timer++;
	switch (marquee_phase) {
	case 0: if (marquee_timer > 90) { marquee_phase = 1; marquee_timer = 0; } break;
	case 1: if (marquee_timer >= 4) { marquee_timer = 0; if (++marquee >= over) marquee_phase = 2; dirty = 1; } break;
	case 2: if (marquee_timer > 90) { marquee_phase = 3; marquee_timer = 0; } break;
	case 3: if (marquee_timer >= 4) { marquee_timer = 0; if (--marquee <= 0) marquee_phase = 0; dirty = 1; } break;
	}
}

void browser_update(u16 keys, u16 pressed) {
	static u32 drawn_serial;
	if (toast_timer > 0 && --toast_timer == 0) dirty = 1;
	if (drawn_serial != clock_serial) { drawn_serial = clock_serial; dirty = 1; }

	switch (view) {
	case V_LIST: {
		int old = sel;
		sel -= list_steps(keys, pressed, K_UP);
		sel += list_steps(keys, pressed, K_DOWN);
		if (pressed & K_LEFT) sel -= rows_visible();    /* a page at a time */
		if (pressed & K_RIGHT) sel += rows_visible();
		if (sel < 0) sel = 0;
		if (sel > list_n - 1) sel = list_n - 1;
		if (sel != old) {
			if (sel < top) top = sel;
			if (sel >= top + rows_visible()) top = sel - rows_visible() + 1;
			reset_marquee(); dirty = 1;
		}
		int n = cur();
		if (pressed & K_L) { switch_tab(TAB_LIBRARY); return; }
		if (pressed & K_R) { switch_tab(TAB_INSTALLED); return; }   /* the tabs loop */
		if (pressed & K_START) { settings_open(TAB_BROWSER); return; }
		if (pressed & K_B) go_up();
		else if (pressed & K_A) {
			if (n == UP_ROW) go_up();
			else if (nodes[n].kind == N_DIR) open_dir(n);
			else if (nodes[n].kind == N_ROM) toggle_library(n);
			else if (nodes[n].kind == N_TEXT) { open_text(n); return; }
			else if (nodes[n].kind == N_FW) say("Kernel files: hold R at power-on");
		} else if (pressed & K_SELECT) {
			build_menu(); menu_first();
			if (menu_sel < menu_n) { view = V_MENU; toast_timer = 0; dirty = 1; }
		}
		break;
	}
	case V_MENU: {
		int dir = repeat(keys, pressed, K_DOWN) - repeat(keys, pressed, K_UP);
		if (dir) {
			int i = menu_sel;
			do i = (i + dir + menu_n) % menu_n; while (menu_off(i) && i != menu_sel);
			menu_sel = i; dirty = 1;
		}
		if (pressed & (K_B | K_SELECT)) { view = V_LIST; dirty = 1; }
		else if (pressed & K_A) menu_do(menu[menu_sel]);
		break;
	}
	case V_DELETE:
		if (pressed & K_B) { view = V_MENU; dirty = 1; }
		else if (pressed & K_A) {
			node_path(cur(), tmp_path);
			row_name(cur(), job_name);
			if (clip_on() && path_inside(clip_path, tmp_path)) clip_path[0] = 0;
			start_job(JOB_DELETE, fop_delete_begin(tmp_path));
		}
		break;
	case V_CONFLICT: {
		const char *why = replace_why();
		if (pressed & (K_UP | K_DOWN)) { conflict_sel = why ? 0 : !conflict_sel; dirty = 1; }
		if (pressed & K_B) { view = V_LIST; dirty = 1; }
		else if (pressed & K_A) {
			if (conflict_sel == 0) open_keyboard(KB_PASTE, clip_cut ? "New name" : "Name the copy", -1);
			else if (!why) paste(clip_name(), 1);
		}
		break;
	}
	case V_BUSY: {
		if (pressed & K_B) fop_stop();
		u32 f0 = vbl_frames;
		int r;
#ifdef FAKE_SLOW
		r = fop_step(); (void)f0;
#else
		do r = fop_step(); while (!r && vbl_frames - f0 < 2);
#endif
		dirty = 1;
		if (r) job_finished();
		break;
	}
	}
	step_marquee();
	if (dirty && !ui4_pending()) draw();
}
