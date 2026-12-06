#include <gba.h>
int main(void) {
	irqInit();
	irqEnable(IRQ_VBLANK);
	REG_DISPCNT = MODE_3 | BG2_ON;
	volatile u32 *frames = (u32 *)0x03006000, *snap = (u32 *)0x03006004;
	volatile u8 *target = (u8 *)0x02010000;
	*frames = 0;
	for (;;) {
		VBlankIntrWait();
		*snap = *target;
		*target = 0;
		(*frames)++;
		((u16 *)0x06000000)[(*frames) % (240 * 160)] = *snap == 0x42 ? 0x03E0 : 0x001F;
	}
}
