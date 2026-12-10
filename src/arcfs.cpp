/*
 * Acorn Disk Wrangler - view and edit Acorn disc images (ADFS, DFS, DOS Plus, PC FAT)
 * Copyright (C) 2026 Daniel Jameson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "arcfs.h"

#include <QMap>
#include <QTimeZone>
#include <algorithm>
#include <functional>

namespace Arc {

static quint32 le16(const char *p) { return quint8(p[0]) | quint32(quint8(p[1])) << 8; }
static quint32 le24(const char *p) { return le16(p) | quint32(quint8(p[2])) << 16; }
static quint32 le32(const char *p) { return le24(p) | quint32(quint8(p[3])) << 24; }
static void put16(char *p, quint32 v) { p[0] = char(v); p[1] = char(v >> 8); }
static void put24(char *p, quint32 v) { put16(p, v); p[2] = char(v >> 16); }
static void put32(char *p, quint32 v) { put24(p, v); p[3] = char(v >> 24); }
static QString hex(quint64 v, int w = 6) { return QString("&%1").arg(v, w, 16, QChar('0')).toUpper(); }

QString formatName(Format f) {
    switch (f) {
    case Format::D: return "ADFS D";
    case Format::E: return "ADFS E";
    case Format::F: return "ADFS F";
    case Format::EPlus: return "ADFS E+";
    case Format::FPlus: return "ADFS F+";
    default: return "not ADFS D, E or F";
    }
}

bool isBig(Format f) { return f == Format::EPlus || f == Format::FPlus; }

// ------------------------------------------------------------------------------------------------- disc record

bool DiscRecord::parse(const QByteArray &b, DiscRecord *out) {
    if (b.size() < DiscRecordBytes) return false;
    const char *p = b.constData();
    DiscRecord r;
    r.raw = b.left(DiscRecordBytes);
    r.log2SecSize = quint8(p[0]); r.secsPerTrack = quint8(p[1]); r.heads = quint8(p[2]); r.density = quint8(p[3]);
    r.idLen = quint8(p[4]); r.log2bpmb = quint8(p[5]); r.skew = quint8(p[6]); r.bootOption = quint8(p[7]);
    r.lowSector = quint8(p[8]); r.nzones = quint8(p[9]);
    r.zoneSpare = quint16(le16(p + 10));
    r.root = le32(p + 12);
    r.discSize = le32(p + 16);
    r.discId = quint16(le16(p + 20));
    r.discName = b.mid(22, 10);
    // RISC OS 3.6: share_size (40), big_flag (41). RISC OS 4: the format version (44; 1 = big directories) and the
    // root directory's size (48), which is what marks E+ and F+ (unverified: no RISC OS 4 to check it against).
    r.shareSize = quint8(p[40]) & 15;
    r.bigFlag = quint8(p[41]);
    r.formatVersion = quint8(p[44]);
    r.rootSize = le32(p + 48);
    *out = r;
    return true;
}

bool DiscRecord::plausible() const {
    // The PRM's limits: idlen at least log2 (sector size in bits) and at most 15 (RISC OS 4: more on big discs);
    // an allocation unit a power of two. The F floppy's is 64 bytes, the E's 128.
    return log2SecSize >= 8 && log2SecSize <= 12 && secsPerTrack && nzones >= 1 && idLen >= log2SecSize + 3 &&
           idLen <= 21 && log2bpmb >= 4 && log2bpmb <= 12 && zoneSpare < secBits() && discSize > 0;
}

QByteArray DiscRecord::serialize() const {
    QByteArray b = raw.size() == DiscRecordBytes ? raw : QByteArray(DiscRecordBytes, 0);
    char *p = b.data();
    p[0] = char(log2SecSize); p[1] = char(secsPerTrack); p[2] = char(heads); p[3] = char(density);
    p[4] = char(idLen); p[5] = char(log2bpmb); p[6] = char(skew); p[7] = char(bootOption);
    p[8] = char(lowSector); p[9] = char(nzones);
    put16(p + 10, zoneSpare);
    put32(p + 12, root);
    put32(p + 16, discSize);
    put16(p + 20, discId);
    for (int i = 0; i < 10; ++i) p[22 + i] = i < discName.size() ? discName[i] : ' ';
    return b;
}

QString DiscRecord::name() const {
    QString s;
    for (char c : discName) {
        if (quint8(c) < 32) break;
        s += QChar(quint8(c));
    }
    return s.trimmed();
}

// ------------------------------------------------------------------------------------------------- entries

QString Entry::name() const {
    QString s;
    for (char c : nameRaw) {
        if (quint8(c) < 32) break;         // control character terminated (PRM); the full ten have none
        s += QChar(quint8(c));
    }
    return s;
}

void Entry::setName(const QString &n) {
    nameRaw = QByteArray(NameLen, 0x0d);
    const QByteArray l = n.toLatin1();
    for (int i = 0; i < NameLen && i < l.size(); ++i) nameRaw[i] = l[i];
}

QDateTime Entry::stamp() const {
    const quint64 cs = (quint64(load & 0xFF) << 32) | exec;         // centiseconds since 1900
    return QDateTime(QDate(1900, 1, 1), QTime(0, 0), QTimeZone::utc()).addMSecs(qint64(cs * 10));
}

// ------------------------------------------------------------------------------------------------- directories

QString Dir::titleText() const {
    QString s;
    for (char c : title) {
        if (quint8(c) < 32) break;
        s += QChar(quint8(c));
    }
    return s;
}

int Dir::indexOf(const QString &name) const {
    for (int i = 0; i < entries.size(); ++i)
        if (entries[i].name().compare(name, Qt::CaseInsensitive) == 0) return i;
    return -1;
}

void Dir::sortEntries() {
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        return a.name().compare(b.name(), Qt::CaseInsensitive) < 0;
    });
}

static quint32 ror13(quint32 v) { return (v >> 13) | (v << 19); }

// The PRM's DirCheckByte, as FileCore's TestDirCheckByte computes it: whole words to the end of the entries, then the
// odd bytes; from the byte after the tail's last-entry marker, odd bytes to a word boundary, then whole words up to
// the last, which holds the check byte. Each value v is taken in as acc = v EOR (acc ROR 13).
quint8 Dir::checkByte(const QByteArray &raw, int nEntries) {
    const char *d = raw.constData();
    const int end = 5 + EntryBytes * nEntries;
    quint32 acc = 0;
    int p = 0;
    for (; p + 4 <= (end & ~3); p += 4) acc = le32(d + p) ^ ror13(acc);
    for (; p < end; ++p) acc = quint8(d[p]) ^ ror13(acc);
    p = raw.size() - DirTailBytes + 1;
    for (; p & 3; ++p) acc = quint8(d[p]) ^ ror13(acc);
    for (; p < raw.size() - 4; p += 4) acc = le32(d + p) ^ ror13(acc);
    acc ^= acc >> 16;
    acc ^= acc >> 8;
    return quint8(acc);
}

bool Dir::parse(quint32 ind, const QByteArray &raw, Dir *out, QStringList *problems, QString *err) {
    if (raw.size() != DirBytes) { *err = "a directory is " + QString::number(DirBytes) + " bytes"; return false; }
    const char *d = raw.constData();
    const QByteArray start = raw.mid(1, 4), end = raw.mid(DirBytes - 5, 4);
    if ((start != "Hugo" && start != "Nick") || end != start) {
        *err = QString("not a directory at %1 (no Hugo or Nick at both ends)").arg(hex(ind));
        return false;
    }
    if (d[0] != d[DirBytes - 6]) {
        // FileCore's "Broken directory": it was not completely written out
        *err = QString("the directory at %1 is broken (its sequence numbers %2 and %3 differ)")
                   .arg(hex(ind)).arg(quint8(d[0])).arg(quint8(d[DirBytes - 6]));
        return false;
    }
    Dir r;
    r.ind = ind;
    r.raw = raw;
    r.seq = quint8(d[0]);
    r.marker = start;
    for (int i = 0; i < MaxDirEntries; ++i) {
        const char *e = d + 5 + i * EntryBytes;
        if (e[0] == 0) break;
        Entry x;
        x.nameRaw = QByteArray(e, NameLen);
        x.load = le32(e + 10);
        x.exec = le32(e + 14);
        x.length = le32(e + 18);
        x.ind = le24(e + 22);
        x.atts = quint8(e[25]);
        r.entries << x;
    }
    const char *t = d + DirBytes - DirTailBytes;
    r.parent = le24(t + 3);
    r.title = QByteArray(t + 6, 19);
    r.dirName = QByteArray(t + 25, NameLen);
    if (r.entries.size() == MaxDirEntries && t[0] != 0 && problems)
        *problems << QString("the directory at %1 is full but has no end mark").arg(hex(ind));
    const quint8 want = checkByte(raw, r.entries.size());
    if (want != quint8(d[DirBytes - 1]) && problems)
        *problems << QString("the directory at %1 has check byte %2, not %3")
                         .arg(hex(ind)).arg(hex(quint8(d[DirBytes - 1]), 2)).arg(hex(want, 2));
    *out = r;
    return true;
}

QByteArray Dir::serialize() const {
    QByteArray b = raw.size() == DirBytes ? raw : QByteArray(DirBytes, 0);
    char *d = b.data();
    d[0] = char(seq);
    memcpy(d + 1, marker.constData(), 4);
    for (int i = 0; i < entries.size() && i < MaxDirEntries; ++i) {
        char *e = d + 5 + i * EntryBytes;
        const Entry &x = entries[i];
        for (int k = 0; k < NameLen; ++k) e[k] = k < x.nameRaw.size() ? x.nameRaw[k] : 0x0d;
        put32(e + 10, x.load);
        put32(e + 14, x.exec);
        put32(e + 18, x.length);
        put24(e + 22, x.ind);
        e[25] = char(x.atts);
    }
    if (entries.size() < MaxDirEntries) d[5 + entries.size() * EntryBytes] = 0;
    char *t = d + DirBytes - DirTailBytes;
    t[0] = 0;
    put24(t + 3, parent);
    for (int k = 0; k < 19; ++k) t[6 + k] = k < title.size() ? title[k] : 0x0d;
    for (int k = 0; k < NameLen; ++k) t[25 + k] = k < dirName.size() ? dirName[k] : 0x0d;
    d[DirBytes - 6] = char(seq);
    memcpy(d + DirBytes - 5, marker.constData(), 4);
    d[DirBytes - 1] = char(checkByte(b, entries.size()));
    return b;
}

// ------------------------------------------------------------------------------------------------- the new map

// The PRM's map_zone_valid_byte (Calculating ZoneCheck).
quint8 NewMap::zoneCheck(const char *block, int secSize) {
    const quint8 *m = reinterpret_cast<const quint8 *>(block);
    unsigned s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    int rover;
    for (rover = secSize - 4; rover > 0; rover -= 4) {
        s0 += m[rover] + (s3 >> 8); s3 &= 0xff;
        s1 += m[rover + 1] + (s0 >> 8); s0 &= 0xff;
        s2 += m[rover + 2] + (s1 >> 8); s1 &= 0xff;
        s3 += m[rover + 3] + (s2 >> 8); s2 &= 0xff;
    }
    s0 += s3 >> 8;                         // the check byte itself (rover 0) is left out
    s1 += m[1] + (s0 >> 8);
    s2 += m[2] + (s1 >> 8);
    s3 += m[3] + (s2 >> 8);
    return quint8((s0 ^ s1 ^ s2 ^ s3) & 0xff);
}

// Zone 0's block holds the disc record after its header, so its allocation bits start 480 bits later and it has that
// many fewer; every zone has zoneBits() bits of header and allocation (zone_spare: the bits of a block that aren't).
quint64 NewMap::zoneDiscBit(const DiscRecord &rec, int z) { return z == 0 ? 0 : quint64(z) * rec.zoneBits() - 480; }

void NewMap::zoneRange(const DiscRecord &rec, int z, quint32 *lo, quint32 *hi) {
    *lo = 32 + (z == 0 ? 480 : 0);
    *hi = 32 + rec.zoneBits();
}

static quint32 bitsAt(const char *block, quint32 p, int n) {
    quint32 v = 0;
    for (int i = 0; i < n; ++i) v |= quint32((quint8(block[(p + i) >> 3]) >> ((p + i) & 7)) & 1) << i;
    return v;
}

bool NewMap::parse(const QByteArray &map, const DiscRecord &rec, QStringList *errors) {
    m_map = map;
    m_rec = rec;
    m_frags.clear();
    const int sec = int(rec.secSize());
    QStringList errs;
    quint8 cross = 0;
    const quint64 discBits = rec.discSize >> rec.log2bpmb;
    for (int z = 0; z < rec.nzones; ++z) {
        const char *blk = map.constData() + z * sec;
        if (zoneCheck(blk, sec) != quint8(blk[0]))
            errs << QString("map zone %1: check byte %2, should be %3").arg(z).arg(hex(quint8(blk[0]), 2)).arg(hex(zoneCheck(blk, sec), 2));
        cross ^= quint8(blk[3]);
        quint32 lo, hi;
        zoneRange(rec, z, &lo, &hi);
        // The free chain: from the FreeLink field at bit 8, each link is the offset to the next free fragment
        // (FileCore's s.GenSWIs starts it at FreeLink*8); 0 ends it.
        QSet<quint32> free;
        quint32 p = 8;
        quint32 link = bitsAt(blk, 8, 15);
        while (link) {
            p += link;
            if (p < lo || p >= hi) { errs << QString("map zone %1: the free chain leaves the zone").arg(z); break; }
            if (free.contains(p)) { errs << QString("map zone %1: the free chain loops").arg(z); break; }
            free.insert(p);
            link = bitsAt(blk, p, rec.idLen);
        }
        for (p = lo; p < hi;) {
            Fragment f;
            f.zone = z;
            f.bit = p;
            f.id = bitsAt(blk, p, rec.idLen);
            quint32 q = p + rec.idLen;
            while (q < hi && !((quint8(blk[q >> 3]) >> (q & 7)) & 1)) ++q;
            if (q >= hi) { errs << QString("map zone %1: a fragment at bit %2 runs off the zone").arg(z).arg(p); break; }
            f.bits = q + 1 - p;
            f.free = free.remove(p);
            const quint64 db = zoneDiscBit(rec, z) + (p - lo);
            f.start = db << rec.log2bpmb;
            f.length = quint64(f.bits) << rec.log2bpmb;
            if (db + f.bits > discBits && (f.free || f.id != 1))
                errs << QString("map zone %1: the map past the disc's end is not object 1").arg(z);
            m_frags << f;
            p = q + 1;
        }
        if (!free.isEmpty()) errs << QString("map zone %1: the free chain points inside a fragment").arg(z);
    }
    if (cross != 0xFF) errs << QString("the map's cross check bytes EOR to %1, not &FF").arg(hex(cross, 2));
    if (errors) *errors += errs;
    return errs.isEmpty();
}

QVector<Extent> NewMap::object(quint32 id) const {
    QVector<Extent> out;
    const int nz = m_rec.nzones;
    if (nz < 1) return out;
    const int first = id == 2 ? nz / 2 : int((id / qMax<quint32>(1, m_rec.idsPerZone())) % quint32(nz));
    for (int k = 0; k < nz; ++k) {
        const int z = (first + k) % nz;
        for (const Fragment &f : m_frags)
            if (f.zone == z && !f.free && f.id == id) {
                // the part of a fragment past the disc's end is never data
                const quint64 len = f.start >= m_rec.discSize ? 0 : qMin<quint64>(f.length, m_rec.discSize - f.start);
                if (len) out << Extent{f.start, len};
            }
    }
    return out;
}

quint64 NewMap::freeBytes() const {
    quint64 n = 0;
    for (const Fragment &f : m_frags)
        if (f.free && f.start < m_rec.discSize) n += qMin<quint64>(f.length, m_rec.discSize - f.start);
    return n;
}

quint64 NewMap::largestFree() const {
    quint64 n = 0;
    for (const Fragment &f : m_frags)
        if (f.free && f.start < m_rec.discSize) n = qMax(n, qMin<quint64>(f.length, m_rec.discSize - f.start));
    return n;
}

QSet<quint32> NewMap::ids() const {
    QSet<quint32> s;
    for (const Fragment &f : m_frags) if (!f.free) s.insert(f.id);
    return s;
}

// ------------------------------------------------------------------------------------------------- identification

// The boot block's check byte (PRM, "Calculating the boot block's checksum byte"): an 8-bit add with carry of the
// other bytes, from the end down, starting at 0 with the carry clear.
static quint8 bootChecksum(const QByteArray &b) {
    unsigned sum = 0, carry = 0;
    for (int i = b.size() - 2; i >= 0; --i) {
        const unsigned t = sum + quint8(b[i]) + carry;
        carry = t >> 8;
        sum = t & 0xff;
    }
    return quint8(sum);
}

Found identify(const std::function<QByteArray(quint64, int)> &read, quint64 size) {
    Found f;
    // E and E+: a one-zone map at 0, its disc record at 4. F and F+: a boot block at &C00 whose disc record finds
    // the map. Either way the map's first block must pass its check and carry the same shape as the record used.
    struct Try { quint64 recAt; bool boot; };
    for (const Try &t : {Try{4, false}, Try{BootBlockAt + 0x1C0, true}}) {
        DiscRecord r;
        if (!DiscRecord::parse(read(t.recAt, DiscRecordBytes), &r) || !r.plausible()) continue;
        if (t.boot) {
            const QByteArray bb = read(BootBlockAt, 512);
            if (bb.size() != 512 || bootChecksum(bb) != quint8(bb[511])) continue;
        }
        if (!t.boot && r.nzones != 1) continue;           // a map at 0 is the map of a disc with one zone
        const quint64 mapAt = NewMap::zoneDiscBit(r, r.nzones / 2) << r.log2bpmb;
        const QByteArray blk = read(mapAt, int(r.secSize()));
        if (blk.size() != int(r.secSize()) || NewMap::zoneCheck(blk.constData(), blk.size()) != quint8(blk[0])) continue;
        DiscRecord m;
        if (!DiscRecord::parse(blk.mid(4, DiscRecordBytes), &m) || m.raw.left(20) != r.raw.left(20)) continue;
        f.rec = m;                                        // the map's own record (the boot block's only finds it)
        const bool big = m.formatVersion >= 1;
        const bool high = m.discSize > 819200;
        f.format = big ? (high ? Format::FPlus : Format::EPlus) : (high ? Format::F : Format::E);
        if (m.density == 0) {
            f.why = "an ADFS hard disc (only floppy images of these formats are opened)";
        } else if (m.discSize > size) {
            f.why = QString("the image file is %1 bytes, but the disc is %2").arg(size).arg(m.discSize);
        } else if (big) {
            f.why = formatName(f.format) + " (RISC OS 4's big directories) is not supported yet";
        }
        return f;
    }
    // D: the old map (in 256-byte units, 3200 of them on an 800K disc) and the root directory, a new directory, at &400
    const QByteArray map = read(0, 512), root = read(OldMapRootAt, DirBytes);
    if (map.size() == 512 && root.size() == DirBytes) {
        const QByteArray m = root.mid(1, 4);
        if ((m == "Hugo" || m == "Nick") && root.mid(DirBytes - 5, 4) == m &&
            Adfs::mapChecksum(map.constData()) == quint8(map[255]) &&
            Adfs::mapChecksum(map.constData() + 256) == quint8(map[511])) {
            const quint64 total = quint64(le24(map.constData() + 0xFC)) * 256;
            f.format = Format::D;
            if (total > size) f.why = QString("the image file is %1 bytes, but the disc is %2").arg(size).arg(total);
            else if (total != 819200) f.why = "an ADFS D hard disc (only floppy images of these formats are opened)";
            return f;
        }
    }
    return f;
}

// ------------------------------------------------------------------------------------------------- the disc

bool Disc::readBytes(quint64 off, quint64 len, QByteArray *out, QString *err) const {
    if (off + len > m_size) { *err = QString("%1 bytes at %2 lie past the disc's end").arg(len).arg(hex(off)); return false; }
    return m_lin->read(qint64(off), qint64(len), out, err);
}

bool Disc::attach(dw::device::Linear *lin, quint64 size, QString *err) {
    detach();
    m_lin = lin;
    m_size = size;
    auto rd = [&](quint64 off, int len) {
        QByteArray b;
        QString e;
        if (off + quint64(len) > size || !lin->read(qint64(off), len, &b, &e)) return QByteArray();
        return b;
    };
    const Found f = identify(rd, size);
    if (f.format == Format::None) { *err = "not an ADFS D, E or F floppy"; detach(); return false; }
    if (!f.why.isEmpty()) { *err = f.why; detach(); return false; }
    m_format = f.format;
    m_rec = f.rec;
    if (!reload(err)) { detach(); return false; }
    return true;
}

void Disc::detach() {
    m_lin = nullptr;
    m_size = 0;
    m_format = Format::None;
    m_rec = DiscRecord();
    m_root = 0;
    m_mapAt = 0;
    m_mapRaw.clear();
    m_map = NewMap();
    m_oldMap = Adfs::FsMap();
    m_mapErrors.clear();
}

bool Disc::reload(QString *err) {
    m_mapErrors.clear();
    if (m_format == Format::D) {
        QByteArray s01;
        if (!readBytes(0, 512, &s01, err)) return false;
        QStringList warns;
        Adfs::FsMap::parse(s01, &m_oldMap, &m_mapErrors, &warns);
        for (const Adfs::FsMap::Run &r : m_oldMap.runs)
            if (r.start < (OldMapRootAt + DirBytes) / 256)
                m_mapErrors << QString("free run at %1 overlaps the map or the root directory").arg(hex(quint64(r.start) * 256));
        m_root = OldMapRootAt >> 8;
        return true;
    }
    // E, F: the map is in object 2 at the start of the middle zone, its second copy straight after it
    const quint32 len = quint32(m_rec.nzones) * m_rec.secSize();
    m_mapAt = NewMap::zoneDiscBit(m_rec, m_rec.nzones / 2) << m_rec.log2bpmb;
    if (!readBytes(m_mapAt, 2 * quint64(len), &m_mapRaw, err)) return false;
    const QByteArray first = m_mapRaw.left(int(len)), second = m_mapRaw.mid(int(len));
    DiscRecord r;
    if (!DiscRecord::parse(first.mid(4, DiscRecordBytes), &r)) { *err = "the map's disc record can't be read"; return false; }
    m_rec = r;
    m_map.parse(first, m_rec, &m_mapErrors);
    if (second != first) m_mapErrors << "the map's two copies differ";
    m_root = m_rec.root & 0xFFFFFF;
    return true;
}

QString Disc::discName() const {
    if (m_format != Format::D) return m_rec.name();
    // the old map's name: OldName0 (sector 0, &F7-&FB) and OldName1 (sector 1, &F6-&FA) interleaved; ADFS L
    // keeps it the same way (Adfs::Image keeps it in step with the root directory's title)
    const QByteArray &b = m_oldMap.base;
    QString s;
    if (b.size() != 512) return s;
    for (int i = 0; i < 5; ++i) {
        for (const char c : {b[0xF7 + i], b[0x1F6 + i]}) {
            if (quint8(c) < 32) return s.trimmed();
            s += QChar(quint8(c));
        }
    }
    return s.trimmed();
}

int Disc::bootOption() const {
    if (m_format == Format::D) return m_oldMap.base.size() == 512 ? quint8(m_oldMap.base[0x1FD]) : 0;
    return m_rec.bootOption;
}

bool Disc::objectExtents(quint32 ind, quint64 length, QVector<Extent> *out, QString *err) const {
    out->clear();
    if (length == 0) return true;
    if (m_format == Format::D) {           // the indirect address is the disc address's top three bytes
        const quint64 a = quint64(ind) << 8;
        if (a + length > m_size) { *err = QString("object %1 lies past the disc's end").arg(hex(ind)); return false; }
        *out << Extent{a, length};
        return true;
    }
    const quint32 id = (ind >> 8) & 0x7FFF, off = ind & 0xFF;
    const QVector<Extent> obj = m_map.object(id);
    if (obj.isEmpty()) { *err = QString("object %1: fragment id %2 is not in the map").arg(hex(ind)).arg(id); return false; }
    // A shared object: the sector offset counts from 1, in units of 2^share_size sectors (RISC OS 3.6)
    quint64 skip = off ? quint64(off - 1) << (m_rec.log2SecSize + m_rec.shareSize) : 0;
    quint64 need = length;
    for (const Extent &x : obj) {
        if (skip >= x.length) { skip -= x.length; continue; }
        const quint64 n = qMin(need, x.length - skip);
        *out << Extent{x.start + skip, n};
        skip = 0;
        need -= n;
        if (!need) break;
    }
    if (need) {
        *err = QString("object %1: %2 bytes run past the end of its disc object").arg(hex(ind)).arg(length);
        out->clear();
        return false;
    }
    return true;
}

bool Disc::extents(quint32 ind, quint64 length, QVector<Extent> *out, QString *err) const {
    return objectExtents(ind, length, out, err);
}

bool Disc::readDir(quint32 ind, Dir *d, QString *err) const {
    QVector<Extent> xs;
    if (!objectExtents(ind, DirBytes, &xs, err)) return false;
    QByteArray raw;
    for (const Extent &x : xs) {
        QByteArray b;
        if (!readBytes(x.start, x.length, &b, err)) return false;
        raw += b;
    }
    return Dir::parse(ind, raw, d, nullptr, err);
}

bool Disc::readFile(const Entry &e, QByteArray *out, QString *err) const {
    QVector<Extent> xs;
    if (!objectExtents(e.ind, e.length, &xs, err)) return false;
    out->clear();
    out->reserve(int(e.length));
    for (const Extent &x : xs) {
        QByteArray b;
        if (!readBytes(x.start, x.length, &b, err)) return false;
        *out += b;
    }
    return true;
}

QVector<Extent> Disc::mapExtents() const {
    QVector<Extent> out;
    if (m_format == Format::D) { out << Extent{0, OldMapRootAt}; return out; }
    // object 2: the boot block (F), both copies of the map, and the root directory, which is the only part of it a
    // directory entry names (the map's root address: sector offset 3 on these floppies, after the two copies)
    QVector<Extent> root;
    QString e;
    objectExtents(m_root, DirBytes, &root, &e);
    for (const Extent &x : m_map.object(2)) {
        quint64 s = x.start;
        const quint64 end = x.start + x.length;
        for (const Extent &r : root) {
            if (r.start >= end || r.start + r.length <= s) continue;
            if (r.start > s) out << Extent{s, r.start - s};
            s = qMax(s, r.start + r.length);
        }
        if (s < end) out << Extent{s, end - s};
    }
    return out;
}

QVector<Extent> Disc::freeExtents() const {
    QVector<Extent> out;
    if (m_format == Format::D) {
        for (const Adfs::FsMap::Run &r : m_oldMap.runs) out << Extent{quint64(r.start) * 256, quint64(r.len) * 256};
        return out;
    }
    for (const NewMap::Fragment &f : m_map.fragments())
        if (f.free && f.start < m_rec.discSize) out << Extent{f.start, qMin<quint64>(f.length, m_rec.discSize - f.start)};
    return out;
}

quint64 Disc::freeBytes() const {
    if (m_format != Format::D) return m_map.freeBytes();
    return quint64(m_oldMap.freeSectors()) * 256;
}

quint64 Disc::largestFree() const {
    if (m_format != Format::D) return m_map.largestFree();
    return quint64(m_oldMap.largestRun()) * 256;
}

dw::fs::Report Disc::check() const {
    dw::fs::Report rep;
    rep.errors = m_mapErrors;
    QMap<quint32, QStringList> claims;     // E, F: disc object -> the objects that lie in it
    QMap<quint32, int> dirCount;           // E, F: directories in each disc object (one at most)
    QVector<QPair<Extent, QString>> used;  // D: every object's bytes, to find two that overlap
    used << qMakePair(Extent{0, OldMapRootAt + DirBytes}, QString("the map and $"));
    std::function<void(quint32, const QString &, quint32, int)> walk = [&](quint32 ind, const QString &path,
                                                                          quint32 parentInd, int depth) {
        if (depth > 64) { rep.errors << path + ": directories nested too deep (a loop?)"; return; }
        QVector<Extent> xs;
        QString e;
        if (!objectExtents(ind, DirBytes, &xs, &e)) { rep.errors << path + ": " + e; return; }
        QByteArray raw;
        for (const Extent &x : xs) {
            QByteArray b;
            if (!readBytes(x.start, x.length, &b, &e)) { rep.errors << path + ": " + e; return; }
            raw += b;
        }
        Dir d;
        QStringList problems;
        if (!Dir::parse(ind, raw, &d, &problems, &e)) { rep.errors << path + ": " + e; return; }
        for (const QString &p : problems) rep.errors << path + ": " + p;
        if (d.parent != parentInd)
            rep.errors << QString("%1: its parent is given as %2, but it is in %3").arg(path, hex(d.parent), hex(parentInd));
        QSet<QString> names;
        for (const Entry &x : d.entries) {
            const QString p = path + "." + x.name();
            if (x.name().isEmpty()) rep.errors << path + ": an entry with no name";
            if (names.contains(x.name().toLower())) rep.errors << p + ": the name is there twice";
            names.insert(x.name().toLower());
            if (newMap() && (x.isDir() || x.length)) {
                const quint32 id = (x.ind >> 8) & 0x7FFF;
                claims[id] << p;
                if (x.isDir()) dirCount[id]++;
            }
            if (x.isDir()) {
                walk(x.ind, p, ind, depth + 1);
                if (!newMap()) used << qMakePair(Extent{quint64(x.ind) << 8, DirBytes}, p);
            } else {
                QVector<Extent> fx;
                if (!objectExtents(x.ind, x.length, &fx, &e)) rep.errors << p + ": " + e;
                else if (!newMap() && x.length)
                    used << qMakePair(Extent{quint64(x.ind) << 8, (x.length + 255) / 256 * 256}, p);
            }
        }
    };
    walk(m_root, "$", m_root, 0);
    if (newMap()) {
        // every disc object belongs to the directory tree; none holds two directories
        const QSet<quint32> ids = m_map.ids();
        for (quint32 id : ids)
            if (id > 2 && !claims.contains(id))
                rep.errors << QString("disc object %1 is allocated in the map but no directory holds it (lost)").arg(id);
        for (auto it = claims.begin(); it != claims.end(); ++it) {
            if (it.key() == 2) continue;
            if (!ids.contains(it.key())) rep.errors << it.value().first() + ": its disc object is not in the map";
            if (dirCount.value(it.key()) > 1)
                rep.errors << QString("disc object %1 holds more than one directory: %2").arg(it.key()).arg(it.value().join(", "));
        }
    } else {
        // D: no two objects overlap, and none lies in free space
        for (const Adfs::FsMap::Run &r : m_oldMap.runs)
            used << qMakePair(Extent{quint64(r.start) * 256, quint64(r.len) * 256}, QString("free space"));
        std::sort(used.begin(), used.end(), [](const QPair<Extent, QString> &a, const QPair<Extent, QString> &b) {
            return a.first.start < b.first.start;
        });
        for (int i = 1; i < used.size(); ++i)
            if (used[i].first.start < used[i - 1].first.start + used[i - 1].first.length)
                rep.errors << QString("%1 and %2 overlap").arg(used[i - 1].second, used[i].second);
    }
    return rep;
}

} // namespace Arc
