Host test for source/journal.c (the game table and save note journal), with a mock NOR
(programming only turns 1s into 0s; an erase sets all to 1) and power cuts at every step.

    cp ../../source/journal.c . && sed -i 's/#include <gba_base.h>/#include "stub\/gba_base.h"/' journal.c
    gcc -O1 -Wall -I . journal_test.c journal.c -o journal_test && ./journal_test
