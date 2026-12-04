#!/usr/bin/env python3
"""link.py <base-address-hex> <out.bin> <in.o> : turn one MIPS32-LE relocatable
object (clang -target mipsel -fno-pic -mno-abicalls -G0) into a flat binary
meant to run at <base-address>. Sections are laid out .text, .rodata*, .data,
.bss (zero-filled, included). Handles R_MIPS_32, R_MIPS_26, R_MIPS_HI16,
R_MIPS_LO16. Undefined symbols are looked up in fw.sym (firmware functions).
The entry point must be the first function in the file.
Needs pyelftools. Prints the layout and the symbol addresses."""
import struct, sys
from elftools.elf.elffile import ELFFile

R_32, R_26, R_HI16, R_LO16 = 2, 4, 5, 6
base = int(sys.argv[1], 16)
elf = ELFFile(open(sys.argv[3], "rb"))
order = lambda n: (0 if n.startswith(".text") else 1 if n.startswith(".rodata") else 2 if n.startswith(".data") else 3)
secs = [s for s in elf.iter_sections() if s["sh_flags"] & 2 and s["sh_size"]          # SHF_ALLOC
        and s.name not in (".reginfo", ".MIPS.abiflags", ".pdr")]
secs.sort(key=lambda s: order(s.name))
addr, blob = {}, bytearray()
for s in secs:
    al = max(s["sh_addralign"], 4)
    blob += b"\0" * (-len(blob) % al)
    addr[s.name] = base + len(blob)
    blob += b"\0" * s["sh_size"] if s["sh_type"] == "SHT_NOBITS" else s.data()
    print("%-14s 0x%08x  %d bytes" % (s.name, addr[s.name], s["sh_size"]))
symtab = elf.get_section_by_name(".symtab")
import os
fwsym = {}
symfile = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fw.sym")
for line in open(symfile):
    line = line.split("#")[0].split()
    if len(line) == 2: fwsym[line[0]] = int(line[1], 16)
def symval(i):
    sym = symtab.get_symbol(i); shndx = sym["st_shndx"]
    if shndx == "SHN_ABS": return sym["st_value"]
    if shndx == "SHN_UNDEF":
        if sym.name in fwsym: return fwsym[sym.name]        # a firmware function
        sys.exit("undefined symbol: " + sym.name)
    return addr[elf.get_section(shndx).name] + sym["st_value"]
u32 = lambda o: struct.unpack_from("<I", blob, o)[0]
p32 = lambda o, v: struct.pack_into("<I", blob, o, v & 0xFFFFFFFF)
for rs in elf.iter_sections():
    if rs["sh_type"] != "SHT_REL": continue
    tgt = elf.get_section(rs["sh_info"])
    if tgt.name not in addr: continue
    off0 = addr[tgt.name] - base
    pending = []                      # HI16 relocations waiting for their LO16
    for r in rs.iter_relocations():
        o, t, S = off0 + r["r_offset"], r["r_info_type"], symval(r["r_info_sym"])
        w = u32(o)
        if t == R_32: p32(o, w + S)
        elif t == R_26:
            tgt_addr = ((w & 0x03FFFFFF) << 2) + S
            if (tgt_addr ^ (base + o + 4)) & 0xF0000000: sys.exit("jal target out of range")
            p32(o, (w & 0xFC000000) | ((tgt_addr >> 2) & 0x03FFFFFF))
        elif t == R_HI16: pending.append((o, S))
        elif t == R_LO16:
            lo = w & 0xFFFF; lo -= 0x10000 if lo & 0x8000 else 0
            for ho, hS in pending:
                hw = u32(ho); full = ((hw & 0xFFFF) << 16) + lo + hS
                p32(ho, (hw & 0xFFFF0000) | (((full + 0x8000) >> 16) & 0xFFFF))
            pending = []
            p32(o, (w & 0xFFFF0000) | ((lo + S) & 0xFFFF))
        else: sys.exit("unsupported relocation type %d in %s" % (t, rs.name))
    if pending: sys.exit("HI16 without LO16 in " + rs.name)
for i, sym in enumerate(symtab.iter_symbols()):
    if sym["st_info"]["type"] == "STT_FUNC": print("func %-18s 0x%08x" % (sym.name, symval(i)))
blob += b"\0" * (-len(blob) % 4)
open(sys.argv[2], "wb").write(blob)
print("wrote %s: %d bytes at 0x%08x-0x%08x" % (sys.argv[2], len(blob), base, base + len(blob)))
