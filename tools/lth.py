#!/usr/bin/env python3
"""lth.py - unpack / verify / repack Sunplus SPHE1506 ".LTH" SPI-NOR images
(Tocomsat Duplo Lite HD2, eCos, MIPS32 LE).

  lth.py verify <image>            recompute every known checksum/length field
  lth.py unpack <image> <dir>      split into regions + manifest.json
  lth.py pack   <dir> <image> [--recompress NAME[,NAME..]]
  lth.py usb    <image> <rom.bin>  add the whole-file CRC the loader's USB
                                   upgrade wants (file goes to recovery/rom.bin)

Layout and algorithms are documented in FORMAT.md next to this file.
Run with `python3 -I`.  Nothing from the firmware is ever executed.
"""
import sys, os, json, struct, zlib, lzma, hashlib

IMAGE_SIZE = 0x1000000
TABLE_A = 0x10000            # first module table (loader); chained via hdr[0x0c]
ENTRY_SZ = 0x1C
TABLE_HDR_SZ = 0x10
MAIN_HDR_BLOCK_ALIGN = 0x1000

# ----------------------------------------------------------------- checksums
_REV = bytes(int(f'{i:08b}'[::-1], 2) for i in range(256))


def _r32(x):
    return int(f'{x:032b}'[::-1], 2)


def crc_mpeg2(data):
    """CRC-32/MPEG-2: poly 04C11DB7, init FFFFFFFF, MSB first, no final xor.
    (loader 0x8170180c, table at 0x81701a68)"""
    c = zlib.crc32(bytes(data).translate(_REV), 0) ^ 0xFFFFFFFF
    return _r32(c)


def crc_mod(data):
    """Module-table 'CRC32' column: reflected CRC-32 (poly EDB88320),
    init 0, no final xor, over the UNCOMPRESSED module."""
    return zlib.crc32(bytes(data), 0xFFFFFFFF) ^ 0xFFFFFFFF


def sha(b):
    return hashlib.sha256(b).hexdigest()


def u16(b, o):
    return struct.unpack_from('<H', b, o)[0]


def u32(b, o):
    return struct.unpack_from('<I', b, o)[0]


def p32(b, o, v):
    struct.pack_into('<I', b, o, v & 0xFFFFFFFF)


def align(x, a):
    return (x + a - 1) & ~(a - 1)


# ---------------------------------------------------------------------- LZMA
def lzma_unpack(blob):
    """Decode an LZMA-alone blob the way the firmware does: props from the
    5-byte header, output length from the 8-byte size field, trailing input
    (e.g. an end marker) ignored."""
    props, dict_size = blob[0], u32(blob, 1)
    size = struct.unpack_from('<Q', blob, 5)[0]
    if props >= 225:
        raise ValueError('bad LZMA props byte')
    pb, rem = divmod(props, 45)
    lp, lc = divmod(rem, 9)
    f = [{'id': lzma.FILTER_LZMA1, 'dict_size': max(dict_size, 4096),
          'lc': lc, 'lp': lp, 'pb': pb}]
    d = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=f)
    out = d.decompress(blob[13:], max_length=size)
    if len(out) != size:
        raise ValueError('LZMA stream short: %d != %d' % (len(out), size))
    return out


def lzma_pack(data):
    """LZMA-alone, lc=3 lp=0 pb=2, dict 8 MiB (as stock), with the exact
    uncompressed size written in the header.  liblzma always appends an
    end-of-payload marker; the firmware decoder stops at the header size and
    never reads it.

    The big GUI module is very repetitive and the result swings by several
    hundred KiB with the match-finder settings, while its flash slot has
    little room. So a few encoder settings are tried and the smallest output
    kept; they only change the encoder's search, not what the decoder needs."""
    from concurrent.futures import ThreadPoolExecutor
    base = {'id': lzma.FILTER_LZMA1, 'preset': 9 | lzma.PRESET_EXTREME,
            'dict_size': 0x800000, 'lc': 3, 'lp': 0, 'pb': 2}
    tries = [dict(nice_len=273, depth=1000)]
    if len(data) > 0x800000:
        tries += [dict(nice_len=273, depth=200, mf=lzma.MF_BT2), dict(nice_len=272, depth=200),
                  dict(nice_len=273, depth=300), dict(nice_len=273, depth=100)]

    def one(extra):
        return lzma.compress(data, lzma.FORMAT_ALONE, filters=[dict(base, **extra)])
    with ThreadPoolExecutor(len(tries)) as ex:
        out = bytearray(min(ex.map(one, tries), key=len))
    assert out[:5] == bytes.fromhex('5d00008000')
    struct.pack_into('<Q', out, 5, len(data))
    alt = lzma_pack_7z(data)
    if alt and len(alt) < len(out) and lzma_unpack(alt) == data:
        return alt
    return bytes(out)


def lzma_pack_7z(data):
    """The same stream format from 7-Zip's encoder, when the `7z` program is
    installed (None otherwise). It packs the kernel module about 0.2 %
    smaller than liblzma, which is what lets a changed module 0 fit its flash
    slot. The packed stream is cut out of a one-file .7z archive (it sits
    between the 32-byte start header and the end header) and given the
    LZMA-alone header the firmware expects."""
    import shutil, subprocess, tempfile
    exe = shutil.which('7z') or shutil.which('7za') or shutil.which('7zz')
    if not exe:
        return None
    with tempfile.TemporaryDirectory() as d:
        src, arc = os.path.join(d, 'm.bin'), os.path.join(d, 'm.7z')
        with open(src, 'wb') as f:
            f.write(data)
        r = subprocess.run([exe, 'a', '-bd', '-y', arc, src, '-mx=9',
                            '-m0=lzma:d=8m:fb=273:mc=10000:lc=3:lp=0:pb=2:mf=bt4'],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode or not os.path.exists(arc):
            return None
        with open(arc, 'rb') as f:
            a = f.read()
    if a[:6] != b"7z\xbc\xaf\x27\x1c":
        return None
    packed = struct.unpack_from('<Q', a, 12)[0]
    return bytes.fromhex('5d00008000') + struct.pack('<Q', len(data)) + a[32:32 + packed]


# ------------------------------------------------------ USB upgrade file CRC
USB_MAGIC_OFF, USB_MAGIC = 0xF80000, 0xB019DE27
USB_CRC_OFF = 0xF83000


def usb_crc(img):
    """Whole-file CRC the loader's USB upgrade demands (box loader 4.13.1,
    state 4 at 0x817047b4): CRC-32/MPEG-2 over the file with the stored word
    at 0xF83000 taken as FFFFFFFF."""
    b = bytearray(img)
    p32(b, USB_CRC_OFF, 0xFFFFFFFF)
    return crc_mpeg2(b)


def make_usb(img):
    """Image -> content for `recovery/rom.bin` on a FAT stick."""
    if len(img) != IMAGE_SIZE:
        raise ValueError('need the full 16 MiB image')
    if u32(img, USB_MAGIC_OFF) != USB_MAGIC:
        raise ValueError('magic at 0xF80000 is missing; the loader would refuse the file')
    b = bytearray(img)
    p32(b, USB_CRC_OFF, usb_crc(img))
    return bytes(b)


# ------------------------------------------------------------------- parsing
def parse_table(img, off):
    """Module table: 16-byte header {word0, version, flags, next_table},
    then 28-byte entries {lma, lma_size, vma, vma_size, attr, key, crc32}.
    The first entry whose attr has bit31 clear terminates the table
    (loader 0x81703350 / 0x81702f90)."""
    hdr = dict(zip(('word0', 'version', 'flags', 'next_table'),
                   struct.unpack_from('<4I', img, off)))
    entries = []
    o = off + TABLE_HDR_SZ
    while True:
        e = dict(zip(('lma', 'lma_size', 'vma', 'vma_size', 'attr', 'key', 'crc32'),
                     struct.unpack_from('<7I', img, o)))
        e['index'] = len(entries)
        e['entry_off'] = o
        entries.append(e)
        if not e['attr'] & 0x80000000:
            break
        o += ENTRY_SZ
        if len(entries) > 200:
            raise ValueError('unterminated module table at 0x%x' % off)
    return hdr, entries


def table_chain(img):
    offs = [TABLE_A]
    while True:
        nxt = u32(img, offs[-1] + 0xC)
        if nxt == 0:
            return offs
        if nxt <= offs[-1] or nxt >= len(img):
            raise ValueError('bad next_table 0x%x' % nxt)
        offs.append(nxt)


def last_module(entries):
    """entry with the highest lma among the scanned ones (as the firmware does)"""
    best = None
    for e in entries:
        if e['lma'] != 0xFFFFFFFF and (best is None or e['lma'] > best['lma']):
            best = e
    return best


LOADER_HDR_FIELDS = [  # (name, offset, fmt)  -- getters at loader 0x81704478, ids 0x201..0x21d
    ('magic', 0x00, '6s'), ('main_ver', 0x06, 'H'), ('sub_ver', 0x08, 'H'),
    ('app_ver', 0x0A, 'H'), ('bootloader_type', 0x0C, 'H'),
    ('crc32', 0x0E, 'I'), ('length', 0x12, 'I'), ('date', 0x16, '7s'),
    ('oui', 0x1D, '3s'), ('sw_model', 0x20, 'H'), ('hw_ver', 0x22, 'H'),
    ('f24', 0x24, 'H'), ('hw_bits', 0x26, 'B'), ('hw27', 0x27, '4s'),
    ('key2b', 0x2B, '8s'), ('ota_main_addr', 0x33, 'I'), ('ota_main_flag', 0x37, 'B'),
    ('ota_info_addr', 0x38, 'I'), ('ota_info_flag', 0x3C, 'B'),
    ('main_hdr_backup_addr', 0x3D, 'I'), ('main_hdr_backup_flag', 0x41, 'H'),
    ('private_start', 0x43, 'I'), ('private_size_k', 0x47, 'H'),
    ('dual_loader', 0x49, 'B'), ('upgrade_flag', 0x4A, 'H'),
    ('f4c', 0x4C, 'I'), ('f50', 0x50, 'B'),
]
MAIN_HDR_FIELDS = [    # getters at loader 0x81704478, ids 0x101..0x128
    ('magic', 0x00, '6s'), ('bootloader_size_4k', 0x06, 'H'),
    ('crc32', 0x08, 'I'), ('file_len', 0x0C, 'I'), ('date', 0x10, '7s'),
    ('oui', 0x17, '3s'), ('sw_model', 0x1A, 'H'), ('sw_version', 0x1C, 'H'),
    ('hw_ver', 0x1E, 'H'), ('f20', 0x20, 'H'),
    ('defdb_start', 0x22, 'I'), ('defdb_size_k', 0x26, 'H'), ('f28', 0x28, 'H'),
    ('logo_start', 0x2A, 'I'), ('logo_size_k', 0x2E, 'H'),
    ('ui_start', 0x30, 'I'), ('ui_size_k', 0x34, 'H'),
    ('font_start', 0x36, 'I'), ('font_size_k', 0x3A, 'H'),
    ('browser_start', 0x3C, 'I'), ('browser_size_k', 0x40, 'H'),
    ('obj_start', 0x42, 'I'), ('f46', 0x46, 'I'),
    ('space_to_obj', 0x4A, 'I'), ('f4e', 0x4E, 'I'),
    ('erase_db_sys_flag', 0x57, 'B'),
    ('db_start', 0x58, 'I'), ('db_size_k', 0x5C, 'H'),
    ('sys_start', 0x5E, 'I'), ('sys_size_k', 0x62, 'H'),
    ('header_crc32', 0xFC, 'I'),
]
SEG_HDR_FIELDS = [     # 0x20-byte segment header (DEFDB, and USB "APP_00"/"LOADER" files)
    ('magic', 0x00, '6s'), ('f06', 0x06, '3s'), ('oui', 0x09, '3s'),
    ('sw_model', 0x0C, 'H'), ('version', 0x0E, 'H'), ('year', 0x10, 'H'),
    ('month', 0x12, 'B'), ('day', 0x13, 'B'), ('uncompressed_len', 0x14, 'I'),
    ('length', 0x18, 'I'), ('crc32', 0x1C, 'I'),
]


def parse_fields(buf, off, fields):
    d = {}
    for name, o, fmt in fields:
        v = struct.unpack_from('<' + fmt, buf, off + o)[0]
        d[name] = v.hex() if isinstance(v, bytes) else v
    for k in ('magic',):
        if k in d:
            d[k + '_ascii'] = bytes.fromhex(d[k]).decode('latin1').rstrip('\0')
    return d


class Layout:
    def __init__(self, img):
        self.img = img
        chain = table_chain(img)
        if len(chain) != 2:
            raise ValueError('expected 2 chained module tables, got %r' % chain)
        self.ta, self.tb = chain
        self.ha, self.ea = parse_table(img, self.ta)
        self.hb, self.eb = parse_table(img, self.tb)
        # LOADER header: 4-aligned end of the highest module of table A
        lm = last_module(self.ea)
        self.loader_end = lm['lma'] + lm['lma_size']
        self.loader_hdr = align(self.loader_end, 4)
        if img[self.loader_hdr:self.loader_hdr + 6] != b'LOADER':
            raise ValueError('LOADER header not found at 0x%x' % self.loader_hdr)
        self.lh = parse_fields(img, self.loader_hdr, LOADER_HDR_FIELDS)
        # main header: lma of the terminating (highest) entry of table B
        self.term = self.eb[-1]
        self.main_hdr = last_module(self.eb)['lma']
        if img[self.main_hdr:self.main_hdr + 6] != b'SPHE15':
            raise ValueError('SPHE15 header not found at 0x%x' % self.main_hdr)
        self.mh = parse_fields(img, self.main_hdr, MAIN_HDR_FIELDS)
        self.boot_size = self.mh['bootloader_size_4k'] << 12
        self.defdb = self.mh['defdb_start']
        self.dh = None
        if img[self.defdb:self.defdb + 5] == b'DEFDB':
            self.dh = parse_fields(img, self.defdb, SEG_HDR_FIELDS)

    def modules(self):
        out = []
        for tname, ents in (('loader', self.ea), ('main', self.eb)):
            for e in ents:
                if e['attr'] & 0x80000000 and e['lma'] and e['lma_size']:
                    out.append((tname, e))
        return out


COMP = {0: 'raw', 1: 'sp-hwgzip', 2: 'lzma'}


# -------------------------------------------------------------------- verify
def verify(img, quiet=False):
    """Recompute every understood checksum/length from the image's own bytes.
    Returns list of (name, stored, computed, ok)."""
    L = Layout(img)
    res = []

    def chk(name, stored, calc):
        res.append((name, stored, calc, stored == calc))

    # LOADER header (checked on USB/OTA upgrade files by loader 0x81707094)
    chk('loader.length', L.lh['length'], L.loader_end - L.ta)
    chk('loader.crc32  mpeg2(img[0x%x:0x%x])' % (L.ta, L.ta + L.lh['length']),
        L.lh['crc32'], crc_mpeg2(img[L.ta:L.ta + L.lh['length']]))
    for tname, e in L.modules():
        kind = COMP[e['attr'] & 3]
        blob = img[e['lma']:e['lma'] + e['lma_size']]
        nm = '%s.module%d' % (tname, e['index'])
        if kind == 'lzma':
            if e['vma_size'] == e['lma_size']:
                # newer builds (box firmware 1.80): the kernel entry keeps the
                # compressed size in vma_size
                res.append((nm + '.vma_size holds the compressed size (newer build)',
                            e['vma_size'], None, None))
            else:
                chk(nm + '.lzma_hdr_size==vma_size', e['vma_size'],
                    struct.unpack_from('<Q', blob, 5)[0])
            data = lzma_unpack(blob)
            chk(nm + '.crc32  crc32_init0(uncompressed)', e['crc32'], crc_mod(data))
        elif kind == 'raw' and e['crc32'] == 0:
            res.append((nm + '.crc32  (raw module without a CRC)', 0, None, None))
        elif kind == 'raw':
            chk(nm + '.crc32  crc32_init0(data)', e['crc32'], crc_mod(blob))
        else:
            res.append((nm + '.crc32  (SP/HWGZIP payload: cannot decompress, not checked)',
                        e['crc32'], None, None))
    chk('main.terminator.lma == align(end of last module, 0x1000)', L.main_hdr,
        align(max(e['lma'] + e['lma_size'] for t, e in L.modules() if t == 'main'),
              MAIN_HDR_BLOCK_ALIGN))
    chk('main.file_len == hdr_off - table_off', L.mh['file_len'], L.main_hdr - L.tb)
    chk('main.crc32  mpeg2(img[0x%x:0x%x])' % (L.tb, L.main_hdr), L.mh['crc32'],
        crc_mpeg2(img[L.tb:L.main_hdr]))
    chk('main.header_crc32  mpeg2(hdr[0:0xfc])', L.mh['header_crc32'],
        crc_mpeg2(img[L.main_hdr:L.main_hdr + 0xFC]))
    chk('main.space_to_obj == obj_start - hdr_off', L.mh['space_to_obj'],
        (L.mh['obj_start'] - L.main_hdr) & 0xFFFFFFFF)
    chk('main.bootloader_size == table_off', L.boot_size, L.tb)
    if L.dh:
        z = img[L.defdb + 0x20:L.defdb + 0x20 + L.dh['length']]
        chk('defdb.crc32  mpeg2(payload)', L.dh['crc32'], crc_mpeg2(z))
        chk('defdb.uncompressed_len', L.dh['uncompressed_len'], len(zlib.decompress(z)))
    if len(img) == IMAGE_SIZE and u32(img, USB_MAGIC_OFF) == USB_MAGIC:
        ok = u32(img, USB_CRC_OFF) == usb_crc(img)
        res.append(('usb_file.crc32 @0xF83000 %s (needed only in recovery/rom.bin; '
                    'a flash dump of a used box differs)' % ('matches' if ok else 'differs'),
                    u32(img, USB_CRC_OFF), None, None))
    for w, off in (('loader.table.word0', L.ta), ('main.table.word0', L.tb)):
        res.append((w + '  (algorithm unknown, not checked)', u32(img, off), None, None))
    if not quiet:
        for name, st, ca, ok in res:
            tag = {True: 'OK  ', False: 'FAIL', None: '----'}[ok]
            print('%s %-62s stored=%08x%s' % (tag, name, st,
                  '' if ca is None else ' computed=%08x' % ca))
    return res


# -------------------------------------------------------------------- unpack
def unpack(img, outdir):
    if len(img) != IMAGE_SIZE:
        print('warning: image is %d bytes, expected %d' % (len(img), IMAGE_SIZE))
    L = Layout(img)
    os.makedirs(outdir, exist_ok=True)
    regions = []          # (off, size, name, kind, extra)

    def add(off, size, name, kind, **extra):
        regions.append(dict(offset=off, size=size, file=name, kind=kind, **extra))

    add(0, L.ta, 'boot_00000000.bin', 'raw',
        note='zeroBoot + second boot + stage-3 module loader (XIP at 0x98000000)')
    add(L.ta, min(e['lma'] for t, e in L.modules() if t == 'loader') - L.ta,
        'loader_table.bin', 'table', table='loader')
    add(L.tb, min(e['lma'] for t, e in L.modules() if t == 'main') - L.tb,
        'main_table.bin', 'table', table='main')
    for tname, e in L.modules():
        kind = COMP[e['attr'] & 3]
        base = '%s_m%d' % (tname, e['index'])
        blob = img[e['lma']:e['lma'] + e['lma_size']]
        extra = dict(table=tname, index=e['index'], compression=kind,
                     packed_sha256=sha(blob),
                     vma_size_is_packed=bool(kind == 'lzma' and e['vma_size'] == e['lma_size']))
        if kind == 'lzma':
            data = lzma_unpack(blob)
            with open(os.path.join(outdir, base + '.bin'), 'wb') as f:
                f.write(data)
            extra.update(unpacked_file=base + '.bin', unpacked_sha256=sha(data),
                         load_address='0x%08x' % e['vma'])
            add(e['lma'], e['lma_size'], base + '.lzma', 'module', **extra)
        else:
            add(e['lma'], e['lma_size'], base + ('.sp' if kind != 'raw' else '.raw'),
                'module', **extra)
    add(L.loader_hdr, 0x80, 'loader_header.bin', 'loader_header')
    hdr_block = L.term['lma_size']
    if L.main_hdr < L.defdb < L.main_hdr + hdr_block:
        hdr_block = L.defdb - L.main_hdr     # newer builds: the size spans later regions
    add(L.main_hdr, hdr_block, 'main_header_block.bin', 'main_header_block',
        note='SPHE15 header (0x100) + upgrade-URL block; relocates with module growth')
    if L.dh:
        add(L.defdb, 0x20 + L.dh['length'], 'defdb.bin', 'defdb',
            note='0x20 segment header + zlib stream')
    # everything else that is not 0xFF is kept verbatim
    regions.sort(key=lambda r: r['offset'])
    known = [(r['offset'], r['offset'] + r['size']) for r in regions]
    pos = 0
    gaps = []
    for a, b in known + [(len(img), len(img))]:
        if a < pos:
            raise ValueError('overlapping regions at 0x%x' % a)
        if a > pos:
            gaps.append((pos, a))
        pos = b
    for a, b in gaps:
        i = a
        while i < b:
            if img[i] == 0xFF:
                i += 1
                continue
            j = i
            last = i
            while j < b and j - last < 0x100:      # merge runs split by <256 FFs
                if img[j] != 0xFF:
                    last = j
                j += 1
            add(i, last + 1 - i, 'raw_%08x.bin' % i, 'raw')
            i = last + 1
    regions.sort(key=lambda r: r['offset'])
    for r in regions:
        with open(os.path.join(outdir, r['file']), 'wb') as f:
            f.write(img[r['offset']:r['offset'] + r['size']])
        r['offset_hex'] = '0x%08x' % r['offset']
    man = dict(
        format='sunplus-sphe1506-lth', image_size=len(img), fill='ff',
        image_sha256=sha(img),
        loader_table=dict(offset=L.ta, header=L.ha, entries=L.ea),
        main_table=dict(offset=L.tb, header=L.hb, entries=L.eb),
        loader_header=dict(offset=L.loader_hdr, fields=L.lh),
        main_header=dict(offset=L.main_hdr, fields=L.mh),
        defdb_header=dict(offset=L.defdb, fields=L.dh),
        regions=regions,
        notes='pack re-uses *.lzma when the matching *.bin is unchanged; edit the '
              '*.bin to modify a module. Header/table values shown here are '
              'informational: pack patches the raw region files.')
    with open(os.path.join(outdir, 'manifest.json'), 'w') as f:
        json.dump(man, f, indent=1)
    print('unpacked %d regions to %s' % (len(regions), outdir))


# ---------------------------------------------------------------------- pack
def pack(indir, outpath, recompress=()):
    with open(os.path.join(indir, 'manifest.json')) as f:
        man = json.load(f)

    def rd(name):
        with open(os.path.join(indir, name), 'rb') as f:
            return f.read()

    img = bytearray(b'\xff' * man['image_size'])
    regs = man['regions']
    used = []             # (start, end, name) for overlap checks

    def place(off, data, name):
        end = off + len(data)
        if end > len(img):
            raise ValueError('%s does not fit in the image' % name)
        for a, b, n in used:
            if off < b and a < end:
                raise ValueError('%s [0x%x,0x%x) overlaps %s [0x%x,0x%x)'
                                 % (name, off, end, n, a, b))
        used.append((off, end, name))
        img[off:end] = data

    by_kind = {}
    for r in regs:
        by_kind.setdefault(r['kind'], []).append(r)
    for r in by_kind.get('raw', []) + by_kind.get('table', []):
        place(r['offset'], rd(r['file']), r['file'])

    tab_off = {'loader': man['loader_table']['offset'], 'main': man['main_table']['offset']}
    mod_end = {'loader': 0, 'main': 0}
    changed = []
    for r in by_kind['module']:
        blob = rd(r['file'])
        eoff = tab_off[r['table']] + TABLE_HDR_SZ + r['index'] * ENTRY_SZ
        name = r['file'].rsplit('.', 1)[0]
        if r['compression'] == 'lzma':
            data = rd(r['unpacked_file'])
            if sha(data) != r['unpacked_sha256'] or name in recompress:
                blob = lzma_pack(data)
                assert lzma_unpack(blob) == data
                changed.append(name)
                print('%s: recompressed %d -> %d bytes (was %d)'
                      % (name, len(data), len(blob), r['size']))
            p32(img, eoff + 0x04, len(blob))
            p32(img, eoff + 0x0C, len(blob) if r.get('vma_size_is_packed') else len(data))
            p32(img, eoff + 0x18, crc_mod(data))
        elif sha(blob) != r['packed_sha256']:
            raise ValueError('%s: %s payloads cannot be rebuilt' % (name, r['compression']))
        place(r['offset'], blob, r['file'])
        mod_end[r['table']] = max(mod_end[r['table']], r['offset'] + len(blob))

    # ---- LOADER header: 4-aligned after the last loader module
    lh = bytearray(rd(by_kind['loader_header'][0]['file']))
    ta = tab_off['loader']
    lh_off = align(mod_end['loader'], 4)
    place(lh_off, lh, 'loader_header')
    p32(img, lh_off + 0x12, mod_end['loader'] - ta)
    p32(img, lh_off + 0x0E, crc_mpeg2(img[ta:mod_end['loader']]))
    priv = u32(img, lh_off + 0x43)
    if lh_off + 0x80 > priv:
        raise ValueError('loader grows into the private block at 0x%x' % priv)

    # ---- main header block: 4K-aligned after the last main module
    tb = tab_off['main']
    r = by_kind['main_header_block'][0]
    hb = bytearray(rd(r['file']))
    old_off = r['offset']
    new_off = align(mod_end['main'], MAIN_HDR_BLOCK_ALIGN)
    defdb = u32(hb, 0x22)
    if new_off + len(hb) > defdb:
        raise ValueError('main code too big: header block would end at 0x%x, '
                         'DEFDB starts at 0x%x' % (new_off + len(hb), defdb))
    if new_off != old_off:
        print('main header block moves 0x%x -> 0x%x' % (old_off, new_off))
        p32(hb, 0x4A, u32(hb, 0x4A) + old_off - new_off)
    # terminator entry (attr bit31 clear) carries the header block address
    nent = len(man['main_table']['entries'])
    p32(img, tb + TABLE_HDR_SZ + (nent - 1) * ENTRY_SZ, new_off)
    p32(hb, 0x0C, new_off - tb)
    p32(hb, 0x08, crc_mpeg2(img[tb:new_off]))      # table already final here
    p32(hb, 0xFC, crc_mpeg2(hb[:0xFC]))
    place(new_off, hb, 'main_header_block')

    # ---- DEFDB
    for r in by_kind.get('defdb', []):
        d = bytearray(rd(r['file']))
        z = bytes(d[0x20:])
        p32(d, 0x14, len(zlib.decompress(z)))
        p32(d, 0x18, len(z))
        p32(d, 0x1C, crc_mpeg2(z))
        place(r['offset'], d, r['file'])

    for t in ('loader', 'main'):
        if any(c.startswith(t) for c in changed):
            print('WARNING: %s module table changed but its word0 (0x%08x) is kept: '
                  'algorithm unknown, no check of it was found (see FORMAT.md)'
                  % (t, u32(img, tab_off[t])))
    with open(outpath, 'wb') as f:
        f.write(img)
    bad = [x for x in verify(bytes(img), quiet=True) if x[3] is False]
    for name, st, ca, ok in bad:
        print('SELF-CHECK FAIL %s stored=%08x computed=%08x' % (name, st, ca))
    print('wrote %s (%d bytes, sha256 %s)%s' % (outpath, len(img), sha(img),
          '' if not bad else '  ** INCONSISTENT **'))
    return 1 if bad else 0


def main(argv):
    if len(argv) >= 3 and argv[1] == 'verify':
        with open(argv[2], 'rb') as f:
            res = verify(f.read())
        return 1 if any(r[3] is False for r in res) else 0
    if len(argv) == 4 and argv[1] == 'unpack':
        with open(argv[2], 'rb') as f:
            unpack(f.read(), argv[3])
        return 0
    if len(argv) == 4 and argv[1] == 'usb':
        with open(argv[2], 'rb') as f:
            out = make_usb(f.read())
        with open(argv[3], 'wb') as f:
            f.write(out)
        print('wrote %s: copy it to a FAT stick as recovery/rom.bin (sha256 %s)' % (argv[3], sha(out)))
        return 0
    if len(argv) >= 4 and argv[1] == 'pack':
        rc = ()
        if len(argv) >= 6 and argv[4] == '--recompress':
            rc = tuple(argv[5].split(','))
        return pack(argv[2], argv[3], rc)
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
