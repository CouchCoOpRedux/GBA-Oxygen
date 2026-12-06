/*
 * Oxygen - Help (Settings > Help)
 *
 * Pages of buttons (Library, Installed, Browser, General), then pages that explain the
 * features that need more than a line: saves, cart health, the surface test, Avoid memory
 * and going back to the official kernel.
 * L / R (or Left / Right) switch pages, B goes back to Settings.
 */
#include "ui4.h"

typedef struct { const char *key, *text; } Row;
#define PAGES 9
#define KEY_PAGES 4
static const char *const names[PAGES] = {
	"Library", "Installed", "Browser", "General", "Saves", "Cart health", "Surface test",
	"Avoid memory", "Official kernel"
};
static const Row rows[KEY_PAGES][6] = {
	{ { "< >", "Scroll through your carts" }, { "A", "Install, or play if installed" },
	  { "Sel", "Install with add-ons, cheats" }, { "Sel", "Save type, cart color" },
	  { "Sel", "Remove, or delete the ROM" }, { "L / R", "Installed / Browser tabs" } },
	{ { "^ v", "Pick a game on the cart" }, { "A", "Play" },
	  { "Sel", "Full boot, for link games" }, { "Sel", "Back up or load its save" },
	  { "Sel", "Reset & cheats, delete game" }, { "B", "Back to the Library" } },
	{ { "^ v", "Move through the SD card" }, { "A", "Add to / remove from Library" },
	  { "A", "Open folders, read .txt/.cht" }, { "B", "Up one folder" },
	  { "Sel", "Write, cut, copy, paste" }, { "Sel", "Rename, new folder, delete" } },
	{ { "Start", "Settings, from any tab" }, { "L / R", "Switch tabs" },
	  { "L+R+Sta", "In game: reset (if added)" }, { "L+R+Sel", "In game: cheats on / off" },
	  { "L+B+A", "Power-on: safe mode" }, { "Hold R", "Power-on: cart update. Avoid" } },
};
/* the text pages: up to 10 lines each (a line starting with '*' is a heading) */
static const char *const pages[PAGES - KEY_PAGES][10] = {
	{ "*Saves",
	  "A game saves to the cart as you play.",
	  "At the next power-on Oxygen copies the",
	  "save to SD:/SAVER/, named after the game.",
	  "Settings > Save backup: On boot copies",
	  "it right away, Ask first asks you.",
	  "Installed > Select backs up a save by",
	  "hand, or loads one (replacing the cart's).",
	  "Deleting a game keeps its .sav file." },
	{ "*Cart health (Settings)",
	  "Reads every game on the cart and",
	  "compares it with its ROM on the SD card",
	  "and with the record of how it was put on.",
	  "Differs: wrong twice the same way. The",
	  "block is marked bad; Repair rewrites it.",
	  "Unsteady: two reads disagree. Only noted.",
	  "When it's done, A repairs what it can.",
	  "Bad blocks are kept in OxygenUI/nor-",
	  "health.txt; new installs skip them." },
	{ "*Surface test (Settings)",
	  "Erases every empty block, writes a test",
	  "pattern, reads it back, then reads it",
	  "all again to catch cells that forget.",
	  "Failed blocks are marked bad. Games on",
	  "the cart aren't touched. B stops it.",
	  "",
	  "Every run wears the flash a little: use",
	  "it to check a new cart, not as a habit.",
	  "The report is OxygenUI/surface.txt." },
	{ "*Avoid memory (Settings)",
	  "The flash is two 64 MB chips. If one",
	  "keeps losing data (Cart health or the",
	  "Surface test keep finding bad blocks",
	  "there), keep new installs out of it.",
	  "None: installs can go anywhere.",
	  "Lower / Upper 64 MB: installs never go",
	  "there. The lower chip holds 56 MB of",
	  "games (the menu uses 8 MB), the upper 64.",
	  "Games already there stay and play." },
	{ "*Back to the official kernel",
	  "First use Settings > Official kernel >",
	  "Prepare. It moves the game list and save",
	  "note to where the official menu looks.",
	  "Its menu reads the list only up to the",
	  "first gap between games: games after",
	  "the gap don't show. Play and save there,",
	  "but don't install or delete: it would",
	  "write over the hidden games. Prepare",
	  "tells you when there's a gap." },
};
static int page, dirty;

void help_enter(void) { ui4_enter(); dirty = 1; }
void help_vblank(void) { ui4_vblank(); }

static void draw(void) {
	ui4_begin(plain_bg);
	ui4_clock();
	ui4_title("Help");
	/* L  < page name >  R */
	int y = 18, xl = 8, xr = 231 - text_w("R", 1) - 3;
	rbox(xl, y - 1, xl + text_w("L", 1) + 3, y + 8, 2, C_LINE);
	t_text(xl + 2, y - 1, "L", C_MUTED, 1);
	rbox(xr, y - 1, xr + text_w("R", 1) + 3, y + 8, 2, C_LINE);
	t_text(xr + 2, y - 1, "R", C_MUTED, 1);
	int tw = text_w(names[page], 1), x = (240 - tw) / 2;
	rbox(x - 3, y - 2, x + tw + 2, y + 9, 4, C_ACC);
	t_text(x, y - 1, names[page], C_NAVY, 1);
	fill(4, 31, 235, 31, C_LINE);

	if (page < KEY_PAGES) {
		for (int r = 0; r < 6; r++) {
			int yy = 36 + r * 14;
			const Row *row = &rows[page][r];
			rbox(6, yy, 6 + text_w(row->key, 1) + 5, yy + 9, 3, C_GREYB);
			t_text(9, yy, row->key, C_NAVY, 1);
			t_text(70, yy + 1, row->text, C_INK, 0);
		}
	} else {
		const char *const *t = pages[page - KEY_PAGES];
		for (int r = 0; r < 10 && t[r]; r++) {
			if (t[r][0] == '*') continue;   /* the heading is the page name above */
			t_text(8, 24 + r * 11, t[r], C_INK, 0);
		}
	}
	char buf[12];
	ui_cat(ui_int(ui_cat(ui_int(buf, page + 1), " / "), PAGES), "");
	ui4_buttons("Back", 0, 0);
	t_center(149, buf, C_MUTED, 0);
	ui4_present(0);
	dirty = 0;
}

void help_update(u16 keys, u16 pressed) {
	(void)keys;
	if (pressed & (K_B | K_START)) { switch_tab(SCREEN_SETTINGS); return; }
	if (pressed & (K_R | K_RIGHT)) { page = (page + 1) % PAGES; dirty = 1; }
	if (pressed & (K_L | K_LEFT)) { page = (page + PAGES - 1) % PAGES; dirty = 1; }
	static u32 serial;
	if (serial != clock_serial) { serial = clock_serial; dirty = 1; }
	if (dirty && !ui4_pending()) draw();
}
