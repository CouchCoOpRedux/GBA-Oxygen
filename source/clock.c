/*
 * Date and time for the tab bar corners.
 *
 * The EZ-Flash Air has a real-time clock behind the cart's GPIO port at
 * 0x080000C4, like the RTC in Pokemon Ruby/Sapphire carts. The read routine is
 * the official Air kernel's (ezflash-team/air-kernel, RTC.c, Apache-2.0).
 *
 * When no clock answers (an emulator without its RTC turned on, or the menu
 * running as a plain ROM) the values come back as nonsense, so the demo falls
 * back to a clock that starts at 11/23 09:41 and runs on the frame counter.
 * Settings > Date & time sets the RTC (same routine as the kernel's rtc_set),
 * or the demo clock when there is no RTC.
 */
#include "common.h"
#include <gba_systemcalls.h>

#define RTC_DATA   ((volatile u16 *)0x080000C4)
#define RTC_RW     ((volatile u16 *)0x080000C6)
#define RTC_ENABLE ((volatile u16 *)0x080000C8)
#define RTC_CMD_READ(x) (((x) << 1) | 0x61)
#define RTC_CMD_WRITE(x) (((x) << 1) | 0x60)

static void rtc_cmd(int v) {
	v <<= 1;
	for (int l = 7; l >= 0; l--) {
		u16 b = (v >> l) & 2;
		*RTC_DATA = b | 4; *RTC_DATA = b | 4; *RTC_DATA = b | 4; *RTC_DATA = b | 5;
	}
}

static int rtc_read(void) {
	int v = 0;
	for (int l = 0; l < 8; l++) {
		for (int j = 0; j < 5; j++) *RTC_DATA = 4;
		*RTC_DATA = 5;
		v |= (*RTC_DATA & 2) << l;
	}
	return v >> 1;
}

/* year, month, day, weekday, hour, minute, second, all BCD */
static void rtc_get(u8 *d) {
	u16 ws = WAITCNT; WAITCNT = 0;   /* the kernel's default cart timing */
	*RTC_ENABLE = 1;
	*RTC_DATA = 1; *RTC_RW = 7; *RTC_DATA = 1; *RTC_DATA = 5;
	rtc_cmd(RTC_CMD_READ(2));
	*RTC_RW = 5;
	for (int i = 0; i < 7; i++) d[i] = (u8)rtc_read();
	*RTC_ENABLE = 0;
	WAITCNT = ws;
}

static int to_bcd(int v) { return ((v / 10) << 4) | (v % 10); }

/* ---- writing the clock
   The official kernel's rtc_set leaves chip select on after the data; the Air's clock then
   doesn't keep it (alpha 1 and 2: 11/24/2026 read back as 04/04/2011). Ending the
   transaction (chip select off, as Pokemon's own clock code does) works: alpha 3's probe on
   the cart. The other ways stay as fallbacks, and each save is logged to
   SD:/OxygenUI/clock.txt. */
static int slow;   /* each pin write repeated this many extra times */
static void pin(u16 v) { *RTC_DATA = v; for (int i = 0; i < slow; i++) *RTC_DATA = v; }
static void w_byte(int v, int msb_first) {
	for (int k = 0; k < 8; k++) {
		int bit = msb_first ? (v >> (7 - k)) & 1 : (v >> k) & 1;
		u16 b = bit << 1;
		pin(b | 4); pin(b | 4); pin(b | 4); pin(b | 5);
	}
}
static void begin_tx(int cmd) {
	*RTC_ENABLE = 1;
	pin(1); pin(5); *RTC_RW = 7;
	w_byte(cmd, 1);
}
static void end_tx(int cs_low) {
	if (cs_low) { pin(1); pin(1); }   /* chip select off: the end of the transaction, as Pokemon's code does */
	*RTC_ENABLE = 0;
}

static int status_read(void) {
	u16 ws = WAITCNT; WAITCNT = 0;
	*RTC_ENABLE = 1;
	*RTC_DATA = 1; *RTC_RW = 7; *RTC_DATA = 1; *RTC_DATA = 5;
	rtc_cmd(RTC_CMD_READ(1));
	*RTC_RW = 5;
	int v = rtc_read();
	*RTC_DATA = 1; *RTC_DATA = 1;
	*RTC_ENABLE = 0;
	WAITCNT = ws;
	return v;
}

enum { M_KERNEL, M_END, M_GAMEMODE, M_24H, M_SLOW, M_RESET, M_COUNT };
static const char *const method_names[M_COUNT] = {
	"kernel (as alpha 2)", "kernel + end transaction", "RTC game mode while writing",
	"24-hour status first", "slower pin timing", "reset, 24-hour status, then write"
};
static void write_method(int m, const u8 *bcd7) {
	u16 ws = WAITCNT; WAITCNT = 0;
	slow = m == M_SLOW ? 6 : 0;
	if (m == M_RESET) { begin_tx(RTC_CMD_WRITE(0)); end_tx(1); }                  /* reset: 0x60 */
	if (m == M_24H || m == M_RESET) { begin_tx(RTC_CMD_WRITE(1)); w_byte(0x40, 0); end_tx(1); }   /* status: 24-hour */
	if (m == M_GAMEMODE) rtc_status(0);
	WAITCNT = 0;
	begin_tx(RTC_CMD_WRITE(2));
	for (int i = 0; i < 7; i++) w_byte(bcd7[i], 0);
	end_tx(m != M_KERNEL);
	if (m == M_GAMEMODE) rtc_status(1);
	slow = 0;
	WAITCNT = ws;
}

static char *hex2(char *p, int v) { const char *h = "0123456789ABCDEF"; *p++ = h[(v >> 4) & 15]; *p++ = h[v & 15]; return p; }
static char *put(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *bytes7(char *p, const u8 *d) { for (int i = 0; i < 7; i++) { if (i) *p++ = ' '; p = hex2(p, d[i]); } return p; }

static int bcd(int v) { return (v >> 4) * 10 + (v & 15); }
static int is_bcd(int v) { return (v & 15) < 10 && (v >> 4) < 10; }

static int has_rtc = -1;
static int c_year = 2026, c_mon = 11, c_day = 23, c_hour = 9, c_min = 41;
static int demo_year = 2026, demo_mon = 11, demo_day = 23, demo_base = 9 * 60 + 41;   /* minutes at tick 0 */
static u32 last_read = 0xFFFFFFFF;

/* Reads the clock about once a second; returns 1 when the minute changed. */
int clock_update(void) {
	if (last_read != 0xFFFFFFFF && tick - last_read < 60) return 0;
	last_read = tick;
	int mon, day, hour, min;
	if (has_rtc != 0) {
		u8 d[7];
		rtc_get(d);
		int ok = is_bcd(d[1]) && is_bcd(d[2]) && is_bcd(d[4] & 0x3F) && is_bcd(d[5]);
		mon = bcd(d[1]); day = bcd(d[2]); hour = bcd(d[4] & 0x3F); min = bcd(d[5]);
		if (ok) c_year = 2000 + bcd(d[0]);
		ok = ok && mon >= 1 && mon <= 12 && day >= 1 && day <= 31 && hour < 24 && min < 60;
		if (has_rtc < 0) has_rtc = ok;
		if (!ok) has_rtc = 0;
	}
	if (!has_rtc) {   /* demo clock */
		u32 m = demo_base + tick / 3600;
		mon = demo_mon; day = demo_day; hour = (m / 60) % 24; min = m % 60;
		c_year = demo_year;
	}
	int changed = mon != c_mon || day != c_day || hour != c_hour || min != c_min;
	c_mon = mon; c_day = day; c_hour = hour; c_min = min;
	return changed;
}

static char *two(char *p, int v, int pad) {
	if (v >= 10 || pad) *p++ = '0' + v / 10;
	*p++ = '0' + v % 10;
	return p;
}

void clock_date(char *s) { char *p = two(s, c_mon, 0); *p++ = '/'; p = two(p, c_day, 1); *p = 0; }
void clock_time(char *s) { char *p = two(s, c_hour, 1); *p++ = ':'; p = two(p, c_min, 1); *p = 0; }

void clock_get(int *mon, int *day, int *year, int *hour, int *min) {
	*mon = c_mon; *day = c_day; *year = c_year; *hour = c_hour; *min = c_min;
}

/* did the clock take it? (seconds and the weekday aren't checked) */
static int clock_matches(const u8 *d, u8 *r) {
	VBlankIntrWait(); VBlankIntrWait();
	rtc_get(r);
	return bcd(r[0]) == d[0] && bcd(r[1] & 0x1F) == d[1] && bcd(r[2] & 0x3F) == d[2] &&
	       bcd(r[4] & 0x3F) == d[4] && bcd(r[5] & 0x7F) == d[5];
}

static char clock_log[1536] __attribute__((section(".sbss")));
int clock_method = -1;   /* the write method that worked last, for the toast */
const char *clock_method_name(void) { return clock_method >= 0 ? method_names[clock_method] : ""; }

/* 0 set, 1 set by a later method, 2 the clock didn't take it, 3 no clock (demo clock set) */
int clock_set(int mon, int day, int year, int hour, int min) {
	int result = 3;
	clock_method = -1;
	if (has_rtc > 0) {
		/* weekday by Zeller's rule; the RTC wants 0 = Sunday */
		int y = year, m = mon;
		if (m < 3) { m += 12; y--; }
		int wd = (day + 13 * (m + 1) / 5 + y % 100 + (y % 100) / 4 + (y / 100) / 4 + 5 * (y / 100) + 6) % 7;
		u8 d[7] = { (u8)(year % 100), (u8)mon, (u8)day, (u8)wd, (u8)hour, (u8)min, 0 };
		u8 b[7], r[7];
		for (int i = 0; i < 7; i++) b[i] = to_bcd(d[i]);
		char *p = put(clock_log, "# Oxygen alpha 3: setting the clock\r\n# sent and read back: year month day weekday hour minute second (BCD)\r\n");
		rtc_get(r);
		p = put(p, "before:  "); p = bytes7(p, r); p = put(p, "  status "); p = hex2(p, status_read()); p = put(p, "\r\n");
		p = put(p, "sent:    "); p = bytes7(p, b); p = put(p, "\r\n");
		result = 2;
		for (int k = M_END; k < M_COUNT; k++) {   /* alpha 3 on the cart: "end transaction" works; the rest are fallbacks */
			write_method(k, b);
			int ok = clock_matches(d, r);
			p = put(p, ok ? "OK    " : "wrong "); p = put(p, "read: "); p = bytes7(p, r);
			p = put(p, "  status "); p = hex2(p, status_read());
			p = put(p, "  "); p = put(p, method_names[k]); p = put(p, "\r\n");
			if (ok) { result = k == M_END ? 0 : 1; clock_method = k; break; }
		}
		p = put(p, result == 2 ? "result: the clock didn't take any of them\r\n" : "result: set\r\n");
		store_put_text(HOME "/clock.txt", clock_log, p - clock_log);
	} else {
		demo_year = year; demo_mon = mon; demo_day = day;
		demo_base = (int)(hour * 60 + min) - (int)(tick / 3600);
		while (demo_base < 0) demo_base += 24 * 60;
	}
	last_read = 0xFFFFFFFF;
	clock_update();
	return result;
}
