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
"""Independent check of Archimedes ADFS floppies (D, E and F) - written from the sources below, not from this
program's code, so that it can catch the program and the program's tests agreeing on the same mistake.

  arccheck.py <image> ...                    check each disc; one line each, ending OK or FAIL
  arccheck.py --list <image>                 every object: path, load, exec, length, attributes, CRC
  arccheck.py --all <dir>                    every disc of <dir> and <dir>/made against its manifest in <dir>/made
  arccheck.py --manifest <image> <manifest>  compare with RISC OS's own account of the disc (the manifest that
                                             design/test-scripts/arculator/bas/Man.bas writes in RISC OS 3.11)

Sources: the RISC OS 3 Programmer's Reference Manual, FileCore chapter ("Disc formats", "Old maps", "New maps",
"Disc record", "Calculating ZoneCheck", "Calculating CrossCheck", "Disc addresses", "Directories", "Boot blocks")
and its RISC OS 3.6 addendum (share_size); and Acorn's FileCore source (1998), for two points the manual leaves
open: the free space chain starts at the FreeLink field, bit 8 of each map block (s.GenSWIs: "MOV R6, #FreeLink*8"),
and a directory's check byte sums the tail from the byte after the last-entry marker (s.FileCore25,
TestDirCheckByte: "ADDEQ R7, R6, #NewDirLastMark+1").

An image file holds the disc in disc address order: track 0 side 0, track 0 side 1, track 1 side 0, ... (these
formats interleave their sides: the PRM's "heads 2"), so byte n of the file is disc address n.

The checks: every map block's ZoneCheck; the CrossCheck bytes EOR to &FF; the second copy of the map is the same
as the first; each zone's free chain runs forward and only through whole fragments; every directory's markers,
master sequence numbers and check byte; each directory's parent is the directory holding it; every object lies
within its disc object; no two disc objects are claimed by two directories; and no disc object is lost (allocated
in the map, but in no directory). D (old map) has the old map's checksums and free list instead.
"""
import os
import sys
import zlib

E_SIZE, F_SIZE = 819200, 1638400


def b2(d, o): return d[o] | d[o + 1] << 8
def b3(d, o): return d[o] | d[o + 1] << 8 | d[o + 2] << 16
def b4(d, o): return d[o] | d[o + 1] << 8 | d[o + 2] << 16 | d[o + 3] << 24



# RISC OS 3.11's UK Territory_UpperCaseTable: a-z, &E0-&FE but &F7, &FF to Y, &82 &86 &9B to &81 &85 &9A
UPPER = list(range(256))
for _c in list(range(0x61, 0x7B)) + [c for c in range(0xE0, 0xFF) if c != 0xF7]: UPPER[_c] = _c - 32
UPPER[0xFF], UPPER[0x82], UPPER[0x86], UPPER[0x9B] = 0x59, 0x81, 0x85, 0x9A

class Bad(Exception):
    pass


def ror(v, n): return ((v >> n) | (v << (32 - n))) & 0xFFFFFFFF


def dir_check_byte(d, n_entries, tail_len):
    """The PRM's DirCheckByte (and FileCore's TestDirCheckByte): whole words to the end of the entries, then the odd
    bytes; then from the byte after the tail's last-entry marker, odd bytes to a word boundary, then whole words to
    the last word, which holds the check byte and is left out."""
    end = 5 + 26 * n_entries
    acc = 0
    p = 0
    while p + 4 <= (end & ~3):
        acc = b4(d, p) ^ ror(acc, 13)
        p += 4
    while p < end:
        acc = d[p] ^ ror(acc, 13)
        p += 1
    p = len(d) - tail_len + 1
    while p & 3:
        acc = d[p] ^ ror(acc, 13)
        p += 1
    while p < len(d) - 4:
        acc = b4(d, p) ^ ror(acc, 13)
        p += 4
    acc ^= acc >> 16
    acc ^= acc >> 8
    return acc & 0xFF


def zone_check(block):
    """The PRM's map_zone_valid_byte (Calculating ZoneCheck), for one map block."""
    s0 = s1 = s2 = s3 = 0
    rover = len(block) - 4
    while rover > 0:
        s0 += block[rover] + (s3 >> 8); s3 &= 0xFF
        s1 += block[rover + 1] + (s0 >> 8); s0 &= 0xFF
        s2 += block[rover + 2] + (s1 >> 8); s1 &= 0xFF
        s3 += block[rover + 3] + (s2 >> 8); s2 &= 0xFF
        rover -= 4
    s0 += s3 >> 8
    s1 += block[1] + (s0 >> 8)
    s2 += block[2] + (s1 >> 8)
    s3 += block[3] + (s2 >> 8)
    return (s0 ^ s1 ^ s2 ^ s3) & 0xFF


def old_map_check(sec):
    """Check0 / Check1 of an old map: from &FF, an 8-bit ADC of bytes 254 down to 0, the carry running on (as ADFS
    and FileCore compute it; adding upwards from 0 gives the same byte only by chance, and failed a disc RISC OS 3.11
    renamed)."""
    acc, carry = 0xFF, 0
    for b in reversed(sec[:255]):
        acc = acc + b + carry
        carry = acc >> 8
        acc &= 0xFF
    return acc


class Disc:
    def __init__(self, data):
        self.d = data
        self.errors = []
        self.newmap = None
        self.fmt = None
        self.identify()

    def err(self, m): self.errors.append(m)

    # ---- what kind of disc
    def identify(self):
        d = self.d
        # New map, E: the map is at 0 and its first block carries the disc record at 4. F: a boot block at &C00
        # whose disc record (at &1C0 in it) says where the map is.
        for rec_at, fmt in ((4, "E"), (0xC00 + 0x1C0, "F")):
            if len(d) < rec_at + 60: continue
            r = d[rec_at:rec_at + 60]
            if not (8 <= r[0] <= 12 and r[1] and r[9] >= 1 and r[0] + 3 <= r[4] <= 21 and 4 <= r[5] <= 12): continue
            self.rec = r
            self.log2sec, self.spt, self.heads, self.density = r[0], r[1], r[2], r[3]
            self.idlen, self.log2bpmb, self.nzones = r[4], r[5], r[9]
            self.zone_spare = b2(r, 10)
            self.root = b4(r, 12)
            self.size = b4(r, 16)
            self.share = r[40] & 15
            self.big = r[44] if len(r) > 44 else 0
            if not self.read_map(): continue
            self.newmap = True
            self.fmt = "F" if self.size > E_SIZE else "E"
            if self.big: self.fmt += "+"
            return
        # Old map, D: a 512-byte old map at 0, the root directory (new format, 2048 bytes) at &400
        if len(d) >= 0xC00 and d[0x401:0x405] in (b"Hugo", b"Nick"):
            self.newmap = False
            self.fmt = "D"
            self.log2sec = 10
            self.size = b3(d, 0xFC) * 256
            self.root = 0x400 >> 8
            return
        raise Bad("not an ADFS D, E or F disc")

    # ---- the new map
    def read_map(self):
        sec = 1 << self.log2sec
        self.secbits = sec * 8
        self.zbits = self.secbits - self.zone_spare             # allocation bits in a whole zone
        mapzone = self.nzones // 2
        self.map_at = self.zone_disc_bit(mapzone) << self.log2bpmb
        m = self.d[self.map_at:self.map_at + self.nzones * sec]
        if len(m) < self.nzones * sec or zone_check(m[:sec]) != m[0]: return False
        # The boot block's disc record only finds the map (PRM, "The boot block's disc record"); the map's own record
        # is the one to use (it alone has the disc's name and id). Their shapes (bytes 0-19) must agree, but for the
        # boot option (byte 7): RISC OS 3.11's *Opt 4 changes it in the map only.
        if m[4:11] + m[12:24] != self.rec[:7] + self.rec[8:20]: return False
        self.rec = m[4:64]
        self.boot_option = self.rec[7]
        self.map = m
        self.map2 = self.d[self.map_at + self.nzones * sec:self.map_at + 2 * self.nzones * sec]
        return True

    def zone_disc_bit(self, z):
        """The first allocation bit of zone z, counted across the whole disc (zone 0's first 480 bits hold the disc
        record, so its allocation bits start later in the block and it has that many fewer)."""
        return 0 if z == 0 else z * self.zbits - 480

    def zone_range(self, z):
        """Bit offsets, inside map block z, of its allocation bits."""
        start = 32 + (480 if z == 0 else 0)
        return start, 32 + self.zbits

    def bit(self, z, p):
        blk = z << self.log2sec
        return (self.map[blk + (p >> 3)] >> (p & 7)) & 1

    def bits(self, z, p, n):
        v = 0
        for i in range(n): v |= self.bit(z, p + i) << i
        return v

    def check_map(self):
        sec = 1 << self.log2sec
        x = 0
        for z in range(self.nzones):
            blk = self.map[z * sec:(z + 1) * sec]
            if zone_check(blk) != blk[0]: self.err(f"zone {z}: ZoneCheck &{blk[0]:02X}, should be &{zone_check(blk):02X}")
            x ^= blk[3]
        if x != 0xFF: self.err(f"CrossCheck bytes EOR to &{x:02X}, not &FF")
        if self.map2 != self.map: self.err("the map's two copies differ")
        if self.map2 != self.map: self.err("the second copy of the map differs from the first")

    def fragments(self):
        """Every fragment, zone by zone: (zone, disc address, length in bytes, id, free). Ids of free fragments are
        their links."""
        self.frags = []
        disc_bits = self.size >> self.log2bpmb
        for z in range(self.nzones):
            lo, hi = self.zone_range(z)
            # the free chain: from the FreeLink field (bit 8), each link the offset to the next free fragment
            free = set()
            p = 8
            link = self.bits(z, 8, 15)
            while link:
                p += link
                if p >= hi or p < lo: self.err(f"zone {z}: free chain leaves the zone (bit {p})"); break
                free.add(p)
                link = self.bits(z, p, self.idlen)
            p = lo
            while p < hi:
                fid = self.bits(z, p, self.idlen)
                q = p + self.idlen
                while q < hi and not self.bit(z, q): q += 1
                if q >= hi: self.err(f"zone {z}: a fragment at bit {p} runs off the zone"); break
                n = q + 1 - p
                start = self.zone_disc_bit(z) + p - lo
                self.frags.append((z, start << self.log2bpmb, n << self.log2bpmb, fid, p in free))
                free.discard(p)
                p = q + 1
            if free: self.err(f"zone {z}: the free chain points inside a fragment")
        # the part of the map past the disc's end must belong to object 1
        for z, a, n, fid, fr in self.frags:
            if a + n > self.size and (fr or fid != 1):
                self.err(f"the map past the disc's end (&{a:X}) is not object 1")

    def object(self, fid):
        """A disc object's fragments in order (PRM, New maps: from zone fid / ids per zone, wrapping round; object 2
        from the map's zone)."""
        per_zone = self.zbits // (self.idlen + 1)
        first = self.nzones // 2 if fid == 2 else (fid // per_zone) % self.nzones
        out = []
        for zz in range(self.nzones):
            z = (first + zz) % self.nzones
            out += [(a, n) for (fz, a, n, f, fr) in self.frags if fz == z and f == fid and not fr]
        return out

    def object_bytes(self, ind, length):
        """The bytes of an object at indirect disc address ind. An empty file has no space (its address is 1)."""
        if length == 0: return b""
        if not self.newmap:
            a = ind << 8
            return self.d[a:a + length]
        fid, off = ind >> 8, ind & 0xFF
        frags = self.object(fid)
        if not frags: raise Bad(f"object &{ind:06X}: fragment id {fid} is not in the map")
        data = b"".join(self.d[a:a + n] for a, n in frags)
        start = (off - 1) << (self.log2sec + self.share) if off else 0
        if start + length > len(data):
            raise Bad(f"object &{ind:06X}: {length} bytes from {start} run past its disc object ({len(data)} bytes)")
        return data[start:start + length]

    # ---- the old map (D)
    def check_old_map(self):
        d = self.d
        for s in (0, 1):
            sec = d[s * 256:(s + 1) * 256]
            if old_map_check(sec) != sec[255]: self.err(f"old map sector {s}: check byte wrong")
        n = d[0x1FE] // 3
        runs = [(b3(d, i * 3) * 256, b3(d, 0x100 + i * 3) * 256) for i in range(n)]
        for (a, l), (b, _) in zip(runs, runs[1:]):
            if a + l > b: self.err("old map: free runs overlap or are out of order")
        self.free_runs = runs

    # ---- directories
    def read_dir(self, ind, path):
        raw = self.object_bytes(ind, 2048)
        if raw[1:5] not in (b"Hugo", b"Nick"):
            raise Bad(f"{path}: not a directory (no Hugo / Nick)")
        if raw[-5:-1] != raw[1:5]: self.err(f"{path}: start and end names differ")
        if raw[0] != raw[-6]: self.err(f"{path}: master sequence numbers differ ({raw[0]} and {raw[-6]})")
        entries = []
        for i in range(77):
            e = raw[5 + 26 * i:5 + 26 * (i + 1)]
            if e[0] == 0: break
            name = bytes(e[:10])
            cut = next((k for k, c in enumerate(name) if c < 32), 10)   # control character terminated
            name = name[:cut]
            entries.append(dict(name=name.decode("latin-1"), load=b4(e, 10), exec=b4(e, 14), len=b4(e, 18),
                                ind=b3(e, 22), atts=e[25]))
        else:
            if raw[2048 - 41] != 0: self.err(f"{path}: full directory without the last-entry marker")
        # FileCore finds names by a binary search: a directory is kept in order, folded by the territory's upper-case
        # table (RISC OS 3.11 UK, dumped in Arculator), a name that ends first coming first
        keys = [bytes(UPPER[c] for c in e["name"].encode("latin-1")) for e in entries]
        for a, b in zip(keys, keys[1:]):
            if b < a: self.err(f"{path}: {a.decode('latin-1')} before {b.decode('latin-1')}, out of FileCore's order")
        if dir_check_byte(raw, len(entries), 41) != raw[-1]:
            self.err(f"{path}: directory check byte &{raw[-1]:02X}, should be &{dir_check_byte(raw, len(entries), 41):02X}")
        parent = b3(raw, 2048 - 38)
        return entries, parent

    def walk(self):
        """Every object: (path, entry). Directories are read as they are met."""
        self.objects = []
        self.claims = {}
        root = self.root & 0xFFFFFF if self.newmap else self.root
        self.claims.setdefault(root >> 8 if self.newmap else root, []).append("$")
        self._walk(root, "$", root, 0)

    def _walk(self, ind, path, parent_ind, depth):
        if depth > 64: raise Bad(f"{path}: directories nested too deep (a loop?)")
        entries, parent = self.read_dir(ind, path)
        if parent != parent_ind: self.err(f"{path}: parent &{parent:06X}, should be &{parent_ind:06X}")
        for e in entries:
            p = path + "." + e["name"]
            self.objects.append((p, e))
            if self.newmap:
                fid, off = e["ind"] >> 8, e["ind"] & 0xFF
                if e["len"]:
                    self.claims.setdefault(fid, []).append(p)
            if e["atts"] & 8:
                self._walk(e["ind"], p, ind, depth + 1)
            else:
                try:
                    e["data"] = self.object_bytes(e["ind"], e["len"])
                except Bad as x:
                    self.err(str(x)); e["data"] = None

    def check_claims(self):
        """A disc object belongs to one directory: itself and the files sharing it, or files of one directory."""
        live = {f for (z, a, n, f, fr) in self.frags if not fr and f not in (1, 2)}
        for fid in live:
            if fid not in self.claims: self.err(f"disc object {fid} is in the map but in no directory (lost)")
        for fid, who in self.claims.items():
            if fid != 2 and fid not in live: self.err(f"{who[0]}: its disc object {fid} is not in the map")
            parents = {w.rsplit(".", 1)[0] for w in who}
            dirs = [w for w in who if any(w == p for p, e in self.objects if e["atts"] & 8)]
            if len(dirs) > 1: self.err(f"disc object {fid} holds two directories: {', '.join(dirs)}")
            owners = parents | set(dirs)
            if len(owners) > 1 and not (len(dirs) == 1 and parents <= {dirs[0]} | {dirs[0].rsplit('.', 1)[0]}):
                if not (fid == 2):
                    self.err(f"disc object {fid} is shared by objects of different directories: {', '.join(who)}")

    def check(self):
        if self.newmap:
            self.check_map()
            self.fragments()
        else:
            self.check_old_map()
        self.walk()
        if self.newmap: self.check_claims()
        return self.errors


def ext_atts(a):
    """A new directory's attribute byte as OS_File / OS_GBPB give it (FileCore's ReadExtAtts): R W, locked (bit 2
    inside, bit 3 outside), bits 4-7 (public R W, then two RISC OS 3 gives no meaning) as they are; a directory has no
    R or W."""
    if a & 8:
        a &= 4 | 8 | 0xF0
    return (a & 3) | ((a & 4) << 1) | (a & 0xF0)


def crc16(data):
    """OS_CRC with an increment of 1, as RISC OS 3.11 gives it: CRC-16/ARC (polynomial &8005 bit-reversed, &A001,
    from 0, low bit first). Found by trying the usual CRC-16s against files whose OS_CRC RISC OS reported; all of
    them agree with this one only."""
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c


def listing(disc):
    out = []
    for p, e in disc.objects:
        isdir = bool(e["atts"] & 8)
        if isdir: crc = "-"
        elif not (ext_atts(e["atts"]) & 1): crc = "----"
        else: crc = f"{crc16(e['data'] or b''):04X}" if e["len"] else "0000"
        out.append("\t".join([p, f"{e['load']:08X}", f"{e['exec']:08X}", f"{e['len']:08X}",
                              f"{ext_atts(e['atts']):08X}",
                              "2" if isdir else "1", crc]))
    return out


def compare(image, manifest):
    """The disc as this reader lists it against RISC OS's manifest of it: the differences (printed), 0 when the same."""
    d = Disc(open(image, "rb").read()); d.check()
    mine = listing(d)
    theirs = [l.rstrip("\n") for l in open(manifest, encoding="latin-1") if l.strip()]
    bad = 0
    if len(mine) != len(theirs):
        print(f"{len(mine)} objects here, {len(theirs)} in the manifest"); bad += 1
    for a, b in zip(mine, theirs):
        if a != b:
            print("here:     " + a.replace("\t", " ")); print("manifest: " + b.replace("\t", " ")); bad += 1
    for e in d.errors: print("error: " + e); bad += 1
    print(f"{image}: {len(theirs)} objects, " + ("SAME" if not bad else f"{bad} DIFFERENCES"))
    return bad


def main(argv):
    if argv and argv[0] == "--all":
        # every disc of the folder (and its made/ folder) against its manifest: made/<name>/ for a made disc,
        # made/owner-<name>/ for one of the folder's own
        top = argv[1]
        discs = []
        for folder, prefix in ((top, "owner-"), (os.path.join(top, "made"), "")):
            for f in sorted(os.listdir(folder)):
                if f.lower().endswith(".adf"):
                    discs.append((os.path.join(folder, f), os.path.join(top, "made", prefix + f[:-4], "manifest.txt")))
        same = 0
        for image, manifest in discs:
            if not os.path.exists(manifest):
                print(f"{image}: no manifest ({manifest})"); continue
            same += compare(image, manifest) == 0
        print(f"{same} of {len(discs)} discs read as RISC OS reads them")
        return 0 if discs and same == len(discs) else 1
    if argv and argv[0] == "--list":
        d = Disc(open(argv[1], "rb").read()); d.check()
        print("\n".join(listing(d)))
        return 0
    if argv and argv[0] == "--manifest":
        return 1 if compare(argv[1], argv[2]) else 0
    fails = 0
    for path in argv:
        try:
            d = Disc(open(path, "rb").read())
            errs = d.check()
            what = f"ADFS {d.fmt}, {len(d.objects)} objects"
        except Bad as x:
            errs, what = [str(x)], "?"
        for e in errs: print(f"  {path}: {e}")
        print(f"{path} {what} " + ("OK" if not errs else "FAIL"))
        fails += bool(errs)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
