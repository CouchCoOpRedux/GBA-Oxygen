/* host: patch a ROM like install.c does (add-ons only). usage: patch in.gba out.gba reset "cheat value" */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "addons.h"
#include "stuboff.h"
extern const unsigned char stub_bytes[];


int main(int argc, char **argv) {
	FILE *f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); u32 size = ftell(f); fseek(f, 0, SEEK_SET);
	u8 *rom = malloc(0x2000000); memset(rom, 0xFF, 0x2000000); fread(rom, 1, size, f); fclose(f);
	static u8 img[4872]; u32 stub = addons_stub_len();
	RunBuilder rb; rb_start(&rb, img + stub, sizeof img - stub - 4);
	if (argc > 4) { rb_value_begin(&rb); for (char *p = argv[4]; *p; p++) rb_char(&rb, *p); rb_value_end(&rb); }
	int runs = rb_finish(&rb);
	u32 first = rom[0] | rom[1] << 8 | rom[2] << 16 | (u32)rom[3] << 24;
	u32 code = rom[0xAC] | rom[0xAD] << 8 | rom[0xAE] << 16 | (u32)rom[0xAF] << 24;
	const char *why = 0;
	u32 from = addons_tail_from(size);
	AddonState st = {0};
	st.trim = addons_trim(size, rom + from, code, (argc>5?atoi(argv[5]):0x11), stub + runs + 4, &why);
	if (why) { printf("refused: %s\n", why); return 1; }
	st.code = code; st.image = img;
	st.image_len = addons_image(img, sizeof img, first, atoi(argv[3]), img + stub, runs);
	u32 end = size; if (st.trim + st.image_len > end) end = st.trim + st.image_len;
	for (u32 off = 0; off < end; off += 0x2000) addons_piece(&st, rom + off, off, 0x2000);
	printf("size %x trim %x image %x end %x irq words %d runs %d\n", size, st.trim, st.image_len, end, st.irq_words, runs);
	f = fopen(argv[2], "wb"); fwrite(rom, 1, (end + 0x3FFFF) & ~0x3FFFF, f); fclose(f);
	return 0;
}
