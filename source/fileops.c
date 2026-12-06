/*
 * Oxygen - changing files on the SD card for the Browser: copy, move, rename,
 * new folder, delete.
 *
 * Copying and deleting can take a while (a folder of ROMs), so they run a step at a time
 * from the Browser's update (fop_step), and the screen keeps moving. Their state lives in
 * the label buffer (gamedb_scratch), which no one else uses while the Browser works.
 *
 * A copy is never seen under its real name until it's complete:
 *   1. count what's to be copied (for the progress bar)
 *   2. copy it to "<name>.part" in the folder it's going to
 *   3. Replace: delete what had the name
 *   4. rename "<name>.part" to the name
 * Stopping (B) or an error (SD card full) in step 2 deletes the .part copy, and
 * nothing else has been touched. A move is a rename on the card, so it's instant; with
 * Replace, the old one is deleted first.
 *
 * Games in the Library follow a move or rename (store.c: lib_paths_moved), and leave it
 * when their file is deleted (lib_paths_gone).
 */
#include "common.h"
#include "fatfs/ff.h"

void *gamedb_scratch(void);   /* 13 KB */
void lib_paths_moved(const char *from, const char *to);
void lib_paths_gone(const char *path);

#define PIECE 8192            /* copied per step */
#define MAXD  12              /* folders inside folders */
#define PN    (PATH_MAX_LEN + 168)

typedef struct { DIR d; u16 sl, dl; } Lvl;
typedef struct {
	FIL fs, fd;
	FILINFO fi;
	Lvl lv[MAXD];
	char sp[PN], dp[PN];      /* walking: the source, and where its copy goes */
	char final[PN], tmp[PN];  /* the copy's name, and its .part name */
} Job;
_Static_assert(PIECE + sizeof(Job) <= 13064, "fileops: the job doesn't fit the label buffer");

static u8 *piece;
static Job *J;
static int phase, depth, copying, replace, moving, stop_asked;
enum { J_IDLE, J_COUNT, J_COPY, J_DEL_OLD, J_PLACE, J_CLEAN, J_DELETE };

u32 fop_done, fop_total;
int fop_files;
const char *fop_error;       /* why the last job stopped; 0 = it worked */
static const char *after_clean;

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static char *scpy(char *d, const char *s) { while ((*d = *s)) { d++; s++; } return d; }

/* dir + "/" + name; 0 when it's too long */
static int join(char *out, const char *dir, const char *name) {
	if (slen(dir) + 1 + slen(name) >= PN) return 0;
	char *p = scpy(out, dir);
	if (p[-1] != '/') *p++ = '/';
	scpy(p, name);
	return 1;
}

static void begin(void) {
	piece = gamedb_scratch();
	J = (Job *)(piece + PIECE);
	depth = -1; copying = 0; stop_asked = 0;
	fop_done = fop_total = 0; fop_files = 0; fop_error = 0; after_clean = 0;
}

/* ---------------------------------------------------------------- walking a folder */
static int lvl_open(int d) {   /* sp (and dp) name the folder */
	if (d >= MAXD) { fop_error = "Too many folders inside folders"; return -1; }
	if (f_opendir(&J->lv[d].d, J->sp) != FR_OK) { fop_error = "Couldn't read a folder"; return -1; }
	J->lv[d].sl = slen(J->sp); J->lv[d].dl = slen(J->dp);
	depth = d;
	return 0;
}

/* 1: sp and dp name the folder's next entry (J->fi). 0: the folder is done (closed, sp and
   dp name it again, depth is one less). -1: an error. */
static int lvl_next(void) {
	Lvl *L = &J->lv[depth];
	J->sp[L->sl] = 0; J->dp[L->dl] = 0;
	if (f_readdir(&L->d, &J->fi) != FR_OK) { fop_error = "Couldn't read a folder"; return -1; }
	if (!J->fi.fname[0]) { f_closedir(&L->d); depth--; return 0; }
	int n = slen(J->fi.fname);
	if (L->sl + 2 + n >= PN || L->dl + 2 + n >= PN) { fop_error = "A name is too long"; return -1; }
	char *p = J->sp + L->sl; *p++ = '/'; scpy(p, J->fi.fname);
	p = J->dp + L->dl; *p++ = '/'; scpy(p, J->fi.fname);
	return 1;
}

static void close_all(void) {
	if (copying) { f_close(&J->fs); f_close(&J->fd); copying = 0; }
	while (depth >= 0) f_closedir(&J->lv[depth--].d);
}

static int unlink_one(const char *path) {
	FRESULT r = f_unlink(path);
	if (r == FR_DENIED) { f_chmod(path, 0, AM_RDO); r = f_unlink(path); }   /* read-only */
	return r == FR_OK || r == FR_NO_FILE ? 0 : -1;
}

/* the delete walk over sp: 1 done, 0 more to do, -1 error */
static int delete_start(const char *path) {
	scpy(J->sp, path); scpy(J->dp, path);
	FILINFO fi;
	if (f_stat(path, &fi) == FR_NO_FILE) return 1;
	if (!(fi.fattrib & AM_DIR)) { fop_files++; return unlink_one(path) ? (fop_error = "Couldn't delete it", -1) : 1; }
	return lvl_open(0) ? -1 : 0;
}
static int delete_step(void) {
	int r = lvl_next();
	if (r < 0) return -1;
	if (r == 1) {
		if (J->fi.fattrib & AM_DIR) return lvl_open(depth + 1) ? -1 : 0;
		fop_files++;
		if (unlink_one(J->sp)) { fop_error = "Couldn't delete a file"; return -1; }
		return 0;
	}
	if (unlink_one(J->sp)) { fop_error = "Couldn't delete a folder"; return -1; }   /* the folder, now empty */
	return depth < 0 ? 1 : 0;
}

/* ---------------------------------------------------------------- copy and move */
/* a free "<name>.part" next to final */
static int part_name(void) {
	for (int k = 0; k < 10; k++) {
		char *p = scpy(J->tmp, J->final);
		if (p - J->tmp + 7 >= PN) return -1;
		p = scpy(p, ".part");
		if (k) { *p++ = '0' + k; *p = 0; }
		FILINFO fi;
		if (f_stat(J->tmp, &fi) == FR_NO_FILE) return 0;
	}
	return -1;
}

static int copy_piece(void) {
	UINT br = 0, bw = 0;
#ifdef FAKE_SLOW   /* emulator test: small pieces, so a copy can be watched and stopped */
	const UINT want = 512;
#else
	const UINT want = PIECE;
#endif
	if (f_read(&J->fs, piece, want, &br) != FR_OK) { fop_error = "Couldn't read a file"; return -1; }
	if (br && (f_write(&J->fd, piece, br, &bw) != FR_OK || bw < br)) { fop_error = "The SD card is full"; return -1; }
	fop_done += br;
	if (br < want) {   /* the end of the file */
		f_close(&J->fs);
		if (f_close(&J->fd) != FR_OK) { copying = 0; fop_error = "Couldn't finish a file"; return -1; }
		copying = 0;
		f_utime(J->dp, &J->fi);   /* the original's date */
	}
	return 0;
}

static int open_pair(void) {
	if (f_open(&J->fs, J->sp, FA_READ) != FR_OK) { fop_error = "Couldn't open a file"; return -1; }
	if (f_open(&J->fd, J->dp, FA_WRITE | FA_CREATE_NEW) != FR_OK) { f_close(&J->fs); fop_error = "Couldn't make a file"; return -1; }
	copying = 1;
	return 0;
}

/* src: what was cut or copied. dir: the folder it goes to, as name. replace: delete what
   has that name there first (the Browser asked). 0 started, or a message. */
const char *fop_copy_begin(const char *src, const char *dir, const char *name, int repl) {
	begin();
	if (!join(J->final, dir, name)) return "The name is too long";
	if (part_name()) return "Couldn't name the copy";
	scpy(J->sp, src);
	scpy(J->dp, J->tmp);
	FILINFO fi;
	if (f_stat(src, &fi) != FR_OK) return "It's not on the SD card anymore";
	replace = repl; moving = 0;
	if (!(fi.fattrib & AM_DIR)) {   /* one file: copy it straight away */
		fop_total = fi.fsize; fop_files = 1;
		J->fi = fi;
		if (open_pair()) return fop_error;
		phase = J_COPY;
	}
	else { if (lvl_open(0)) return fop_error; phase = J_COUNT; }
	diag("copy: from, files", src, 0, -1);
	return 0;
}

/* a move on the same card: a rename. Without Replace it's done at once (0 = done). */
const char *fop_move_begin(const char *src, const char *dir, const char *name, int repl) {
	begin();
	if (!join(J->final, dir, name)) return "The name is too long";
	scpy(J->tmp, src);
	moving = 1; replace = repl;
	diag("move: from, to", src, repl, -1);
	diag("  ", J->final, -1, -1);
	if (repl) {
		lib_paths_gone(J->final);
		int r = delete_start(J->final);
		if (r < 0) return fop_error;
		phase = r ? J_PLACE : J_DEL_OLD;
		return 0;
	}
	phase = J_PLACE;
	return 0;
}

const char *fop_delete_begin(const char *path) {
	begin();
	diag("delete:", path, -1, -1);
	scpy(J->final, path);
	int r = delete_start(path);
	if (r < 0) return fop_error;
	phase = J_DELETE;
	if (r) { phase = J_IDLE; lib_paths_gone(path); }
	return 0;
}

/* B while copying: the .part copy is deleted. (Deletes and moves aren't stopped half way.) */
void fop_stop(void) { if (phase == J_COUNT || phase == J_COPY) stop_asked = 1; }
int fop_busy(void) { return phase != J_IDLE; }
int fop_phase_copying(void) { return phase == J_COUNT || phase == J_COPY; }
int fop_phase_counting(void) { return phase == J_COUNT; }
const char *fop_final(void) { return J ? J->final : ""; }

static void fail(const char *why) {
	if (!fop_error) fop_error = why;
	close_all();
	if (phase == J_COPY || phase == J_COUNT) {
		after_clean = fop_error;
		int r = delete_start(J->tmp);
		if (r == 0) { phase = J_CLEAN; return; }
	}
	diag("file job stopped:", fop_error, -1, -1);
	phase = J_IDLE;
}

/* 0: more to do. 1: done (fop_error says why it stopped, or 0). Call once a frame or more. */
int fop_step(void) {
	switch (phase) {
	case J_IDLE: return 1;
	case J_COUNT: {
		if (stop_asked) { fop_error = "Stopped"; fail(0); return 0; }
		int r = lvl_next();
		if (r < 0) { fail(0); return 0; }
		if (r == 1) {
			if (J->fi.fattrib & AM_DIR) { if (lvl_open(depth + 1)) fail(0); }
			else { fop_total += J->fi.fsize; fop_files++; }
		} else if (depth < 0) {   /* counted: now copy, from the top */
			J->sp[J->lv[0].sl] = 0;
			scpy(J->dp, J->tmp);
			if (f_mkdir(J->dp) != FR_OK) { fop_error = "Couldn't make the folder"; phase = J_IDLE; return 1; }
			{ FILINFO fi; if (f_stat(J->sp, &fi) == FR_OK) f_utime(J->dp, &fi); }
			if (lvl_open(0)) { phase = J_COPY; fail(0); return 0; }
			phase = J_COPY;
		}
		return 0;
	}
	case J_COPY:
		if (stop_asked) { fop_error = "Stopped"; fail(0); return 0; }
		if (copying) { if (copy_piece()) fail(0); return 0; }
		if (depth < 0) {   /* the copy is complete */
			if (replace) {
				lib_paths_gone(J->final);
				int r = delete_start(J->final);
				if (r < 0) { fail(0); return 0; }
				phase = r ? J_PLACE : J_DEL_OLD;
			} else phase = J_PLACE;
			return 0;
		} else {
			int r = lvl_next();
			if (r < 0) { fail(0); return 0; }
			if (r == 1) {
				if (J->fi.fattrib & AM_DIR) {
					if (f_mkdir(J->dp) != FR_OK) { fop_error = "Couldn't make a folder"; fail(0); return 0; }
					f_utime(J->dp, &J->fi);
					if (lvl_open(depth + 1)) fail(0);
				} else if (open_pair()) fail(0);
			}
		}
		return 0;
	case J_DEL_OLD: {
		int r = delete_step();
		if (r < 0) { diag("replace: couldn't delete the old one", J->final, -1, -1); close_all(); phase = moving ? J_IDLE : J_CLEAN; if (!moving) { after_clean = fop_error; if (delete_start(J->tmp)) phase = J_IDLE; } return phase == J_IDLE; }
		if (r) phase = J_PLACE;
		return 0;
	}
	case J_PLACE: {
		FRESULT r = f_rename(J->tmp, J->final);
		if (r != FR_OK) {
			fop_error = r == FR_EXIST ? "That name is already used" : "Couldn't rename it";
			diag("file job: rename failed", J->final, r, -1);
			if (!moving) { after_clean = fop_error; phase = delete_start(J->tmp) == 0 ? J_CLEAN : J_IDLE; return phase == J_IDLE; }
			phase = J_IDLE; return 1;
		}
		if (moving) lib_paths_moved(J->tmp, J->final);
		diag("file job: done, bytes", J->final, (int)fop_done, -1);
		phase = J_IDLE;
		return 1;
	}
	case J_CLEAN: {
		int r = delete_step();
		if (r) { fop_error = after_clean; phase = J_IDLE; return 1; }
		return 0;
	}
	case J_DELETE: {
		int r = delete_step();
		if (r < 0) { close_all(); lib_paths_gone(J->final); phase = J_IDLE; return 1; }
		if (r) { lib_paths_gone(J->final); phase = J_IDLE; return 1; }
		return 0;
	}
	}
	return 1;
}

const char *fop_rename(const char *from, const char *to) {
	FRESULT r = f_rename(from, to);
	diag("rename: from, result", from, r, -1);
	if (r == FR_OK) { lib_paths_moved(from, to); return 0; }
	return r == FR_EXIST ? "That name is already used" : r == FR_INVALID_NAME ? "The SD card can't take that name" : "Couldn't rename it";
}

const char *fop_mkdir(const char *path) {
	FRESULT r = f_mkdir(path);
	diag("new folder:", path, r, -1);
	return r == FR_OK ? 0 : r == FR_EXIST ? "That name is already used" : "Couldn't make the folder";
}
