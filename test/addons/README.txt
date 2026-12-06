Add-on test (PC + mGBA), alpha 5

irqtest.c: a tiny libgba program. Each VBlank it copies the byte at 0x02010000 to
0x03006004 and clears it, and counts frames at 0x03006000.

addons_host.c: patches a ROM the way install.c does, using addons.c and the real
patch_stub.s bytes (objcopy -O binary -j .rodata.addon build/patch_stub.o, made into
stub_bytes[] with its symbol offsets). Build with -DADDONS_HOST.
  addons_host t.gba tp.gba 1 "10000,42"     reset on, cheat 0x42 -> 0x02010000

Results with the mGBA harness (hexd 0x03006000):
  patched:    0x42 every frame; L+R+Select -> 0; again -> 0x42; L+R+Start -> frame
              count back to 4 (restarted), cheat on again
  reset off:  L+R+Start does nothing
  unpatched:  never 0x42
