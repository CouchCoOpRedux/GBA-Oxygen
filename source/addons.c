/*
 * Oxygen - "Write with add-ons": the in-game reset and cheats
 *
 * The official kernel's way (ezflash-team/air-kernel, GBApatch.c SetTrimSize,
 * PatchInternal, GBApatch_NOR, Patch_Reset_Cheat, Patch_SpecialROM_TrimSize, Patch_somegame;
 * Apache-2.0), for writing to NOR:
 *   - the add-on goes in the unused fill at the end of the ROM (the "trim" place), or in a
 *     fresh 128 KB block after it when the fill is too short;
 *   - the game's first instruction (a branch) becomes a branch to the add-on, which
 *     branches on to the game's start;
 *   - the game's words 0x03007FFC / 0x03FFFFFC (where it puts its interrupt handler) become
 *     0x03007FF4 (the first 32 found), so the add-on can sit in front of the handler.
 * The add-on itself is patch_stub.s; the cheats are appended to it as runs of bytes.
 *
 * Nothing here touches the SD card or the cart: install.c feeds it the ROM's pieces.
 * (It is also built on a PC by test/addons_host.c to patch ROMs for the emulator.)
 */
#include "addons.h"

extern const u8 ps_start[], ps_ret[], ps_flags[], ps_table[];

#define PATCH_LENGTH 0x2000      /* the room the kernel keeps for its add-on */

u32 addons_stub_len(void) { return ps_table - ps_start; }

/* where SetTrimSize starts looking at the end of the ROM: the bytes from here to the end
   are what addons_trim reads */
u32 addons_tail_from(u32 size) {
	u32 blk = (size - 1) & ~0x1FFFFu;
	int bottom = (int)(size - 2 - blk);
	int top = bottom - 16 > PATCH_LENGTH ? bottom - PATCH_LENGTH - 16 : 0;
	return blk + top;
}

/* Patch_SpecialROM_TrimSize: games whose end isn't plain fill */
static u32 special_trim(u32 code) {
	switch (code) {
	case 0x4A4D4F41: case 0x504D4F41: return 0xFE3000;
	case 0x4A494442: case 0x4A324942: case 0x454A4142: case 0x504A4142: case 0x4A324D42:
	case 0x4A464842: case 0x50514442: case 0x45514442: case 0x4A514442: case 0x4A564642:
	case 0x4A575A42: case 0x50385442: case 0x50384E41: case 0x4A534842: case 0x45385442:
		return 0xFE4000;
	case 0x45505342: case 0x58505342: case 0x49505342: case 0x45585142: return 0xFE1000;
	case 0x44504C42: return 0x3A9FD0;
	case 0x46504C42: return 0x5ABF00;
	case 0x58424C42: return 0xFFB510;
	case 0x50413542: return 0x5E3CC0;
	case 0x45533842: return 0x7CFF00;
	case 0x46425742: return 0x7FF000;
	case 0x49425742: return 0x7FEC30;
	case 0x44425742: case 0x53425742: return 0x731000;
	case 0x53434B42: return 0xAFF000;
	case 0x50504C42: case 0x50425742: return 0x738000;
	case 0x4A553341: return 0x1F90000;
	case 0x45343242: return 0x1FFD750;   /* Pokemon Mystery Dungeon - Red Rescue Team (US) */
	case 0x45555942: return 0x1FFF000;
	}
	return 0;
}

/* SetTrimSize for NOR. tail: the ROM's bytes from addons_tail_from(size) to its end.
   Returns where the add-on goes, or 0 with *why set when it has no room. */
u32 addons_trim(u32 size, const u8 *tail, u32 code, u8 save, u32 image_len, const char **why) {
	u32 from = addons_tail_from(size);
	u32 bottom = size - 2;
	u8 fill = tail[bottom - from];
	u32 aligned = size + (16 - (size & 15));
	u32 t = aligned;
	for (u32 i = bottom; ; i--) {
		if (tail[i - from] != fill || i == from) {
			t = i + 4;
			t += 16 - (t & 15);
			if (t > aligned) t = aligned;
			break;
		}
	}
	u32 natural = t;
	if ((t & 0x1FFFF) + PATCH_LENGTH > 0x20000) t = (size + 0x1FFFF) & ~0x1FFFFu;   /* a block of its own */
	if (size <= 0x1000000 && t + PATCH_LENGTH > 0x1000000)
		t = save == 0x21 || save == 0x22 ? 0x1000000 - PATCH_LENGTH : 0x1000000;   /* EEPROM games: under 16 MB */
	u32 sp = special_trim(code);
	u32 limit = size <= 0x1000000 && (save == 0x21 || save == 0x22) ? 0x1000000 : 0x2000000;
	if (sp) t = sp;
	else if ((t < natural && t < size) || t + image_len > limit) {
		/* the kernel's rules keep 8 KB for its add-on; this one is smaller, so it may still fit right after the game */
		if (natural + image_len <= limit) t = natural;
		else { *why = "No room for add-ons in this ROM"; return 0; }
	}
	if (t + image_len > 0x2000000) { *why = "Too many cheats for this ROM"; return 0; }
	return t;
}

/* the add-on: the stub, then the cheat runs, then a 0 word. Returns its length, or 0 */
u32 addons_image(u8 *out, u32 max, u32 first_word, int reset, const u8 *runs, u32 runs_len) {
	u32 stub = ps_table - ps_start;
	u32 n = stub + runs_len + 4;
	if (n > max) return 0;
	for (u32 i = 0; i < stub; i++) out[i] = ps_start[i];
	u32 ret = 0x08000000 + (first_word & 0xFFFFFF) * 4 + 8;
	u32 flags = reset ? 1 : 0;
	u32 at = ps_ret - ps_start, af = ps_flags - ps_start;
	for (int i = 0; i < 4; i++) { out[at + i] = ret >> (8 * i); out[af + i] = flags >> (8 * i); }
	for (u32 i = 0; i < runs_len; i++) out[stub + i] = runs[i];
	for (int i = 0; i < 4; i++) out[stub + runs_len + i] = 0;
	return n;
}

/* one piece of the ROM (off: where it is in the ROM, len: a multiple of 4) */
void addons_piece(AddonState *s, u8 *buf, u32 off, u32 len) {
	u32 *w = (u32 *)buf;
	if (off == 0 && s->code == 0x50424732) {   /* Patch_somegame: 2GBP keeps the top of IWRAM */
		for (u32 i = 0; i + 1 < 0x100 && i + 1 < len / 4; i++)
			if (w[i] == 0x3000000 && w[i + 1] == 0x8000) w[i + 1] = 0x7FF0;
	}
	for (u32 i = 0; i < len / 4 && s->irq_words < 32; i++)   /* PatchInternal */
		if (w[i] == 0x3007FFC || w[i] == 0x3FFFFFC) { w[i] = 0x3007FF4; s->irq_words++; }
	if (off == 0) {   /* the jump to the add-on */
		u32 b = 0xEA000000 | ((s->trim - 8) / 4);
		w[0] = b;
	}
	/* the add-on itself, where it falls in this piece */
	for (u32 i = 0; i < s->image_len; i++) {
		u32 a = s->trim + i;
		if (a >= off && a < off + len) buf[a - off] = s->image[i];
	}
}

/* ---------------------------------------------------------------- cheat values -> runs */
/* A cheat value is "address,byte,byte,...;address,byte,..." in hex: the bytes go to the
   address and on (the kernel's Analyze_KEYVAL). Addresses under 0x40000 are in EWRAM
   (0x02000000 + address), others in IWRAM (0x03000000 + their low 15 bits); a full
   0x02xxxxxx / 0x03xxxxxx address is taken as it is. */
static void put32(RunBuilder *r, u32 at, u32 v) { for (int i = 0; i < 4; i++) r->out[at + i] = v >> (8 * i); }

static void run_close(RunBuilder *r) {
	if (r->hdr < 0) return;
	if (r->count == 0) r->len = r->hdr;   /* an address with no bytes: dropped */
	else {
		put32(r, r->hdr + 4, r->count);
		while (r->len & 3) r->out[r->len++] = 0;
	}
	r->hdr = -1;
}

static void token(RunBuilder *r) {
	if (!r->tl) return;
	u32 v = 0;
	for (int i = 0; i < r->tl; i++) {
		char c = r->tok[i];
		v = v * 16 + (c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
	}
	r->tl = 0;
	if (r->want_addr) {
		u32 a = v >> 24 == 2 ? v : v >> 24 == 3 ? v : v >= 0x40000 ? 0x3000000 + (v & 0x7FFF) : 0x2000000 + (v & 0x3FFFF);
		if (r->hdr >= 0 && a == r->next) { r->want_addr = 0; return; }   /* carries on the run */
		run_close(r);
		if (r->len + 8 + 4 > r->max) { r->err = 1; return; }
		r->hdr = r->len;
		put32(r, r->len, a);
		r->len += 8;
		r->count = 0;
		r->next = a;
		r->want_addr = 0;
		return;
	}
	if (r->hdr < 0) return;
	if (r->len + 1 + 3 + 4 > r->max) { r->err = 1; return; }
	r->out[r->len++] = v;
	r->count++;
	r->next++;
}

void rb_start(RunBuilder *r, u8 *out, u32 max) {
	r->out = out; r->max = max; r->len = 0; r->hdr = -1; r->err = 0;
	r->tl = 0; r->want_addr = 1;
}
void rb_value_begin(RunBuilder *r) { r->tl = 0; r->want_addr = 1; }
void rb_char(RunBuilder *r, char c) {
	if (r->err) return;
	if (c == ' ' || c == '\t' || c == '\r') return;
	if (c == ',') { token(r); return; }
	if (c == ';') { token(r); r->want_addr = 1; return; }
	int hex = (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'f');
	if (!hex) return;
	if (r->tl < 8) r->tok[r->tl++] = c;
}
/* the end of one value: its last token */
void rb_value_end(RunBuilder *r) {
	token(r);
	r->want_addr = 1;
}
/* all done: the run data's length (0 = no cheats), or -1 if it didn't fit */
int rb_finish(RunBuilder *r) {
	run_close(r);
	return r->err ? -1 : (int)r->len;
}
