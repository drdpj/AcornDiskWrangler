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
#include "arcfs_p.h"

#include <QMap>
#include <algorithm>
#include <functional>

namespace Arc {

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

// ------------------------------------------------------------------------------------------------- identification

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
        if (!DiscRecord::parse(blk.mid(4, DiscRecordBytes), &m)) continue;
        // the shape must agree; not the boot option (byte 7), which RISC OS 3.11's *Opt 4 changes in the map only
        QByteArray x = m.raw.left(20), y = r.raw.left(20);
        x[7] = y[7] = 0;
        if (x != y) continue;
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
        for (const Adfs::FsMap::Run &r : std::as_const(m_oldMap.runs))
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
    for (const Extent &x : std::as_const(xs)) {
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
    for (const Extent &x : std::as_const(xs)) {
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
    const auto bootExtents = m_map.object(2);
    for (const Extent &x : bootExtents) {
        quint64 s = x.start;
        const quint64 end = x.start + x.length;
        for (const Extent &r : std::as_const(root)) {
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

// What check() works with.
struct Disc::Checking {
    dw::fs::Report r;
    QMap<quint32, QStringList> claims;     // E, F: disc object -> the objects that lie in it
    QMap<quint32, int> dirCount;           // E, F: directories in each disc object (one at most)
    QVector<QPair<Extent, QString>> used;  // D: every object's bytes, to find two that overlap
};

dw::fs::Report Disc::check() const {
    Checking c;
    c.r.errors = m_mapErrors;
    c.used << qMakePair(Extent{0, OldMapRootAt + DirBytes}, QString("the map and $"));
    checkDirectory(m_root, "$", m_root, 0, &c);
    if (newMap()) checkObjects(&c);
    else checkOverlaps(&c);
    return c.r;
}

// A directory, and all in it.
void Disc::checkDirectory(quint32 ind, const QString &path, quint32 parentInd, int depth, Checking *c) const {
    QStringList &errors = c->r.errors;
    if (depth > 64) { errors << path + ": directories nested too deep (a loop?)"; return; }
    Dir d;
    if (!readChecked(ind, path, &d, c)) return;
    if (d.parent != parentInd)
        errors << QString("%1: its parent is given as %2, but it is in %3").arg(path, hex(d.parent), hex(parentInd));
    for (int i = 1; i < d.entries.size(); ++i)          // FileCore finds a name by a binary search
        if (Dir::nameLess(d.entries[i].nameRaw, d.entries[i - 1].nameRaw))
            errors << QString("%1: %2 comes before %3, out of FileCore's order")
                          .arg(path, d.entries[i - 1].name(), d.entries[i].name());
    QSet<QString> names;
    for (const Entry &x : std::as_const(d.entries)) {
        const QString key = x.name().toLower();
        if (key.isEmpty()) errors << path + ": an entry with no name";
        if (names.contains(key)) errors << path + "." + x.name() + ": the name is there twice";
        names.insert(key);
        checkEntry(x, path + "." + x.name(), ind, depth, c);
    }
}

// The directory's bytes read and taken apart, its own faults reported. False if it can't be.
bool Disc::readChecked(quint32 ind, const QString &path, Dir *d, Checking *c) const {
    QVector<Extent> xs;
    QByteArray raw;
    QStringList problems;
    QString e;
    bool ok = objectExtents(ind, DirBytes, &xs, &e);
    for (int i = 0; ok && i < xs.size(); ++i) {
        QByteArray b;
        ok = readBytes(xs[i].start, xs[i].length, &b, &e);
        raw += b;
    }
    ok = ok && Dir::parse(ind, raw, d, &problems, &e);
    if (!ok) problems = QStringList{e};
    for (const QString &p : std::as_const(problems)) c->r.errors << path + ": " + p;
    return ok;
}

// What an entry names: where it lies noted, a directory gone into.
void Disc::checkEntry(const Entry &x, const QString &path, quint32 dirInd, int depth, Checking *c) const {
    if (newMap() && (x.isDir() || x.length)) {
        const quint32 id = (x.ind >> 8) & 0x7FFF;
        c->claims[id] << path;
        if (x.isDir()) c->dirCount[id]++;
    }
    const quint64 at = quint64(x.ind) << 8;              // (D's: a new map's address is an object, not a place)
    if (x.isDir()) {
        checkDirectory(x.ind, path, dirInd, depth + 1, c);
        if (!newMap()) c->used << qMakePair(Extent{at, DirBytes}, path);
        return;
    }
    QVector<Extent> xs;
    QString e;
    if (!objectExtents(x.ind, x.length, &xs, &e)) c->r.errors << path + ": " + e;
    else if (!newMap() && x.length) c->used << qMakePair(Extent{at, (x.length + 255) / 256 * 256}, path);
}

// E, F: every disc object belongs to the directory tree; none holds two directories.
void Disc::checkObjects(Checking *c) const {
    const QSet<quint32> ids = m_map.ids();
    for (quint32 id : ids)
        if (id > 2 && !c->claims.contains(id))
            c->r.errors << QString("disc object %1 is allocated in the map but no directory holds it (lost)").arg(id);
    for (auto it = c->claims.constBegin(); it != c->claims.constEnd(); ++it) {
        if (it.key() == 2) continue;
        if (!ids.contains(it.key())) c->r.errors << it.value().first() + ": its disc object is not in the map";
        if (c->dirCount.value(it.key()) > 1)
            c->r.errors << QString("disc object %1 holds more than one directory: %2")
                               .arg(it.key()).arg(it.value().join(", "));
    }
}

// D: no two objects overlap, and none lies in free space.
void Disc::checkOverlaps(Checking *c) const {
    auto &used = c->used;
    for (const Adfs::FsMap::Run &r : m_oldMap.runs)
        used << qMakePair(Extent{quint64(r.start) * 256, quint64(r.len) * 256}, QString("free space"));
    std::sort(used.begin(), used.end(), [](const QPair<Extent, QString> &a, const QPair<Extent, QString> &b) {
        return a.first.start < b.first.start;
    });
    for (int i = 1; i < used.size(); ++i)
        if (used[i].first.start < used[i - 1].first.start + used[i - 1].first.length)
            c->r.errors << QString("%1 and %2 overlap").arg(used[i - 1].second, used[i].second);
}

} // namespace Arc
