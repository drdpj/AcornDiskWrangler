#!/usr/bin/env python3
# Acorn Disk Wrangler - view and edit Acorn disc images (ADFS, DFS, DOS Plus, PC FAT)
# Copyright (C) 2026 Daniel Jameson
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""Generate the test data the C++ tests need (no third-party packages).

  make_testdata.py all <outdir>          everything below, into <outdir> (host files go to /tmp/drop/proj)
  make_testdata.py dfs <outdir>          blank/truncated/sequential DFS images
  make_testdata.py host                  host files for guitest2 in /tmp/drop/proj
  make_testdata.py pc <outdir>           PC floppies via mkfs.fat (needs dosfstools)
  make_testdata.py archives <outdir>     Spark and ArcFS archives, for guitest2 and golden case 80
  make_testdata.py tape <outdir>         t.uef: a BBC tape as MOS 1.20 saves it (GAME twice, a protected file, an empty
                                         one), for guitest2 and the golden cases (not in "all": detection's tests take
                                         every file of that folder)
  make_testdata.py mapname <image>       give a COPY of an ADFS image a disc name in its free space
                                         map ("OLDDISC", CR padded) for selftest's second argument

ADFS floppies come from the C++ tool:  tests/mkimg <outdir>
The Acorn 800K / 640K hybrid images come from:  tests/floptest acorn800|hybrid640 <out>
"""
import os, random, struct, subprocess, sys

def cat(sectors, title=b''):
    s0 = bytearray(256); s1 = bytearray(256)
    t = title.ljust(12, b'\0'); s0[0:8] = t[:8]; s1[0:4] = t[8:12]
    s1[6] = (sectors >> 8) & 3; s1[7] = sectors & 255
    return s0, s1

def ssd(n, title=b'', trunc=None):
    img = bytearray(n * 256); a, b = cat(n, title); img[:256] = a; img[256:512] = b
    return bytes(img if trunc is None else img[:trunc])

def dsd(n, t0, t1, interleaved=True, trunc=None):
    img = bytearray(2 * n * 256)
    for side, t in ((0, t0), (1, t1)):
        a, b = cat(n, t)
        for k, dat in ((0, a), (1, b)):
            p = ((k // 10) * 2 + side) * 10 + k % 10 if interleaved else side * n + k
            img[p * 256:(p + 1) * 256] = dat
    return bytes(img if trunc is None else img[:trunc])

def make_dfs(out):
    os.makedirs(out, exist_ok=True)
    w = lambda name, data: open(os.path.join(out, name), 'wb').write(data)
    w('blank40.ssd', ssd(400, b'BLANK40')); w('blank80.ssd', ssd(800, b'BLANK80'))
    w('blank40.dsd', dsd(400, b'SIDE0', b'SIDE2')); w('blank80.dsd', dsd(800, b'SIDE0_80', b'SIDE2_80'))
    w('trunc40.ssd', ssd(400, b'TRUNC', trunc=6000))            # blank tail trimmed off
    w('trunc80.dsd', dsd(800, b'T0', b'T2', trunc=30000))
    w('seq40.dsd', dsd(400, b'SEQ0', b'SEQ2', interleaved=False))
    w('noext_dfs.img', ssd(400, b'NOEXT'))                       # detected by content, not suffix

def make_host(root='/tmp/drop/proj'):
    os.makedirs(root + '/sub/nested', exist_ok=True)
    # The same bytes every time: random bytes now and then look like a DFS catalogue (1 in 400 sets of 5000 bytes
    # tried did), and the window then treats prog.bas as a disc image, so guitest and guitest2 failed now and then.
    # This seed's files are checked to be no disc image (detecttest says Unknown for each).
    rnd = random.Random(6)
    w = lambda p, d: open(os.path.join(root, p), 'wb').write(d)
    w('hello.txt', b'Hello from the host\n')
    w('hello.txt.inf', b'hello    FF1900 FF8023 00000014 0B\n')      # R W L ; 6-digit addresses are sign-extended
    w('prog.bas', rnd.randbytes(5000)); w('prog.bas.inf', b'prog 00001900 00001900 00001388 03\n')
    # 10 PRINT "HELLO" / 20 GOTO 10  (tokenised)
    w('test.bas', bytes.fromhex('0D000A0DF1202248454C4C4F22' + '0D00140AE5208D544A40' + '0DFF'))
    w('sub/a.bin', rnd.randbytes(256)); w('sub/b.bin', rnd.randbytes(257))
    w('sub/nested/c.bin', b''); w('sub/nested/d.bin', rnd.randbytes(70000))
    w('long_filename_example1.dat', b'one' * 100); w('long_filename_example2.dat', b'two' * 100)

def crc16(data):                       # MOS 1.20's CRC (&F7B0): CRC-16, polynomial &1021, from 0, high bit first
    c = 0
    for x in data:
        c ^= x << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c

def uef_chunk(cid, body):
    return struct.pack('<HI', cid, len(body)) + body

def cfs_file(name, data, load, exec_, flag=0):
    """A file as the MOS saves it: carrier, the dummy byte, then 256-byte blocks, each after its carrier, the last flagged."""
    out = uef_chunk(0x0110, struct.pack('<H', 6000)) + uef_chunk(0x0100, b'\xaa')
    n = max(1, (len(data) + 255) // 256)
    for k in range(n):
        d = data[k * 256:(k + 1) * 256]
        h = name + b'\0' + struct.pack('<IIHHB', load, exec_, k, len(d), flag | (0x80 if k == n - 1 else 0)) + b'\0' * 4
        b = b'*' + h + struct.pack('>H', crc16(h))
        if d: b += d + struct.pack('>H', crc16(d))
        out += uef_chunk(0x0110, struct.pack('<H', 1200 if k == 0 else 600)) + uef_chunk(0x0100, b)
    return out + uef_chunk(0x0110, struct.pack('<H', 6000)) + uef_chunk(0x0112, struct.pack('<H', 2400))

def make_tape(out):
    os.makedirs(out, exist_ok=True)
    rnd = random.Random(7)
    body = b'UEF File!\0' + bytes([10, 0]) + uef_chunk(0x0000, b'make_testdata.py\0')
    body += cfs_file(b'GAME', rnd.randbytes(600), 0x1900, 0x8023)
    body += cfs_file(b'LOADER', rnd.randbytes(300), 0xFFFF0E00, 0xFFFF801F, flag=1)       # protected
    body += cfs_file(b'GAME', rnd.randbytes(100), 0x3000, 0x3000)                          # the same name again
    body += cfs_file(b'EMPTY', b'', 0, 0)
    open(os.path.join(out, 't.uef'), 'wb').write(body)     # not compressed: the same bytes whatever zlib this machine has

# Zip files (series acorn-zip), one for each way a zip keeps Acorn addresses, and one that is damaged. All stored but
# riscos.zip's Squeezed, so that the others are the same bytes whatever zlib this machine has.
def arc0(load, exec_, attr):           # RISC OS's own extra field, as its zip programs write it
    return struct.pack('<HH4sIIII', 0x4341, 20, b'ARC0', load, exec_, attr, 0)

def make_zip(out):
    import zipfile
    os.makedirs(out, exist_ok=True)
    rnd = random.Random(11)
    def write(name, members, system):
        with zipfile.ZipFile(os.path.join(out, name), 'w') as z:
            for m in members:
                i = zipfile.ZipInfo(m[0], (1994, 5, 6, 7, 8, 10))
                i.create_system = system
                if len(m) > 2: i.extra = m[2]
                if len(m) > 3: i.compress_type = m[3]
                z.writestr(i, m[1])
    game = rnd.randbytes(600)
    write('riscos.zip', [('APP/', b'', arc0(0xFFFFFD4E, 0x12345678, 0x13)), ('APP/!Run', b'Run me\n', arc0(0xFFFFEB4E, 0x12345678, 0x13)),
                         ('APP/TOOLONGANAME', b'cut to ten on a disc', arc0(0x3000, 0x3000, 3)),
                         ('6502-Z80.BBC', b'its name has a / on a disc', arc0(0xFFF1C73D, 0xC9A43150, 0x13320457)),
                         ('GAME', game, arc0(0xFFFF1900, 0xFFFF8023, 0x0B)), ('D/DATA', b'in a folder of one letter', arc0(0x5000, 0, 3)),
                         ('WHAT#', b'its name has a ? on a disc, and its field stops after the load address', struct.pack('<HH4sI', 0x4341, 8, b'ARC0', 0x2000)),
                         ('Squeezed', b'over and over ' * 500, arc0(0xE00, 0xE00, 3), zipfile.ZIP_DEFLATED)], 13)
    write('inf.zip', [('GAME', game), ('GAME.inf', b'$.GAME     FF1900 FF8023 000258 L\r\n'), ('A.PROG', b'10 PRINT'),
                      ('A.PROG.INF', b'A.PROG 001900 008023\n'), ('README.TXT', b'no .inf of its own'), ('LONE.inf', b'nobody\'s')], 3)
    write('hostfs.zip', [('Code,ffa', b'a module'), ('Raw,00001900-00008023', b'code'), ('Notes.old', b'Text, beside the others'),
                         ('../up', b'its folder is not above the zip\'s')], 3)
    d = bytearray(open(os.path.join(out, 'inf.zip'), 'rb').read())
    d[d.index(b'10 PRINT')] ^= 0xFF
    open(os.path.join(out, 'bad.zip'), 'wb').write(d)
    open(os.path.join(out, 'short.zip'), 'wb').write(d[:900])

def arc_crc(b):                        # Arc's CRC-16
    c = 0
    for x in b:
        c ^= x
        for _ in range(8): c = c >> 1 ^ (0xA001 if c & 1 else 0)
    return c

def pack_runs(b):
    out, i = bytearray(), 0
    while i < len(b):
        n = 1
        while n < 255 and i + n < len(b) and b[i + n] == b[i]: n += 1
        out += b'\x90\0' if b[i] == 0x90 else b[i:i + 1]
        if n > 3 and b[i] != 0x90: out += bytes((0x90, n))
        else: n = 1
        i += n
    return bytes(out)

def lzw(b, maxbits, first=True):       # as Unix compress writes it; the table is cleared as soon as it is full
    out, codes, bits = bytearray(), [], 9
    def flush():                       # eight codes together: when their length changes, the eight are filled up
        v = sum(c << bits * k for k, c in enumerate(codes))
        out.extend(v.to_bytes((len(codes) * bits + 7) // 8, 'little')); codes.clear()
    def emit(c):
        codes.append(c)
        if len(codes) == 8: flush()
    def fill():
        if codes: codes.extend([0] * (8 - len(codes))); flush()
    table, free, s = {}, 257, b''
    for x in b:
        t = s + bytes((x,))
        if len(t) == 1 or t in table: s = t; continue
        emit(table[s] if len(s) > 1 else s[0])
        if free > (1 << bits) - 1 and bits < maxbits: fill(); bits += 1
        if free < 1 << maxbits: table[t] = free; free += 1
        else: emit(256); fill(); table, free, bits = {}, 257, 9
        s = t[-1:]
    if s: emit(table[s] if len(s) > 1 else s[0])
    if codes: flush()
    return (bytes((maxbits,)) if first else b'') + bytes(out)

def packed(method, data, arcfs=False):
    if method == 3: return pack_runs(data)
    if method == 8: return lzw(pack_runs(data), 12, not arcfs)
    if method == 9: return lzw(data, 13, False)
    if method == 0x7F: return lzw(data, 16, not arcfs)
    return data

def spark_entry(name, data, method=2, load=0, exec_=0, attr=3, crc=None, pc=False, garble=b'', size=None):
    p = packed(method, data)
    if garble: p = bytes(x ^ garble[k % len(garble)] for k, x in enumerate(p))
    h = struct.pack('<BB13sIHHH', 0x1A, method | (0 if pc else 0x80), name, len(p), 14 << 9 | 5 << 5 | 6, 7 << 11 | 8 << 5 | 5, arc_crc(data) if crc is None else crc)
    if method != 1: h += struct.pack('<I', len(data) if size is None else size)
    return h + (b'' if pc else struct.pack('<III', load, exec_, attr)) + p

def arcfs_file(root, fmt=0, password=b''):           # root: ('dir', name, load, exec, [...]), ('deleted', name) or ('file', name, data, method, load, exec, attr[, crc])
    heads, body = [], bytearray()
    def add(items):
        for i in items:
            if i[0] == 'deleted':
                heads.append(struct.pack('<B11sIIIIII', 1, i[1], 380, 0xFFFFFF46, 0x1BA2CBEA, 0x50FD0C03, 288, 0)); continue
            if i[0] == 'dir':
                at = len(heads); heads.append(None); add(i[4]); heads.append(bytes(36))
                heads[at] = struct.pack('<B11sIIIIII', 0x82, i[1], 0xFFFFFFFF, i[2], i[3], 0, 0xFFFFFFFF, 1 << 31 | 36 * len(heads)); continue
            _, name, data, method, load, exec_, attr = i[:7]
            p = packed(method, data, True); bits = {8: 12, 9: 13, 0x7F: 16}.get(method, 0)
            word = (arc_crc(data) if len(i) < 8 else i[7]) << 16 | bits << 8 | attr
            head = struct.pack('<B11sIIII', method | 0x80, name, len(data), load, exec_, word)
            body.extend(b'FileData' + head)
            # an empty file's place is before the data, as real archives have it: its top bit is set, like a folder's
            heads.append(head + struct.pack('<II', len(p) + (2 if bits else 0), len(body) if p else 0xFFFFFEBC))
            p += bytes(2) if bits and p else b''             # LZW data is padded with zeros
            if password: p = bytes(x ^ password[(k + (method in (8, 0x7F))) % len(password)] for k, x in enumerate(p))
            body.extend(p)
    add(root); heads.append(bytes(36))
    h = b''.join(heads)
    return struct.pack('<8sIIIII', b'Archive', len(h), 96 + len(h), 58 if fmt else 40, 217 if fmt else 100, fmt) + bytes(68) + h + bytes(body)

def make_archives(out):
    os.makedirs(out, exist_ok=True)
    def write(name, data): open(os.path.join(out, name), 'wb').write(data)
    rnd, end = random.Random(12), b'\x1A\x80'
    game = rnd.randbytes(600)
    # long enough to fill the tables of 12 and 13 bits, with runs, &90 and a string that is used as it is defined
    text = b''.join(b'%d %s ' % (rnd.randrange(400), rnd.choice((b'PRINT', b'GOTO', b'\x90', b'REM' + b'*' * 40))) for _ in range(9000)) + b'aaaaaaaaaaaaa'
    typed = lambda t: (0xFFF0004E | t << 8, 0x12345678)
    folder = lambda name, inside, crc=0x600B: spark_entry(name, inside + end, 2, 0xFFFDDC4E, 0x12345678, 0x33, crc)
    inner = spark_entry(b'Inside', b'a file in an archive in an archive', 2, *typed(0xFFF)) + end
    app = folder(b'APP', spark_entry(b'!Run', b'Run me\n', 2, *typed(0xFEB)) + folder(b'Empty', b'', 0)
                 + spark_entry(b'6502-Z80/BBC', b'its name has a / on a disc', 2, 0xFFF1C73D, 0xC9A43150, 0x13))
    spark = (app + spark_entry(b'GAME', game, 2, 0xFFFF1900, 0xFFFF8023, 0x0B) + spark_entry(b'OldStored', b'one length only', 1, 0x5000, 0)
             + spark_entry(b'Packed', b'\x90 and' + bytes(300) + b'\x90', 3, 0xE00, 0xE00) + spark_entry(b'Crunched', text, 8, *typed(0xFFF))
             + spark_entry(b'Squashed', text, 9, *typed(0xFFF)) + spark_entry(b'Compressed', text, 0x7F, *typed(0xFFF))
             + spark_entry(b'Nested', inner, 2, *typed(0xDDC)) + spark_entry(b'README.TXT', text[:3000], 8, pc=True))
    write('spark.arc', spark + end + bytes(5))
    write('squeezed.arc', spark_entry(b'Old', b'by a method of Arc\'s that can\'t be read', 4, *typed(0xFFF)) + spark_entry(b'GAME', game) + end)
    write('garbled.arc', b''.join(spark_entry(n, text[:2000], m, *typed(0xFFF), garble=b'acorn') for n, m in ((b'Stored', 2), (b'Packed', 3), (b'Crunched', 8), (b'Compressed', 0x7F))) + end)
    two = [spark_entry(n, text[:2000], 8, *typed(0xFFF), garble=g) for n, g in ((b'One', b'acorn'), (b'Two', b'Electron'), (b'Plain', b''))]
    write('garbled2.arc', b''.join(two) + end)               # two passwords, and a file with none
    write('arcgarbled.arc', arcfs_file([('file', n, text[:2000], m, *typed(0xFFF), 3) for n, m in ((b'Stored', 2), (b'Packed', 3), (b'Crunched', 8), (b'Compressed', 0x7F))], 0, b'acorn'))
    write('pc.arc', spark_entry(b'README.TXT', b'Arc itself made this one', pc=True) + b'\x1A\0')
    write('short.arc', spark[:len(app) + 700])
    d = bytearray(spark + end); d[d.index(game)] ^= 0xFF
    write('bad.arc', d)
    files = [('dir', b'APP', 0xFFFFFF4E, 0x12345678, [('file', b'!Run', b'Run me\n', 2, *typed(0xFEB), 3), ('deleted', b'Gone'),
                                                     ('dir', b'Sub', 0xFFFFFF4E, 0x12345678, [('file', b'Deep', b'two down', 2, 0x3000, 0x3000, 3)]),
                                                     ('file', b'Empty', b'', 2, *typed(0xFFF), 3)]),
             ('file', b'GAME', game, 2, 0xFFFF1900, 0xFFFF8023, 0x0B), ('file', b'Packed', b'\x90 and' + bytes(300), 3, 0xE00, 0xE00, 3),
             ('file', b'Crunched', text, 8, *typed(0xFFF), 0x13), ('file', b'Compressed', text, 0x7F, *typed(0xFFF), 3),
             ('file', b'Nested', arcfs_file([('file', b'Inside', b'a file in it', 2, 0, 0, 3)]), 2, *typed(0xDDC), 3)]
    write('arcfs.arc', arcfs_file(files))
    write('arcfs0a.arc', arcfs_file(files + [('file', b'NoCheck', b'its checksum was left out', 2, 0, 0, 3, 0)], 10))
    write('arcfs11.arc', arcfs_file(files, 11))
    write('arcshort.arc', arcfs_file(files)[:3000])

def make_pc(out):
    os.makedirs(out, exist_ok=True)
    for k in (360, 720, 1200, 1440):
        subprocess.check_call(['mkfs.fat', '-C', os.path.join(out, 'pc%d.img' % k), str(k)], stdout=subprocess.DEVNULL)

def checksum(s):                       # ADFS free space map checksum as Acorn's ROM does it: start &FF, ADC bytes &FE..&00
    sm, c = 0xFF, 0
    for i in range(254, -1, -1):
        t = sm + s[i] + c; c = 1 if t > 255 else 0; sm = t & 255
    return sm

def set_map_name(path, name=b'OLDDISC'):
    with open(path, 'r+b') as f:
        d = bytearray(f.read(512)); nm = name + b'\r' * (10 - len(name))
        for i, ch in enumerate(nm): d[(256 if i % 2 else 0) + 0xF6 + i // 2] = ch
        d[255] = checksum(d[:256]); d[511] = checksum(d[256:])
        f.seek(0); f.write(d)

if __name__ == '__main__':
    a = sys.argv[1:]
    if not a: sys.exit(__doc__)
    if a[0] == 'all': make_dfs(a[1]); make_host(); make_pc(a[1])
    elif a[0] == 'dfs': make_dfs(a[1])
    elif a[0] == 'host': make_host()
    elif a[0] == 'pc': make_pc(a[1])
    elif a[0] == 'tape': make_tape(a[1])
    elif a[0] == 'zip': make_zip(a[1])
    elif a[0] == 'archives': make_archives(a[1])
    elif a[0] == 'mapname': set_map_name(a[1])
    else: sys.exit(__doc__)
