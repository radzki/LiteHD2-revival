#!/usr/bin/env bash
# build.sh <name> <base-address-hex> : inbox/<name>.c -> inbox/build/<name>.bin linked for that address
#
# The firmware keeps a hardware base address in register s6 ($22) at all times
# and its interrupt handlers use it, so our code must never change s6. clang
# cannot reserve a MIPS register, so the code is compiled to assembly and every
# use of $22 is renamed to $30 (fp, also callee-saved), one function at a time.
# A function that needs both s6 and fp makes the build fail.
set -e; cd "$(dirname "$0")"; mkdir -p build
PY=${INBOX_PY:-python3}
FLAGS="--target=mipsel-unknown-elf -march=mips32 -mabi=32 -msoft-float -mno-abicalls -fno-pic -G0
       -fomit-frame-pointer -ffreestanding -fno-builtin -nostdlib -Os -fno-zero-initialized-in-bss
       -fno-jump-tables -fno-common -ffunction-sections -Wall"
# INBOX_DEFS: extra -D options, e.g. -DXT_RELEASE; INBOX_OUT: output name (default: the source name)
OUT=${INBOX_OUT:-$1}
clang $FLAGS $INBOX_DEFS -S "$1.c" -o "build/$OUT.raw.s"
"$PY" - "build/$OUT.raw.s" "build/$OUT.s" <<'PYEOF'
import re, sys
src = open(sys.argv[1]).read()
S6, FP = r"\$(22|s6)\b", r"\$(30|fp|s8)\b"
out, renamed = [], 0
# clang brackets every function with .ent / .end; rename inside one function at a time
for part in re.split(r"(?m)^(?=\s*\.ent\s)", src):
    m = re.match(r"\s*\.ent\s+(\S+)", part)
    if m and re.search(S6, part):
        if re.search(FP, part):
            sys.exit("build: %s needs both s6 and fp; split it or mark its callees noinline" % m.group(1))
        part, n = re.subn(S6, "$30", part); renamed += n
    out.append(part)
open(sys.argv[2], "w").write("".join(out))
print("renamed %d uses of s6 to fp" % renamed)
PYEOF
clang $FLAGS -c "build/$OUT.s" -o "build/$OUT.o"
"$PY" link.py "$2" "build/$OUT.bin" "build/$OUT.o" | tee "build/$OUT.map"
"$PY" - "build/$OUT.bin" "$2" <<'PYEOF'
import sys
from capstone import *
d = open(sys.argv[1], "rb").read(); base = int(sys.argv[2], 16)
md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 | CS_MODE_LITTLE_ENDIAN)
bad = [(i.address, i.mnemonic, i.op_str) for i in md.disasm(d, base) if any(r in i.op_str for r in ("$s6", "$gp", "$k0", "$k1"))]
for a, m, o in bad[:10]: print("RESERVED REGISTER USED at 0x%08x: %s %s" % (a, m, o))
sys.exit(1 if bad else 0)
PYEOF
echo "register check passed (no s6/gp/k0/k1)"
