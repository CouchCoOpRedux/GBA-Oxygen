"""Save types by game code, from the official Air kernel's saveMODE.h
(ezflash-team/air-kernel, Apache-2.0): its Check_saveMODE table, made compact
and sorted so the menu can binary-search it.
usage: savetypes.py path/to/saveMODE.h source/savetypes.c"""
import re, sys
src, out = sys.argv[1], sys.argv[2]
pairs = {}
for code, mode in re.findall(r'\{"(.{4})",\s*(0x[0-9A-Fa-f]+)\}', open(src, encoding='latin-1').read()):
    if code == 'FFFF':
        break
    pairs.setdefault(code, int(mode, 16))   # the kernel takes the first match
codes = sorted(pairs, key=lambda c: int.from_bytes(c.encode("latin-1"), "little"))
def le(c): return int.from_bytes(c.encode('latin-1'), 'little')
with open(out, 'w') as f:
    f.write('/* Save types by game code: the official Air kernel\'s saveMODE.h table\n'
            '   (ezflash-team/air-kernel, Apache-2.0), sorted. Made by tools/savetypes.py. */\n')
    f.write('#include <gba_base.h>\n#define SAVETYPE_COUNT %d\n' % len(codes))
    f.write('const u32 savetype_codes[%d] = {\n' % len(codes))
    for i in range(0, len(codes), 8):
        f.write('  ' + ','.join('0x%08X' % le(c) for c in codes[i:i + 8]) + ',\n')
    f.write('};\nconst u8 savetype_modes[%d] = {\n' % len(codes))
    for i in range(0, len(codes), 24):
        f.write('  ' + ','.join('0x%02X' % pairs[c] for c in codes[i:i + 24]) + ',\n')
    f.write('};\n')
    f.write('''/* the kernel's Check_saveMODE: 0x10 (no save) when the code isn't listed */
int savetype_lookup(const char *code) {
	u32 key = (u8)code[0] | (u8)code[1] << 8 | (u8)code[2] << 16 | (u32)(u8)code[3] << 24;
	int lo = 0, hi = SAVETYPE_COUNT - 1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		if (savetype_codes[mid] == key) return savetype_modes[mid];
		if (savetype_codes[mid] < key) lo = mid + 1; else hi = mid - 1;
	}
	return 0x10;
}
''')
print(len(codes), 'codes')
for c in ('AXVE', 'BPRE', 'BPEE', 'AMQE', 'BHTE', 'AXPE'):
    print(c, hex(pairs.get(c, 0x10)))
