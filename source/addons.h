/* Oxygen - the reset and cheats add-on (addons.c, patch_stub.s) */
#ifndef ADDONS_H
#define ADDONS_H
#ifdef ADDONS_HOST
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t s32;
#else
#include <gba_types.h>
#endif

typedef struct {
	u32 trim;          /* where the add-on goes in the ROM */
	u32 code;          /* the game code, as a little-endian word */
	const u8 *image;   /* the add-on (addons_image) */
	u32 image_len;
	int irq_words;     /* 0x03007FFC words changed so far */
} AddonState;

u32 addons_stub_len(void);
u32 addons_tail_from(u32 size);
u32 addons_trim(u32 size, const u8 *tail, u32 code, u8 save, u32 image_len, const char **why);
u32 addons_image(u8 *out, u32 max, u32 first_word, int reset, const u8 *runs, u32 runs_len);
void addons_piece(AddonState *s, u8 *buf, u32 off, u32 len);

/* cheat values -> runs of bytes for the add-on */
typedef struct {
	u8 *out; u32 max, len;
	int hdr;           /* the open run's header, or -1 */
	u32 count, next;   /* its byte count, and the address after it */
	char tok[8]; int tl, want_addr, err;
} RunBuilder;
void rb_start(RunBuilder *r, u8 *out, u32 max);
void rb_value_begin(RunBuilder *r);
void rb_char(RunBuilder *r, char c);
void rb_value_end(RunBuilder *r);
int  rb_finish(RunBuilder *r);
#endif
