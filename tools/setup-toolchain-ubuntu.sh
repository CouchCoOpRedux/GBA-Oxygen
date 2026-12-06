#!/usr/bin/env bash
# Builds a devkitARM-compatible GBA toolchain on Ubuntu 24.04 without the devkitPro
# installer: Ubuntu's arm-none-eabi-gcc + newlib, and devkitPro's own sources from GitHub.
# Result: /opt/devkitpro with devkitARM/gba_rules, libgba and gbafix/bin2s.
set -euo pipefail
D=/opt/devkitpro
S=/opt/dkp-src
L=/usr/lib/arm-none-eabi/lib

apt-get install -y gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib
mkdir -p "$S" "$D/devkitARM" "$D/tools/bin"
cd "$S"
for r in devkitarm-rules devkitarm-crtls libgba gba-tools general-tools; do
  [ -d "$r" ] || git clone --depth 1 "https://github.com/devkitPro/$r"
done

# make rules
cp devkitarm-rules/{base_rules,base_tools,gba_rules} "$D/devkitARM/"

# GBA startup code, linker scripts and specs (ARM and Thumb multilibs)
arm-none-eabi-gcc -x assembler-with-cpp -marm   -c devkitarm-crtls/gba_crt0.s -o "$L/gba_crt0.o"
arm-none-eabi-gcc -x assembler-with-cpp -mthumb -c devkitarm-crtls/gba_crt0.s -o "$L/thumb/nofp/gba_crt0.o"
for d in "$L" "$L/thumb/nofp"; do cp devkitarm-crtls/gba_cart.ld devkitarm-crtls/gba_mb.ld "$d/"; done
for s in gba gba_mb; do
  sed -e 's/^%include <sync-none.specs>//' "devkitarm-crtls/$s.specs" > "$L/$s.specs"
  printf '\n*lib:\n--start-group -lc -lsysbase --end-group\n' >> "$L/$s.specs"
  cp "$L/$s.specs" "$L/thumb/nofp/"
done

# tiny stand-in for devkitARM's libsysbase (heap + stub syscalls)
mkdir -p sysbase
cat > sysbase/sysbase.c <<'EOF'
#include <sys/stat.h>
#include <errno.h>
#undef errno
extern int errno;
extern char __eheap_start[], __eheap_end[];
char *fake_heap_start = 0, *fake_heap_end = 0;
static char *heap_ptr;
void *_sbrk(int incr){
  if(!heap_ptr) heap_ptr = fake_heap_start ? fake_heap_start : __eheap_start;
  char *lim = fake_heap_end ? fake_heap_end : __eheap_end;
  if(heap_ptr + incr > lim){ errno = ENOMEM; return (void*)-1; }
  char *p = heap_ptr; heap_ptr += incr; return p;
}
int _write(int f,const char*b,int n){(void)f;(void)b;return n;}
int _read(int f,char*b,int n){(void)f;(void)b;(void)n;return 0;}
int _close(int f){(void)f;return -1;}
int _fstat(int f,struct stat*s){(void)f;s->st_mode=S_IFCHR;return 0;}
int _isatty(int f){(void)f;return 1;}
int _lseek(int f,int o,int w){(void)f;(void)o;(void)w;return 0;}
void _exit(int c){(void)c;for(;;);}
int _kill(int p,int s){(void)p;(void)s;errno=EINVAL;return -1;}
int _getpid(void){return 1;}
EOF
arm-none-eabi-gcc -marm   -mthumb-interwork -Os -c sysbase/sysbase.c -o sysbase/a.o && arm-none-eabi-ar rcs "$L/libsysbase.a" sysbase/a.o
arm-none-eabi-gcc -mthumb -mthumb-interwork -Os -c sysbase/sysbase.c -o sysbase/t.o && arm-none-eabi-ar rcs "$L/thumb/nofp/libsysbase.a" sysbase/t.o

# host tools
gcc -O2 -o "$D/tools/bin/gbafix" gba-tools/src/gbafix.c
gcc -O2 -DPACKAGE_STRING='"general-tools"' -o "$D/tools/bin/bin2s" general-tools/bin2s.c

# libgba (its console module needs devkitARM's newlib extensions, so it's left out)
cd libgba
for f in $(grep -rl iosupport src); do mv "$f" "$f.skip"; done
DEVKITPRO=$D DEVKITARM=$D/devkitARM make
DEVKITPRO=$D DEVKITARM=$D/devkitARM make install

echo "Done. export DEVKITPRO=$D DEVKITARM=$D/devkitARM"
