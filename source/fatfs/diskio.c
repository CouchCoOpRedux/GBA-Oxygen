/*
 * FatFs glue: the SD card through the Air's FPGA (cart.iwram.c).
 *
 * Read-ahead: a card command costs about 1 ms whether it moves 1 sector or 4
 * (Air Probe 1), and FatFs walks folders one sector at a time. So a one-sector
 * read fetches the 4 starting there and keeps them. There are 3 such windows,
 * so walking a folder and the FAT next to each other (small clusters) doesn't
 * keep throwing the folder's sectors away. A write drops any kept copy of the
 * sectors it touches.
 */
#include <string.h>
#include "ff.h"
#include "diskio.h"
int sd_read(unsigned long lba, unsigned long count, unsigned char *buf);
int sd_write(unsigned long lba, unsigned long count, const unsigned char *buf);

#define AHEAD 4   /* sectors per window: one card command */
#define WINDOWS 3
static unsigned short bounce[256 * 4] __attribute__((section(".sbss")));               /* 4 sectors, 2-byte aligned */
static unsigned short win_data[WINDOWS][256 * AHEAD] __attribute__((section(".sbss")));
static LBA_t win_lba[WINDOWS] = { (LBA_t)-1, (LBA_t)-1, (LBA_t)-1 };
static UINT win_n[WINDOWS];
static unsigned win_age[WINDOWS], age_now;

DSTATUS disk_status(BYTE pdrv) { return pdrv ? STA_NOINIT : 0; }
DSTATUS disk_initialize(BYTE pdrv) { return pdrv ? STA_NOINIT : 0; }

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count) {
	if (pdrv) return RES_PARERR;
	if (count == 1) {
		int w = -1, old = 0;
		for (int k = 0; k < WINDOWS; k++) {
			if (win_lba[k] != (LBA_t)-1 && sector >= win_lba[k] && sector < win_lba[k] + win_n[k]) w = k;
			if (win_age[k] < win_age[old]) old = k;
		}
		if (w < 0) {
			w = old;
			win_lba[w] = (LBA_t)-1;
			if (sd_read(sector, AHEAD, (unsigned char *)win_data[w])) {
				/* near the end of the card, or a bad read: just the one sector */
				if (sd_read(sector, 1, (unsigned char *)win_data[w])) return RES_ERROR;
				win_n[w] = 1;
			} else win_n[w] = AHEAD;
			win_lba[w] = sector;
		}
		win_age[w] = ++age_now;
		memcpy(buff, (const unsigned char *)win_data[w] + (sector - win_lba[w]) * 512, 512);
		return RES_OK;
	}
	if (((unsigned long)buff & 1) == 0) return sd_read(sector, count, buff) ? RES_ERROR : RES_OK;
	while (count) {   /* odd buffer address: go through the bounce buffer */
		UINT n = count > 4 ? 4 : count;
		if (sd_read(sector, n, (unsigned char *)bounce)) return RES_ERROR;
		memcpy(buff, bounce, n * 512);
		buff += n * 512; sector += n; count -= n;
	}
	return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count) {
	if (pdrv) return RES_PARERR;
	for (int k = 0; k < WINDOWS; k++)
		if (win_lba[k] != (LBA_t)-1 && sector < win_lba[k] + win_n[k] && sector + count > win_lba[k]) win_lba[k] = (LBA_t)-1;
	if (((unsigned long)buff & 1) == 0) return sd_write(sector, count, buff) ? RES_ERROR : RES_OK;
	while (count) {
		UINT n = count > 4 ? 4 : count;
		memcpy(bounce, buff, n * 512);
		if (sd_write(sector, n, (const unsigned char *)bounce)) return RES_ERROR;
		buff += n * 512; sector += n; count -= n;
	}
	return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff) {
	(void)buff;
	if (pdrv) return RES_PARERR;
	return cmd == CTRL_SYNC ? RES_OK : RES_PARERR;
}
