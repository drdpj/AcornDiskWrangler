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
"""Independent check of ADFS old-map discs and DFS double-sided images - written from the sources below, not from
this program's code, so that it can catch the program and the program's tests agreeing on the same mistake.

  acorncheck.py <image> ... [--sequential <image> ...]
  acorncheck.py --map <image> <map.json> [--sequential]
  acorncheck.py --plain-names <image> ... [--sequential <image> ...]

--map compares an ADFS disc's map (`acorndw map --json`, saved to a file) with this reader's own: sectors 0-1 the map,
every directory's five sectors and every file's owned by its path, every free run free (blank when all its bytes are
one value, else holding data), and nothing else (lost). Each cell's place in the file is worked out from its
cylinder, side and position on the track, the file holding the tracks side 0, side 1 of each cylinder in turn (b-em),
or all of side 0 then side 1 with --sequential. Sectors of $.DOS.DRIVE_C the map gives to the DOS Plus partition are
left to DOS's own checks; on the 640K hybrid only ADFS's own objects are compared (the rest is DOS's).

--plain-names also fails an ADFS disc on which a directory's own copy of its name has bit 7 set in any byte. Without it
they are only counted: Acorn Disk Wrangler up to v1.11.1 wrote the entry's attribute bits there (issue 7), and such
discs, the owner's hard disc among them, are sound.

Images after --sequential are read as sequential files (all of side 0, then all of side 1; b-em's
SDF_SIDES_SEQUENTIAL). For an L disc, whose sectors are numbered side 0 first, that is simply sector s at s * 256.

ADFS (.adl/.adm/.ads, hard discs, the ADFS side of a DOS Plus 640K disc):
  * Free space map checksums (bytes &FF and &1FF), as Acorn's ADFS ROM computes them (routine at &9065 in ADFS 1.30,
    as disassembled in github.com/dominicbeesley/ADFS-multi-target, src/adfs.asm): A = &FF, carry clear, then
    ADC every byte from &FE down to &00, the carry running on from one add to the next; the final carry is dropped.
    The same as b-em's adfs_checksum() (src/sdf-geo.c) and the RISC OS Open description of the old map.
  * Sector numbering of an L (640K) floppy: Acorn's floppy driver (src/floppy.asm, after XA_DIV16_TO_YA) takes
    track = sector / 16; a track of 80 or more is side 1, track - 80. So the disc counts all of side 0, then side 1.
  * Layout of the image FILE: track by track, side 0 then side 1 of each cylinder (b-em, src/sdf-geo.c: ADFS-L is
    SDF_SIDES_INTERLEAVED; MAME's Acorn formats agree). So logical sector s of an L disc is at file offset
    ((track * 2 + side) * 16 + s % 16) * 256.
  * Then every directory is walked from the root (sector 2): "Hugo" at both ends, matching sequence numbers, entries
    and objects inside the disc, no overlaps, and the free space list neither overlaps an object nor runs off the disc.
  * A directory's own copy of its name (bytes &4CC-&4D5) is the name in its entry, up to the first &0D. ADFS writes it
    plain, without the attribute bits (seen on discs Acorn's ADFS wrote; what follows the &0D is left over).
DFS (.ssd, .dsd): the catalogue must be plausible; on a .dsd the side-1 catalogue is at file sector 10 (interleaved, b-em) and must be plausible.
  Watford 62-file sides (sector 2 starts with eight &AA - Watford Electronics' DFS manual, section 9.2): the
  second catalogue must be plausible too, no two files of either catalogue may overlap each other or sectors 0-3
  (BeebWiki "Acorn DFS disc format": except a !.!!!!!!! guard entry), and the first catalogue's files must all lie
  below the second's (Watford's save routine keeps them so).

Standard library only. Exit status 0 if every image passes.
"""
import os, sys

SECTOR = 256


def fsm_check(block):
    """Acorn ADFS ROM: LDY #&FF : TYA : CLC : loop ADC block-1,Y : DEY : BNE loop (bytes &FE..&00)."""
    a, c = 0xFF, 0
    for i in range(0xFE, -1, -1):
        s = a + block[i] + c
        a, c = s & 0xFF, s >> 8
    return a


class Disc:
    def __init__(self, data, adfs_l):
        self.data, self.l = data, adfs_l

    def sector(self, s):
        if self.l:                          # Acorn floppy driver + b-em file layout
            track, sec = divmod(s, 16)
            side = 0
            if track >= 80:
                track, side = track - 80, 1
            off = ((track * 2 + side) * 16 + sec) * SECTOR
        else:
            off = s * SECTOR
        return self.data[off:off + SECTOR]

    def read(self, s, n):
        return b''.join(self.sector(s + i) for i in range(n))


def u(b, n):
    return int.from_bytes(b[:n], 'little')


def check_adfs(path, data, sequential=False, objects=None, plain_names=False):
    problems = []
    bad = problems.append
    l = len(data) == 655360 and not sequential
    d = Disc(data, l)
    s0, s1 = d.sector(0), d.sector(1)
    for name, blk in (('sector 0', s0), ('sector 1', s1)):
        if fsm_check(blk) != blk[0xFF]:
            bad('%s: map checksum &%02X, stored &%02X' % (name, fsm_check(blk), blk[0xFF]))
    total = u(s0[0xFC:], 3)
    end = s1[0xFE]
    if end % 3 or end > 0xF6:
        bad('free space end pointer &%02X' % end)
    free = [(u(s0[i:], 3), u(s1[i:], 3)) for i in range(0, end, 3)]
    used = [(0, 7)]                         # map + root directory
    if total == 0 or total * SECTOR > max(len(data), 2720 * SECTOR):
        bad('disc size %d sectors' % total)
    stats = {'dirs': 0, 'files': 0, 'basic': 0, 'bits': 0}

    def own_name(blk, path):
        copy = blk[0x4CC:0x4D6]
        name = bytes(c & 0x7F for c in copy).split(b'\r')[0].rstrip(b'\x00 ').decode('latin-1')
        if name != path.split('.')[-1]:
            bad('%s: its own copy of its name is %r' % (path, name))
        if any(c & 0x80 for c in copy):
            stats['bits'] += 1
            if plain_names:
                bad('%s: its own copy of its name has attribute bits set (%s)' % (path, copy.hex(' ')))

    def walk(sin, path, depth, parent):
        if depth > 32:
            bad('%s: too deep' % path); return
        blk = d.read(sin, 5)
        if blk[1:5] != b'Hugo' or blk[0x4FB:0x4FF] != b'Hugo':
            bad('%s (sector &%X): no Hugo at both ends' % (path, sin)); return
        if blk[0] != blk[0x4FA]:
            bad('%s: start/end sequence numbers differ' % path)
        if depth and u(blk[0x4D6:], 3) != parent:
            bad('%s: parent pointer &%X, expected &%X' % (path, u(blk[0x4D6:], 3), parent))
        own_name(blk, path)
        stats['dirs'] += 1
        for e in range(47):
            ent = blk[5 + e * 26: 5 + (e + 1) * 26]
            if ent[0] == 0:
                break
            name = bytes(c & 0x7F for c in ent[:10]).split(b'\r')[0].rstrip(b'\x00 ').decode('latin-1')
            isdir = bool(ent[3] & 0x80)
            length, start = u(ent[0x12:], 4), u(ent[0x16:], 3)
            n = 5 if isdir else (length + SECTOR - 1) // SECTOR
            if start + n > total:
                bad('%s.%s: runs off the disc' % (path, name)); continue
            if n:
                used.append((start, n))
            if objects is not None and n:
                objects.append((start, n, 'D' if isdir else '#', path + '.' + name))
            if isdir:
                walk(start, path + '.' + name, depth + 1, sin)
            else:
                stats['files'] += 1
                body = d.read(start, n)[:length]
                if u(ent[0x0E:], 2) in (0x8023, 0x802B) and len(body) > 1 and body[0] == 0x0D:   # a BASIC program
                    if basic_intact(body):
                        stats['basic'] += 1
                    else:
                        bad('%s.%s: BBC BASIC program does not read intact (data in the wrong place?)' % (path, name))
    if objects is not None:
        objects.append((0, 2, 'M', None))
        objects.append((2, 5, 'D', '$'))
        objects.extend((a, n, 'free', None) for a, n in free)
        objects.append(('total', total, d, None))
    walk(2, '$', 0, 2)
    spans = sorted(used + [(a, n) for a, n in free])
    for (a, n), (b, m) in zip(spans, spans[1:]):
        if a + n > b:
            bad('overlap: sectors &%X+%d and &%X+%d (objects or free space)' % (a, n, b, m))
    if free and free[-1][0] + free[-1][1] > total:
        bad('free space runs off the disc')
    kind = 'ADFS L, interleaved file' if l else ('ADFS L, sequential file' if sequential else 'ADFS %d sectors' % total)
    bits = ', %d with attribute bits in its own name' % stats['bits'] if stats['bits'] else ''
    return problems, '%s: %d dirs%s, %d files (%d BASIC programs intact), map checksums ok' % (
        kind, stats['dirs'], bits, stats['files'], stats['basic'])


def basic_intact(b):
    """A tokenised BBC BASIC program is a chain of lines: &0D, line number high, low, line length; it ends &0D &FF.
    Following the chain from the start to the end marker shows every sector of the file is where it should be."""
    i = 0
    while i + 1 < len(b):
        if b[i] != 0x0D:
            return False
        if b[i + 1] == 0xFF:
            return True
        if i + 3 >= len(b) or b[i + 3] < 4:
            return False
        i += b[i + 3]
    return False


def plausible_cat(s0, s1):
    cnt = s1[5]
    if cnt % 8 or cnt > 31 * 8:
        return False
    sec = ((s1[6] & 3) << 8) | s1[7]
    if not 2 <= sec <= 800:
        return False
    return all(0x20 <= (c & 0x7F) <= 0x7E for i in range(1, cnt // 8 + 1) for c in s0[i * 8:i * 8 + 8])


def cat_entries(s0, s1):
    out = []
    for i in range(1, s1[5] // 8 + 1):
        e = s1[i * 8:i * 8 + 8]
        name = bytes(c & 0x7F for c in s0[i * 8:i * 8 + 7]).decode('latin-1').rstrip()
        out.append((chr(s0[i * 8 + 7] & 0x7F) + '.' + name, e[7] | (e[6] & 3) << 8,
                    e[4] | e[5] << 8 | ((e[6] >> 4) & 3) << 16))
    return out


def check_watford(s, base, side, problems):
    """s(n) = file sector n; base = the side's track 0. Returns True if this side is a Watford 62-file disc."""
    s2, s3 = s(base + 2), s(base + 3)
    if s2[:8] != b'\xaa' * 8:
        return False
    if any(st < 4 and not (n == '!.!!!!!!!' and st == 2) for n, st, _ in cat_entries(s(base), s(base + 1))):
        return False                 # a file in sectors 2-3: an ordinary disc whose file data starts with &AA
    if not plausible_cat(s2, s3):
        problems.append('side %d: second (Watford) catalogue is not plausible' % side)
        return True
    size = max(((s(base + 1)[6] & 3) << 8) | s(base + 1)[7], ((s3[6] & 3) << 8) | s3[7])
    used = [(0, 4, 'catalogues')]
    for name, start, ln in cat_entries(s(base), s(base + 1)) + cat_entries(s2, s3):
        if name == '!.!!!!!!!' and start == 2:
            continue
        n = (ln + 255) // 256
        if start + n > size:
            problems.append('side %d: %s runs past the end of the disc' % (side, name))
        if n:
            used.append((start, start + n, name))
    c1 = [st for n, st, _ in cat_entries(s(base), s(base + 1)) if not (n == '!.!!!!!!!' and st == 2)]
    c2 = [st for _, st, _ in cat_entries(s2, s3)]
    if c1 and c2 and max(c1) >= min(c2):
        problems.append('side %d: a first-catalogue file lies above a second-catalogue file' % side)
    used.sort()
    for a, b in zip(used, used[1:]):
        if b[0] < a[1]:
            problems.append('side %d: %s overlaps %s' % (side, b[2], a[2]))
    return True


def check_dsd(path, data, sequential=False):
    s = lambda n: data[n * SECTOR:(n + 1) * SECTOR]
    problems = []
    side1 = len(data) // SECTOR // 2 if sequential else 10
    if not plausible_cat(s(0), s(1)):
        problems.append('side 0 catalogue is not plausible')
    if not plausible_cat(s(side1), s(side1 + 1)):
        problems.append('side 1 catalogue (file sector %d) is not plausible' % side1)
    # a Watford side's sectors 2-3 are on its track 0 in either order (a track is 10 sectors)
    w = [check_watford(s, 0, 0, problems), check_watford(s, side1, 1, problems)]
    extra = ''.join(', side %d Watford 62-file' % i for i in range(2) if w[i])
    return problems, 'DFS double-sided, %s: both catalogues plausible%s' % ('sequential' if sequential else 'interleaved', extra)


def check_ssd(path, data):
    s = lambda n: data[n * SECTOR:(n + 1) * SECTOR]
    problems = []
    if not plausible_cat(s(0), s(1)):
        problems.append('catalogue is not plausible')
    w = check_watford(s, 0, 0, problems)
    return problems, 'DFS single-sided: catalogue plausible%s' % (', Watford 62-file' if w else '')


def check_map(path, data, mapfile, sequential=False):
    """The map acorndw gives against this reader's own (see --map above)."""
    import json
    doc = json.load(open(mapfile))
    m = doc.get('result', doc)
    objects = []
    problems, what = check_adfs(path, data, sequential, objects)
    if problems:
        return problems, what
    total, disc = [(n, d) for a, n, d, _ in objects if a == 'total'][0]
    hybrid = len(data) == 655360 and total * SECTOR > len(data)
    heads = 1 + max(t['head'] for t in m['tracks'])
    track_bytes = {(t['cyl'], t['head']): len(t['use']) * t['size'] for t in m['tracks']}
    side_bytes = sum(b for (c, h), b in track_bytes.items() if h == 0)
    cells = {}                                  # file offset -> (letter, owner path, owner's volume)
    for t in m['tracks']:
        c, h = t['cyl'], t['head']
        base = h * side_bytes + c * track_bytes[(c, h)] if sequential and heads == 2 else (c * heads + h) * track_bytes[(c, h)]
        for i, letter in enumerate(t['use']):
            o = t['owner'][i]
            own = m['owners'][o] if o >= 0 else None
            cells[base + i * t['size']] = (letter, own['path'] if own else None, own['vol'] if own else None)

    def offset(s):                              # the file offset of ADFS sector s, as Disc.sector reads it
        if disc.l:
            track, sec = divmod(s, 16)
            side = 0
            if track >= 80:
                track, side = track - 80, 1
            return ((track * 2 + side) * 16 + sec) * SECTOR
        return s * SECTOR

    bad = problems.append
    want = {}                                   # ADFS sector -> (letter or 'free', path)
    for a, n, kind, p in objects:
        if a == 'total':
            continue
        for s in range(a, a + n):
            if s < len(data) // SECTOR:
                want[s] = (kind, p)
    drive_c = [(a, n) for a, n, k, p in objects if p == '$.DOS.DRIVE_C' and k == '#']
    counted, in_dos = 0, [0]
    for s in range(min(total, len(data) // SECTOR)):
        if hybrid and s not in want:
            continue
        got = cells.get(offset(s))
        if got is None:
            bad('sector &%X: not in the map' % s); continue
        if any(a <= s < a + n for a, n in drive_c):
            if got[1] == '$.DOS.DRIVE_C':       # the DOS Plus partition's own report must have replaced the file's
                bad('sector &%X: shown as the file $.DOS.DRIVE_C, not as the DOS Plus partition in it' % s)
            in_dos[0] += 1
            continue
        kind, p = want.get(s, ('!', None))
        if kind == 'free':
            blk = disc.sector(s)
            kind = '.' if blk.count(blk[0:1]) == len(blk) else 'o'
        if got[0] != kind or (p is not None and got[1] != p):
            bad('sector &%X: map says %r %s, expected %r %s' % (s, got[0], got[1], kind, p))
        counted += 1
    return problems, '%s; map agrees on %d sectors%s' % (
        what, counted, ', %d of the DOS Plus partition' % in_dos[0] if in_dos[0] else '')


def main(paths):
    if paths and paths[0] == '--map':
        seq = '--sequential' in paths
        image, mapfile = [p for p in paths[1:] if p != '--sequential'][:2]
        problems, what = check_map(image, open(image, 'rb').read(), mapfile, seq)
        print('%-50s %s   %s' % (os.path.basename(image), 'FAIL' if problems else 'ok', what))
        for x in problems[:20]:
            print('    ' + x)
        print('ALL OK' if not problems else 'FAILED (%d)' % len(problems))
        return 1 if problems else 0
    failed, seq = 0, False
    plain = '--plain-names' in paths
    for p in paths:
        if p == '--plain-names':
            continue
        if p == '--sequential':
            seq = True; continue
        data = open(p, 'rb').read()
        is_adfs = len(data) >= 7 * SECTOR and data[0x201:0x205] == b'Hugo' or \
            (len(data) == 655360 and Disc(data, True).read(2, 1)[1:5] == b'Hugo')
        if p.lower().endswith('.dsd'):
            problems, what = check_dsd(p, data, seq)
        elif p.lower().endswith('.ssd'):
            problems, what = check_ssd(p, data)
        elif is_adfs:
            problems, what = check_adfs(p, data, seq, plain_names=plain)
        else:
            print('%-50s skipped (not ADFS, .ssd or .dsd)' % os.path.basename(p)); continue
        if problems:
            failed += 1
            print('%-50s FAIL' % os.path.basename(p))
            for x in problems[:10]:
                print('    ' + x)
        else:
            print('%-50s ok   %s' % (os.path.basename(p), what))
    print('ALL OK' if not failed else 'FAILED (%d)' % failed)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
