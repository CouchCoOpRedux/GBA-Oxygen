/* Bitmap drawing for the mode 4 screens, straight into a VRAM page.
   Runs from IWRAM as ARM code. VRAM only takes 16-bit writes, so single
   pixels are read-modify-write. */
#ifndef DRAW_H
#define DRAW_H
#include <gba_types.h>

extern u16 *vpage;   /* page being drawn: 0x06000000 or 0x0600A000 */
/* Added to every color drawn: 0 for the screen itself, 0x80 for dialogs on
   top of it (the palette's upper half holds the undimmed colors while the
   lower half is dimmed behind a dialog). */
extern int ink_ofs;

void pset(int x, int y, int c);
void fill(int x0, int y0, int x1, int y1, int c);
void rbox(int x0, int y0, int x1, int y1, int r, int c);
void hatch(int x0, int y0, int x1, int y1, int c_bg, int c_line);
int  text_w(const char *s, int bold);
int  text_clip(int x, int y, const char *s, int c, int bold, int cx0, int cx1);

/* ---- 4bpp tile canvas: a w x h block of tiles drawn in RAM, then copied to
   VRAM. Used on the tiled Library screen (menu layer, date and clock). */
typedef struct {
	u8 *buf;      /* tw * th * 32 bytes, tiles row by row */
	int tw, th;
} TileCanvas;

void tc_fill(TileCanvas *t, int x0, int y0, int x1, int y1, int c);
void tc_rbox(TileCanvas *t, int x0, int y0, int x1, int y1, int r, int c);
int  tc_text(TileCanvas *t, int x, int y, const char *s, int c, int bold, int cx1);
#endif
