#!/usr/bin/env python3
"""
Make ezairkernel.bin the way the official Link_kernel_image.exe does:
the kernel program padded with zeros to exactly 1 MB, then the 1 MB image
region. The image region is copied from an official ezairkernel.bin you
supply (it holds the official menu's pictures and the cart firmware blob,
which this kernel never reads or flashes), so the file has the same shape
the cart's updater has always been given.

usage: link_kernel.py oxygen.gba official-ezairkernel.bin ezairkernel.bin
   or: link_kernel.py oxygen.gba image.bin ezairkernel.bin
       (image.bin from github.com/ezflash-team/air-kernel: the image half of the
       official kernel 1.06, for firmware 5 carts)
"""
import sys, hashlib, struct
gba_path, official_path, out_path = sys.argv[1:4]
gba = open(gba_path, 'rb').read()
off = open(official_path, 'rb').read()
assert len(gba) <= 0x100000, 'kernel program is over 1 MB'
if len(off) <= 0x110000:   # EZ-Flash's image.bin: the image half on its own
    image = off
else:                      # a whole official ezairkernel.bin
    assert len(off) > 0x100000, 'not an ezairkernel.bin'
    # the GBA header must be valid: the BIOS checks it when the cart boots its kernel
    assert gba[4:0xA0] == off[4:0xA0], 'boot logo differs from the official kernel'
    image = off[0x100000:]
assert ((-(sum(gba[0xA0:0xBD]) + 0x19)) & 0xFF) == gba[0xBD], 'header checksum is wrong'
# Never ship firmware-write code: the SPI write enable is refused outright.
# (Flash writes themselves are checked in the code: cart.iwram.c's info_write,
# nor_erase_block and nor_program each refuse any address outside the info sectors
# at 0x780000-0x7DFFFF and the game area from 8 MB up.)
def words(v):
    w = struct.pack('<I', v)
    return [i for i in range(0, len(gba) - 3, 4) if gba[i:i + 4] == w]
hits = words(0x09680000)
assert not hits, f'SPI write enable constant found in the kernel program at {hits[:3]}'
# the program must fit the GBA's memory (the linker doesn't check zero-filled sections)
import subprocess, os
elf = os.path.splitext(gba_path)[0] + '.elf'
if os.path.exists(elf):
    syms = {}
    for line in subprocess.run(['arm-none-eabi-nm', elf], capture_output=True, text=True).stdout.split('\n'):
        p = line.split()
        if len(p) == 3: syms[p[2]] = int(p[0], 16)
    assert syms['__end__'] <= 0x02040000, f"EWRAM overflows: ends at {syms['__end__']:#x}"
    assert syms.get('crash_trap') == 0x03000000, 'the crash trap must be at the start of IWRAM' 
    top = max(syms['__iwram_end__'], syms['__bss_end__'], syms['__data_end__'])   # code, zeroed and set data
    top = ((top + 15) & ~15) + 832                                                  # diag.c's restart record
    assert 0x03007F00 - top >= 4096, f"IWRAM leaves under 4 KB of stack: used up to {top:#x}"
    print(f"memory: EWRAM {0x02040000 - syms['__end__']} bytes free, IWRAM stack {0x03007F00 - top} bytes")
out = gba + b'\x00' * (0x100000 - len(gba)) + image
open(out_path, 'wb').write(out)
print(out_path, len(out), 'bytes, sha1', hashlib.sha1(out).hexdigest())
