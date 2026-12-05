#!/usr/bin/env bash
# build_tls.sh : inbox/tls.c + BearSSL -> inbox/build/tls.bin, linked for the freed Kartina block.
# GCC from third_party/toolchain: unlike clang it can reserve s6 ($22), which the firmware's interrupt code needs.
set -e; cd "$(dirname "$0")"; mkdir -p build/tlso
B=../third_party/bearssl; T=../third_party/toolchain/mips32el--musl--stable-2025.08-1/bin/mipsel-linux-
F="-march=mips32 -mabi=32 -msoft-float -mno-abicalls -fno-pic -G0 -mno-gpopt -ffixed-22 -ffreestanding -fno-builtin -fno-stack-protector
   -fno-tree-loop-distribute-patterns -Os -fomit-frame-pointer -ffunction-sections -fdata-sections -fno-common
   -DBR_USE_UNIX_TIME=0 -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_LE_UNALIGNED=0 -DBR_64=0
   -I$B/inc -I$B/src -w"
if [ ! -e build/tlso/.done ]; then
  for f in $B/src/*/*.c $B/src/settings.c; do ${T}gcc $F -c "$f" -o "build/tlso/$(basename "$f" .c).o"; done
  rm -f build/tlso/libbr.a; ${T}ar rcs build/tlso/libbr.a build/tlso/*.o; touch build/tlso/.done
fi
# the phone remote page, gzipped, as a C array (web_hook() in tls.c)
{ echo "static const unsigned char page_gz[] = {"; gzip -9nc ../web/remote.html | od -An -v -tu1 | sed 's/\([0-9]\+\)/\1,/g'; echo "};"; } > build/page.h
${T}gcc $F -Wall -c tls.c -o build/tls.o
${T}ld -T tls.ld --gc-sections -Map build/tls.map -o build/tls.elf build/tls.o build/tlso/libbr.a
${T}objcopy -O binary -j .text -j .rodata build/tls.elf build/tls.bin
${T}size build/tls.elf
# no instruction may touch s6, gp, k0 or k1
bad=$(${T}objdump -d build/tls.elf | grep -E '\b(s6|gp|k0|k1)\b' | grep -v -E '^\s*[0-9a-f]+:\s+[0-9a-f]+\s+(nop|\.word)' | head -5)
[ -z "$bad" ] && echo "register check passed (no s6/gp/k0/k1)" || { echo "REGISTER CHECK FAILED:"; echo "$bad"; exit 1; }
ls -l build/tls.bin | awk '{print "tls.bin", $5, "bytes"}'
