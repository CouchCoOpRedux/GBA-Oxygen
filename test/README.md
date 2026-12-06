# Tests

## journal (host)

Tests `source/journal.c`, which moves the game table and save note around their flash
sectors so the same spot isn't erased over and over. It uses a mock NOR (programming only
turns 1s into 0s; an erase sets everything to 1) and cuts the power at every step.

    cd test/journal
    cp ../../source/journal.c . && sed -i 's/#include <gba_base.h>/#include "stub\/gba_base.h"/' journal.c
    gcc -O1 -Wall -I . journal_test.c journal.c -o journal_test && ./journal_test

## addons (host)

`addons_host.c` and `irqtest.c` check the soft-reset / cheat add-on patching. See
`addons/README.txt`.

## Emulator builds

`-DSD_FAKE` builds read a FAT image appended to the ROM at 1 MB instead of the SD card, and
fake the NOR (`source/fake_nor.c`), so the whole menu runs in mGBA. Other `-DFAKE_*` flags
force rare cases for screenshots: `FAKE_NOROOM` (no room to install), `FAKE_NOSTART` (a game
that won't start), `FAKE_ASK` (the power-on save question), `FAKE_SURF` (a quick surface test).
