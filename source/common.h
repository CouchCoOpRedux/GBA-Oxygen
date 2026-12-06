/* Shared bits for the Oxygen: hardware registers, input, timing. */
#ifndef COMMON_H
#define COMMON_H
#include <gba_types.h>
#include "assets.h"

/* ---------------------------------------------------------------- games (gamedb.iwram.c)
   Every game the menu knows: ROMs in the Library (from the SD card) and games in the cart's
   flash (from its table). A game in both is one entry. Labels come from .lbl files on the
   SD card; a game without one gets a blank label. */
#define MAX_GAMES  128
#define GAME_COUNT MAX_GAMES
#define PATH_MAX_LEN 256
#define HOME "/OxygenUI"                        /* our folder on the SD card (alpha 6.1 and older: /AIRMENU) */
extern Game games[GAME_COUNT];
extern int game_n;                               /* entries in use: 0 .. game_n - 1 */
void gamedb_init(void);
int  gamedb_add_file(const char *path, u32 bytes);   /* a ROM on the SD card; -1 when full */
int  gamedb_add_nor(int nor_index, const char *file_name, u32 bytes);
int  gamedb_find_path(const char *path);
const char *game_path(int g);                    /* SD path, or 0 for a game only in flash */
const char *game_file(int g);                    /* file name */
int  game_nor(int g);                            /* index in the cart's table, or -1 */
u32  game_bytes(int g);
int  game_has_label(int g);                      /* 1 .lbl, 0 blank (looks it up the first time) */
void gamedb_match_labels(void);                  /* one pass over /OxygenUI/labels for every game */
/* draw a game's cart from the template: label into VRAM, its colors into pal */
void game_center(int g, u16 *pal);               /* BG1 cart tiles; pal: CART_PAL_COUNT */
void game_half(void *dst, int pal_add, int g, u16 *pal);   /* half-size pair; pal: HALF_PAL_COUNT */
void game_thumb(void *dst, int g, u16 *pal);     /* 64x40 thumb; pal: 255 */
void game_strip(int g);                          /* title strip for the top of the cart */
void game_prefetch(int g);                       /* get the half-size label ready while idle */
int  game_prepare(int g);                        /* save its half-size label to SD:/OxygenUI/cache; 1 = made now */
void cache_index_load(void);                     /* which half-size labels are already saved */
void cache_index_save(void);
int  game_prepared(int g);                       /* already saved, or nothing to make */
/* shells: the cart's color. 0 grey .. SHELL_COUNT - 1 (assets.h) */
int  game_shell(int g);                          /* the shell shown */
int  game_shell_opt(int g);                      /* 0 Auto (by game code), k = shell k - 1 picked */
void game_set_shell_opt(int g, int opt);
int  game_code_known(int g);
int game_id_known(int g);       /* code and version both known */
const char *game_code(int g);                    /* the ROM header's 4-letter game code */
void game_set_code(int g, const char *code);
int  game_ver(int g);                            /* the header's version byte; 0xFF not known */
void game_set_ver(int g, int v);
u32  gamedb_hash(const char *s);                 /* case-blind name hash */
int  gamedb_find_key(const char *key);
void game_set_nor(int g, int nor);
/* install.c: writing games to the cart's flash, and taking them off */
const char *inst_begin(int g);                   /* 0 = started */
const char *inst_begin_addons(int g, int reset, int cheats);   /* with the in-game reset and/or cheats */
extern int inst_cheats;                          /* cheats found for the add-on */
extern int inst_skipped;                         /* bad blocks stepped over while writing */
/* checking the games on the cart (install.c, read only) */
enum { CK_WAITING, CK_CHECKING, CK_OK, CK_BAD, CK_NO_ROM, CK_OTHER_ROM, CK_STOPPED, CK_SHAKY, CK_DONE };
int  chk_shaky(int nor_index);                   /* blocks that read unsteadily */
int  chk_repairable(void);                       /* blocks a repair would rewrite */
int  chk_block(void);                            /* blocks into the game being checked */
int  rep_where(int *nor_index, int *block);
void rep_begin(void);
int  rep_step(void);                             /* 1 when every block is done */
int  rep_state(int nor_index);                   /* 0 nothing to do, 1 to do, 2 repaired, 3 not repaired */
extern const char *rep_why;
extern int rep_done, rep_ok;
void chk_begin(void);
int  chk_step(void);                             /* 1 when all are checked */
void chk_cancel(void);
int  chk_state(int nor_index, int *bad_blocks);
int  chk_current(void);
extern u32 chk_done_bytes, chk_total_bytes;
/* the flash's bad blocks (health.c) */
extern int health_bad_n;
void health_load(void);
void health_forget(void);
void health_unmark(u32 addr);
/* journal.c: the game table and the save note, a new place each time (no erase each time) */
int  table_load(void *t);
int  table_save(const void *t);
int  table_slot(void);
int  savenote_read(u16 *note);
int  savenote_write(const u16 *note);
int  savenote_clear(void);
int  savenote_slot(void);
int  journal_official_ready(void);
int  journal_official(const void *t);
int  health_is_bad(u32 addr);
int  health_bad_in(u32 addr, u32 bytes);
int  inst_step(void);                            /* 1 all written, 0 more, -1 failed */
const char *inst_error(void);
const char *inst_finish(void);                   /* the game table; 0 = done */
extern u32 inst_done_bytes, inst_total_bytes;
const char *nor_delete_last(void);
const char *nor_delete(int nor_index);         /* any game (alpha 7) */
int nor_game_at(u32 addr);                       /* the table entry whose game covers addr, or -1 */
u32 inst_room(u32 from, u32 need);
const char *nor_erase_all_begin(void);
int  nor_erase_all_step(void);                   /* 1 done */
int  nor_erase_all_progress(int *total);           /* path, or file name of a game only in flash */
const char *game_key_text(int g);
void game_set_label_beside(int g, const char *lbl_path, u32 size, u16 fdate, u16 ftime);
extern int labels_beside_missed;                 /* a folder pass couldn't keep every .lbl it saw */
void lib_recolor(int g);                         /* the Library redraws a game's carts in its new shell */

/* ---------------------------------------------------------------- the cart (cart.iwram.c, air.c) */
int  sd_read(u32 lba, u32 count, u8 *buf);
int  sd_write(u32 lba, u32 count, const u8 *buf);
u16  fpga_version(void);
void rtc_status(u16 on);
void sd_off(void);
void nor_read(u32 offset, u16 *dst, u32 bytes);  /* read only: no flash commands exist in this build */
#define NOR_GAME_BASE_PAGE 0x40                  /* games start at 8 MB, pages of 128 KB */
typedef struct {                                 /* the official kernel's FM_NOR_FS, 132 bytes */
	char filename[100];
	u16 rompage, have_patch, have_RTS, is_64MBrom;
	u32 filesize;
	u8 savemode, reserved1;
	u16 reserved2;
	char gamename[16];
} NorGame;
#define MAX_NOR 0x40
extern NorGame nor_table[MAX_NOR];
extern int nor_count;
extern u16 nor_settings[0x100];                  /* the official kernel's settings (read only) */
extern int sd_ok;                                /* the SD card mounted at power-on */
extern int sd_code;                              /* FatFs result when it didn't */
void air_boot(void);
void boot_save_check(void);                      /* launch.c: back up the last game's save */
const char *game_start(int nor_index, int hard); /* launch.c: a message when it can't; else no return */                             /* mount SD, read the cart's tables, load ours */

/* ---------------------------------------------------------------- our files: SD:/OxygenUI/ */
void store_load(void);                           /* settings + Library */
void store_save_settings(void);
void store_save_library(void);
int  store_put_text(const char *path, const char *data, int n);   /* SD:/OxygenUI/ only */
int  store_get_text(const char *path, char *out, int max);
void diag(const char *msg, const char *s, int a, int b);   /* diag.c: a line in the power-on log (-1: no number) */
void diag_save(void);                            /* the log -> SD:/OxygenUI/boot.txt */
void diag_ready(void);
void diag_boot(void);
extern int safe_mode;                            /* B held at power-on: skip getting the Library ready */
int  store_put_cache(const char *path, const void *a, int na, const void *b, int nb, const void *c, int nc);
int  lib_dir_n(void);
const char *lib_dir(int i);
int  lib_dir_has(const char *path);
int  lib_dir_add(const char *path);              /* returns games added */
int  lib_dir_remove(const char *path);           /* returns games removed */

#define REG16(a)   (*(volatile u16 *)(a))
#define REG32(a)   (*(volatile u32 *)(a))
#define DISPCNT    REG16(0x04000000)
#define BGCNT(n)   REG16(0x04000008 + 2 * (n))
#define BGHOFS(n)  REG16(0x04000010 + 4 * (n))
#define BGVOFS(n)  REG16(0x04000012 + 4 * (n))
#define WIN0H      REG16(0x04000040)
#define WIN0V      REG16(0x04000044)
#define WININ      REG16(0x04000048)
#define WINOUT     REG16(0x0400004A)
#define BLDCNT     REG16(0x04000050)
#define BLDY       REG16(0x04000054)
#define KEYINPUT   REG16(0x04000130)
#define WAITCNT    REG16(0x04000204)
#define BGPAL      ((volatile u16 *)0x05000000)
#define OBJPAL     ((volatile u16 *)0x05000200)
#define VRAM_ADDR  0x06000000
#define OBJ_VRAM   0x06010000
#define OAM_ADDR   0x07000000

#define DCNT_PAGE   (1 << 4)
#define DCNT_OBJ_1D (1 << 6)
#define DCNT_BG0    (1 << 8)
#define DCNT_BG1    (1 << 9)
#define DCNT_BG2    (1 << 10)
#define DCNT_BG3    (1 << 11)
#define DCNT_OBJ    (1 << 12)
#define DCNT_WIN0   (1 << 13)

#define K_A      (1 << 0)
#define K_B      (1 << 1)
#define K_SELECT (1 << 2)
#define K_START  (1 << 3)
#define K_RIGHT  (1 << 4)
#define K_LEFT   (1 << 5)
#define K_UP     (1 << 6)
#define K_DOWN   (1 << 7)
#define K_R      (1 << 8)
#define K_L      (1 << 9)

#define FLOAT_PERIOD  128   /* frames per float cycle (~2.1 s) */
#define FLOAT_STAGGER 32    /* each game is a quarter cycle behind the previous one */

enum { TAB_INSTALLED, TAB_LIBRARY, TAB_BROWSER, SCREEN_CHEATS, SCREEN_WRITE, SCREEN_KEYBOARD, SCREEN_SETTINGS,
       SCREEN_ERASE, SCREEN_HELP, SCREEN_CHECK, SCREEN_TEXT, SCREEN_LAUNCH, SCREEN_SURFACE };

/* Settings (theme.c holds the values) */
typedef struct {
	u8 theme;          /* 0 Dusk, 1 Daybreak, 2 Mint */
	u8 accent;         /* 0 Ice, 1 Sun, 2 Coral, 3 Teal */
	u8 bars;           /* 0 cart + theme colors, 1 theme only */
	u8 speed;          /* Library scroll: 0 Fast, 1 Normal, 2 Slow */
	u8 float_on;       /* carts bob up and down */
	u8 order;          /* Library: 0 A to Z, 1 Recent, 2 Cart color */
	u8 backup;         /* 0 on boot, 1 off (demo: shown only) */
	u8 modeb;          /* the cart's Mode B: 0 Rumble, 1 Link (demo: shown only) */
	u8 avoid;          /* Avoid memory: 0 none, 1 the lower 64 MB, 2 the upper 64 MB (installs) */
} Config;
extern Config cfg;

#undef C_GAME_BAR
#undef C_GAME_SHADE
#define C_GAME_BAR(g)   (16 + 2 * (games[g].theme_slot & 3))
#define C_GAME_SHADE(g) (17 + 2 * (games[g].theme_slot & 3))

/* theme.c */
#define C_DEEP   14     /* runtime-only colors (not in the prebuilt bitmaps) */
#define C_SLIT   15
#define C_STRIPE 96     /* after the games' bar colors (16 .. 16 + 2 * GAME_COUNT - 1) */
#define C_TARGET 97
#define C_ORANGE 98     /* firmware files */
#define C_SCAN   99     /* erase scan line */
#define C_FAINT  100    /* steps not reached yet */
#define C_CHIP   101    /* firmware chip body */
#define C_STRIPE2 102   /* stripes on a coral bar */
extern u16 pal4[256];
extern const char *const theme_names[3];
extern const char *const accent_names[4];
u16  mix15(u16 a, u16 b, int t);
u16  theme_game_color(int g);
void theme_build(void);
void theme_load_mode4(void);
void theme_load_library(void);

extern u32 tick;
extern u8 installed_flag[GAME_COUNT];   /* 1 = game is in the cart's flash */
extern int screen_dim;                  /* 0, or how far to darken the tiled screen behind a menu (1..16) */

/* the Library: games pinned from the SD card, in carousel order */
extern u8 lib_list[GAME_COUNT];
extern int lib_n;
extern u8 lib_own[GAME_COUNT];   /* added on its own (not only through a folder) */

/* add-ons chosen for the next write to NOR, per game */
extern u8 addon_reset[GAME_COUNT];
/* save type for the next write: 0 Auto (the kernel's list), then the overrides below */
enum { SO_AUTO, SO_SRAM, SO_EEPROM512, SO_EEPROM8K, SO_FLASH64, SO_FLASH128, SO_NONE, SO_COUNT };
extern u8 save_override[GAME_COUNT];
extern const char *const save_override_names[SO_COUNT];
int cheat_count(int game);              /* cheats picked for the game (cht.c) */

/* clock.c: 1 when the minute changed; strings like "11/23" and "09:41" */
int clock_update(void);
void clock_date(char *s);
void clock_time(char *s);
extern u32 clock_serial;                /* goes up each time the minute changes */

/* installed.c: flash bookkeeping */
int inst_plan(int game, int *start, int *gap_blocks, int *existing);   /* -1 = no room */
int inst_write(int game, int reset, int cheats);
void inst_load(void);                            /* the Installed list, from the cart's table */
int inst_count(void);
void inst_get(int i, int *game, int *start, int *blocks);
void inst_clear(void);                  /* Erase all games */
#define TOTAL_BLOCKS 960
#define MAX_INST     64
extern volatile u32 vbl_frames;

/* write.c: the Writing to NOR screen; -1 when no gap fits */
int  write_start(int game, int addons, int return_tab);   /* -1: write_why says why */
extern const char *write_why;
void write_enter(void);
void write_vblank(void);
void write_update(u16 keys, u16 pressed);

/* erase.c, help.c, firmware.c */
void check_enter(void);
void check_vblank(void);
void check_update(u16 keys, u16 pressed);
void erase_enter(void);
void erase_vblank(void);
void erase_update(u16 keys, u16 pressed);
void help_enter(void);
void help_vblank(void);
void help_update(u16 keys, u16 pressed);

/* browser.c, keyboard.c, settings.c */
void browser_enter(void);
void browser_vblank(void);
void browser_update(u16 keys, u16 pressed);
void browser_keyboard_done(const char *name);   /* OK on the keyboard */
int  browser_name_free(const char *name);       /* 1 if nothing in the folder has it */
void keyboard_open(const char *title, const char *name, const char *ext);
void keyboard_enter(void);
void keyboard_vblank(void);
void keyboard_update(u16 keys, u16 pressed);
void settings_open(int return_tab);
void settings_enter(void);
void settings_vblank(void);
void settings_update(u16 keys, u16 pressed);
int  current_tab(void);

/* library.c */
void lib_add(int game);          /* pin to the Library (from the Browser) */
void lib_remove(int game);
int  lib_has(int game);
void lib_sort(void);
int  clock_set(int mon, int day, int year, int hour, int min);   /* 0 ok, 1 ok by a later method, 2 failed, 3 demo clock */
const char *clock_method_name(void);     /* the method that worked, after clock_set */
void clock_get(int *mon, int *day, int *year, int *hour, int *min);

static inline void dma_copy32(void *dst, const void *src, u32 bytes) {
	REG32(0x040000D4) = (u32)src;
	REG32(0x040000D8) = (u32)dst;
	REG32(0x040000DC) = (bytes >> 2) | (1u << 26) | (1u << 31);
}

/* 1 = this game's cart is floating 1 px up right now */
static inline int up(int game) {
	return cfg.float_on && ((tick + (u32)game * FLOAT_STAGGER) % FLOAT_PERIOD) >= FLOAT_PERIOD / 2;
}

int tab_now(void);         /* the tab on screen */
void switch_tab(int tab);
int avoid_block(u32 a);
const char *inst_short_why(const char *why);   /* install.c: a one-line form of an install message */    /* install.c: 1 if Avoid memory keeps installs off this flash address */
extern int inst_spare;     /* install.c: 128 KB blocks still free (and allowed) once this game is on */
int official_view(int *shown, u32 *gap_at);   /* install.c: games the official menu lists, of nor_count */   /* fade out, enter the tab, fade in */
void switch_tab_refresh(void);   /* same, back into the tab that is showing */

void lib_prepare(void);   /* prepare.c: half-size labels for the Library, saved once */
void lib_enter(void);
void lib_vblank(void);
void lib_update(u16 keys, u16 pressed);

void inst_enter(void);
void inst_vblank(void);
void inst_update(u16 keys, u16 pressed);

void lib_menu_reopen(int row);          /* coming back from the cheat screen */

extern int cheat_game;
void cheats_enter(void);
void cheats_vblank(void);
void cheats_update(u16 keys, u16 pressed);
/* library.c: Play from Installed: the cart rises, bobs, flies out the top, the screen goes white */
void launch_play(int game, int nor_index, int hard);
void launch_enter(void);
void launch_vblank(void);
void launch_update(u16 keys, u16 pressed);
extern int white_fade;                           /* main.c: 0..16, brightness up to white */
void inst_message(const char *m);                /* installed.c: a message shown when the tab opens */

/* surface.c: the surface test of the empty flash */
void surface_enter(void);
void surface_vblank(void);
void surface_update(u16 keys, u16 pressed);

/* text.c: the text reader */
void text_open(const char *path, const char *name);
void text_enter(void);
void text_vblank(void);
void text_update(u16 keys, u16 pressed);

/* fileops.c: the Browser's file changes on the SD card (copying and deleting a step at a time) */
const char *fop_copy_begin(const char *src, const char *dir, const char *name, int replace);
const char *fop_move_begin(const char *src, const char *dir, const char *name, int replace);
const char *fop_delete_begin(const char *path);
const char *fop_rename(const char *from, const char *to);
const char *fop_mkdir(const char *path);
int  fop_step(void);
void fop_stop(void);
int  fop_busy(void);
int  fop_phase_copying(void);
int  fop_phase_counting(void);
extern u32 fop_done, fop_total;
extern int fop_files;
extern const char *fop_error;

#endif
