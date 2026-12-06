#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "common.h"
int table_load(void *t); int table_save(const void *t); int savenote_read(u16 *n); int savenote_write(const u16 *n);
int savenote_clear(void); int journal_official(const void *t); int journal_official_ready(void);
extern int journal_tbl_erases, journal_sav_erases;
static u16 F[3][0x10000];
static int erases[3], ops, budget = -1, verbose = 0;
static jmp_buf cut;
static int si(u32 s) { return s == 0x780000 ? 0 : s == 0x7A0000 ? 1 : s == 0x7C0000 ? 2 : -1; }
void diag(const char *m, const char *s, int a, int b) { if (verbose) printf("  diag: %s %s %d %d\n", m, s ? s : "", a, b); }
void nor_read(u32 off, u16 *d, u32 n) { int k = si(off & ~0x1FFFFu); u32 o = (off & 0x1FFFF) / 2; for (u32 i = 0; i < n / 2; i++) d[i] = F[k][o + i]; }
int info_write_at(u32 sec, u32 off, const u16 *b, u32 n, int erase) {
	int k = si(sec); if (k < 0 || (erase && off) || off + n > 0x20000) return 3;
	if (erase) { if (budget >= 0 && ops++ >= budget) longjmp(cut, 1); memset(F[k], 0xFF, sizeof F[k]); erases[k]++; }
	for (u32 i = 0; i < n / 2; i++) {
		u16 *w = &F[k][off / 2 + i];
		if ((*w & b[i]) != b[i]) return 4;
		if (*w != b[i]) {
			if (budget >= 0 && ops++ >= budget) { if (rand() & 1) *w &= b[i] | (rand() & 0xFFFF); longjmp(cut, 1); }   /* cut mid-word sometimes */
			*w &= b[i];
		}
	}
	return 0;
}
static u16 T[0x1080], R[0x1080], N[0x100], M[0x100];
static void fill(u16 *t, int seed) { for (int i = 0; i < 0x1080; i++) t[i] = (u16)(seed * 7919 + i * 31); t[0] = 0x4100 + seed; }
int main(void) {
	memset(F, 0xFF, sizeof F);
	/* official-written start: a table at slot 0 */
	fill(T, 1); memcpy(F[1], T, sizeof T);
	if (table_load(R) != 0 || memcmp(R, T, sizeof T)) { puts("FAIL load official"); return 1; }
	/* 100 saves: always reads back the last; erases ~ 100/15 */
	for (int s = 2; s < 102; s++) {
		fill(T, s);
		if (table_save(T)) { printf("FAIL save %d\n", s); return 1; }
		int slot = table_load(R);
		if (memcmp(R, T, sizeof T)) { printf("FAIL readback %d slot %d\n", s, slot); return 1; }
		if (slot != 0 && F[1][0] != 0) { printf("FAIL slot0 not zeroed %d\n", s); return 1; }
		if (slot == 0 && memcmp(F[1], T, sizeof T)) { printf("FAIL slot0 official %d\n", s); return 1; }
	}
	printf("table: 100 saves, %d erases\n", erases[1]);
	/* power cut at every point of a save: after reboot, the old or the new table */
	int bad = 0, tried = 0, degraded = 0;
	for (int start = 0; start < 40; start++) for (int b = 0; b < 4400; b += 7) {
		memset(F[1], 0xFF, sizeof F[1]); fill(T, 500); memcpy(F[1], T, sizeof T); table_load(R);
		for (int s = 0; s < start; s++) { fill(T, 600 + s); table_save(T); }
		u16 old[0x1080]; memcpy(old, T, sizeof T);
		fill(T, 999);
		budget = b; ops = 0;
		if (!setjmp(cut)) { table_save(T); budget = -1; }
		budget = -1;
		table_load(R);   /* the reboot */
		tried++;
		if (memcmp(R, old, sizeof T) && memcmp(R, T, sizeof T)) {
			/* an erase cut before slot 0 was written: the official kernel's own risk */
			/* the wrap's erase, cut while slot 0 was being written: the start of the new table,
			   then blank (the official kernel's risk on every write; here 1 write in 15) */
			int j = 0; while (j < 0x1080 && R[j] == T[j]) j++;
			int k = j + 1; while (k < 0x1080 && R[k] == 0xFFFF) k++;
			if (k < 0x1080 || (start + 1) % 15 != 0) { bad++; if (bad < 5) printf("FAIL cut: start %d budget %d\n", start, b); }
			else degraded++;
		}
		/* and it keeps working after the cut */
		fill(T, 1234); if (table_save(T) || (table_load(R), memcmp(R, T, sizeof T))) { bad++; if (bad < 5) printf("FAIL after cut %d %d\n", start, b); }
	}
	printf("table: power cuts tried %d, bad %d, cut during the wrap's erase (start of the list kept) %d\n", tried, bad, degraded);
	/* save notes: 1000 play sessions */
	memset(F[0], 0xFF, sizeof F[0]);
	for (int s = 0; s < 1000; s++) {
		memset(N, 0, sizeof N); N[0] = 0x11; N[1] = s & 0xFF; N[2] = s;
		if (savenote_write(N)) { printf("FAIL note write %d\n", s); return 1; }
		if (!savenote_read(M) || memcmp(M, N, sizeof N)) { printf("FAIL note read %d\n", s); return 1; }
		if (savenote_clear() || savenote_read(M)) { printf("FAIL note clear %d\n", s); return 1; }
	}
	printf("save notes: 1000 sessions, %d erases (official: 2000)\n", erases[0]);
	/* power cut at every point of a note write and of a clear */
	int nbad = 0, ntried = 0;
	for (int pre = 0; pre < 260; pre += 3) for (int b = 0; b < 600; b += 5) {
		memset(F[0], 0xFF, sizeof F[0]);
		for (int s = 0; s < pre; s++) { memset(N, 0, sizeof N); N[0] = 0x11; N[2] = s; savenote_write(N); savenote_clear(); }
		memset(N, 0, sizeof N); N[0] = 0x11; for (int i = 1; i < 0x100; i++) N[i] = (u16)(i * 77 + 5);
		int phase = b & 1;   /* 0: cut the write; 1: cut the clear after a write */
		if (phase) savenote_write(N);
		budget = b / 2; ops = 0;
		if (!setjmp(cut)) { if (phase) savenote_clear(); else savenote_write(N); }
		budget = -1;
		int have = savenote_read(M);   /* the reboot */
		ntried++;
		if (have && memcmp(M, N, sizeof N)) { nbad++; if (nbad < 5) printf("FAIL note cut: pre %d b %d phase %d\n", pre, b, phase); }
		if (savenote_clear() || savenote_read(M)) { nbad++; if (nbad < 5) printf("FAIL note after cut\n"); }
		memset(N, 0, sizeof N); N[0] = 0x11; N[2] = 4321;
		if (savenote_write(N) || !savenote_read(M) || M[2] != 4321) { nbad++; if (nbad < 5) printf("FAIL note write after cut %d %d\n", pre, b); }
	}
	printf("save notes: power cuts tried %d, bad %d (a note found is always whole)\n", ntried, nbad);
	bad += nbad;
	/* official kernel writes its own note (erase + slot 0), then ours */
	memset(F[0], 0xFF, sizeof F[0]); memset(N, 0, sizeof N); N[0] = 0x11; N[2] = 77; memcpy(F[0], N, sizeof N);
	if (!savenote_read(M) || M[2] != 77) { puts("FAIL official note"); return 1; }
	savenote_clear(); memset(N, 0, sizeof N); N[0] = 0x11; N[2] = 78; savenote_write(N);
	if (!savenote_read(M) || M[2] != 78) { puts("FAIL note after official"); return 1; }
	/* back to official layout */
	fill(T, 4242); table_save(T); table_save(T);
	if (journal_official(T)) { puts("FAIL official"); return 1; }
	if (memcmp(F[1], T, sizeof T) || F[0][0] != 0x11 || F[0][2] != 78 || !journal_official_ready()) { puts("FAIL official layout"); return 1; }
	puts("official layout: ok");
	return bad != 0;
}
