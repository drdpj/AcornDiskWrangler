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

namespace Arc {

// ------------------------------------------------------------------------------------------------- changes

// D: n 256-byte units at a 1024-byte sector boundary, from the first free run that holds them
static bool allocOld(Adfs::FsMap *m, quint32 n, quint32 *start, QString *err) {
    for (int i = 0; i < m->runs.size(); ++i) {
        const Adfs::FsMap::Run r = m->runs[i];
        const quint32 a = (r.start + 3) & ~3u;
        if (quint64(a) + n > quint64(r.start) + r.len) continue;
        QVector<Adfs::FsMap::Run> parts;
        if (a > r.start) parts << Adfs::FsMap::Run{r.start, a - r.start};
        if (a + n < r.start + r.len) parts << Adfs::FsMap::Run{a + n, r.start + r.len - (a + n)};
        if (m->runs.size() - 1 + parts.size() > Adfs::MaxFreeRuns) continue;
        m->runs.remove(i);
        for (int k = 0; k < parts.size(); ++k) m->runs.insert(i + k, parts[k]);
        *start = a;
        return true;
    }
    *err = QString("there isn't room on the disc (%1 bytes needed in one piece, %2 bytes in the largest)")
               .arg(quint64(n) * 256).arg(quint64(m->largestRun()) * 256);
    return false;
}

bool Disc::allocFile(const Dir &parent, quint64 length, quint32 *ind, QString *err) {
    if (length == 0) { *ind = m_format == Format::D ? 0 : 1; return true; }
    if (m_format == Format::D) {
        quint32 start;
        if (!allocOld(&m_oldMap, quint32((length + 1023) / 1024 * 4), &start, err)) return false;
        *ind = start;
        return flushMap(err);
    }
    const quint64 unit = quint64(m_rec.secSize()) << m_rec.shareSize;
    const quint64 rounded = (length + unit - 1) / unit * unit;
    if (rounded < m_map.minBytes()) {
        // shared: the first object of this directory's small files with room for it
        QMap<quint32, QVector<bool>> objs;           // id -> its units, true where a file has them
        for (const Entry &e : parent.entries) {
            if (e.isDir() || !e.shared() || !e.length) continue;
            const quint32 id = e.objectId();
            if (!objs.contains(id)) {
                quint64 bytes = 0;
                const auto extents = m_map.object(id);
                for (const Extent &x : extents) bytes += x.length;
                objs[id] = QVector<bool>(int(qMin<quint64>(255, bytes / unit)), false);
            }
            QVector<bool> &u = objs[id];
            const int from = int(e.ind & 0xFF) - 1, n = int((e.length + unit - 1) / unit);
            for (int k = from; k < from + n && k < u.size(); ++k) u[k] = true;
        }
        // the directory itself, or one in it, may lie in such an object: its bytes are not room either
        const auto keepDir = [&](quint32 dirInd) {
            const auto it = objs.find((dirInd >> 8) & 0x7FFF);
            if (it == objs.end()) return;
            const int from = qMax(0, int(dirInd & 0xFF) - 1), n = int((DirBytes + unit - 1) / unit);
            for (int k = from; k < from + n && k < it->size(); ++k) (*it)[k] = true;
        };
        keepDir(parent.ind);
        for (const Entry &e : parent.entries) if (e.isDir()) keepDir(e.ind);
        const int want = int(rounded / unit);
        for (auto it = objs.begin(); it != objs.end(); ++it) {
            const QVector<bool> &u = it.value();
            for (int k = 0; k + want <= u.size(); ++k) {
                bool room = true;
                for (int j = k; j < k + want && room; ++j) room = !u[j];
                if (room) { *ind = it.key() << 8 | quint32(k + 1); return true; }
            }
        }
        quint32 id;
        if (!m_map.allocate(m_map.minBytes(), &id, err)) return false;
        *ind = id << 8 | 1;
        return flushMap(err);
    }
    quint32 id;
    if (!m_map.allocate(rounded, &id, err)) return false;
    *ind = id << 8;
    return flushMap(err);
}

bool Disc::allocDir(quint32 *ind, QString *err) {
    if (m_format == Format::D) {
        quint32 start;
        if (!allocOld(&m_oldMap, DirBytes / 256, &start, err)) return false;
        *ind = start;
        return flushMap(err);
    }
    quint32 id;
    if (!m_map.allocate(DirBytes, &id, err)) return false;
    *ind = id << 8;
    return flushMap(err);
}

bool Disc::release(const Dir &parentAfter, const Entry &e, QString *err) {
    if (!e.isDir() && e.length == 0) return true;
    if (m_format == Format::D) {
        const quint32 n = e.isDir() ? DirBytes / 256 : quint32((quint64(e.length) + 1023) / 1024 * 4);
        if (!m_oldMap.release(e.ind, n, err)) return false;
        return flushMap(err);
    }
    // others still have it: a file, or a directory (its own, or one in it)
    if (((parentAfter.ind >> 8) & 0x7FFF) == e.objectId() && e.shared()) return true;
    for (const Entry &o : parentAfter.entries)
        if ((o.isDir() || o.length) && o.objectId() == e.objectId()) return true;
    if (e.objectId() <= 2) { *err = QString("object %1 belongs to the map").arg(hex(e.ind)); return false; }
    m_map.release(e.objectId());
    return flushMap(err);
}

bool Disc::writeObject(quint32 ind, const QByteArray &data, QString *err) {
    QVector<Extent> xs;
    if (!objectExtents(ind, quint64(data.size()), &xs, err)) return false;
    qint64 at = 0;
    for (const Extent &x : std::as_const(xs)) {
        if (!m_lin->write(qint64(x.start), data.mid(int(at), int(x.length)), err)) return false;
        at += qint64(x.length);
    }
    return true;
}

bool Disc::writeDir(Dir *d, QString *err) {
    if (d->entries.size() > MaxDirEntries) { *err = QString("a directory holds at most %1 entries").arg(MaxDirEntries); return false; }
    d->bumpSeq();
    d->raw = d->serialize();
    return writeObject(d->ind, d->raw, err);
}

bool Disc::setDiscName(const QString &name, QString *err) {
    QByteArray n = name.toLatin1().left(NameLen);
    if (m_format == Format::D) {
        // the old map's name, interleaved over the two sectors (as discName reads it)
        n += QByteArray(NameLen - n.size(), ' ');
        QByteArray b = m_oldMap.base;
        for (int i = 0; i < 5; ++i) { b[0xF7 + i] = n[2 * i]; b[0x1F6 + i] = n[2 * i + 1]; }
        m_oldMap.base = b;
        return flushMap(err);
    }
    m_rec.discName = n + QByteArray(NameLen - n.size(), ' ');
    return flushMap(err);
}

bool Disc::setBootOption(int opt, QString *err) {
    if (opt < 0 || opt > 3) { *err = "the boot option is 0 to 3"; return false; }
    if (m_format == Format::D) {
        m_oldMap.base[0x1FD] = char(opt);
        return flushMap(err);
    }
    m_rec.bootOption = quint8(opt);
    return flushMap(err);
}

bool Disc::flushMap(QString *err) {
    if (m_format == Format::D) {
        if (!m_lin->write(0, m_oldMap.serialize(), err)) return false;
        return reload(err);
    }
    m_map.setRecord(m_rec);
    const QByteArray enc = m_map.encode();
    if (!m_lin->write(qint64(m_mapAt), enc + enc, err)) return false;
    return reload(err);
}

static QByteArray blankD(const QString &name, quint16 discId) {
    const QByteArray n = name.toLatin1().left(NameLen);
    QByteArray img(819200, 0);
    Adfs::FsMap m;
    m.total = 3200;
    m.base = QByteArray(512, 0);
    for (int i = 0; i < 5; ++i) {
        if (2 * i < n.size()) m.base[0xF7 + i] = n[2 * i];
        if (2 * i + 1 < n.size()) m.base[0x1F6 + i] = n[2 * i + 1];
    }
    put16(m.base.data() + 0x1FB, discId);
    m.runs << Adfs::FsMap::Run{(OldMapRootAt + DirBytes) / 256, 3200 - (OldMapRootAt + DirBytes) / 256};
    img.replace(0, 512, m.serialize());
    const quint32 root = OldMapRootAt >> 8;
    img.replace(int(OldMapRootAt), DirBytes, Dir::make(root, root, name, "Nick").serialize());
    return img;
}

// As *Format writes them: E one zone at 0; F (hd) four, the map in zone 2.
static DiscRecord blankRecord(bool hd, const QString &name, quint16 discId) {
    const QByteArray n = name.toLatin1().left(NameLen);
    DiscRecord r;
    r.log2SecSize = 10;
    r.secsPerTrack = hd ? 10 : 5;
    r.heads = 2;
    r.density = hd ? 4 : 2;
    r.idLen = 15;
    r.log2bpmb = hd ? 6 : 7;
    r.skew = 1;
    r.bootOption = 0;
    r.lowSector = 0;
    r.nzones = hd ? 4 : 1;
    r.zoneSpare = hd ? 0x640 : 0x520;
    r.root = hd ? 0x209 : 0x203;
    r.discSize = hd ? 1638400 : 819200;
    r.discId = discId;
    r.discName = n + QByteArray(NameLen - n.size(), ' ');
    return r;
}

// Zone z of a blank disc's map, in its block blk (zeros).
static void blankZone(const DiscRecord &r, int z, char *blk) {
    const int sec = int(r.secSize()), mapZone = r.nzones / 2;
    quint32 lo, hi;
    NewMap::zoneRange(r, z, &lo, &hi);
    quint32 freeFrom = lo, freeTo = hi;
    auto object = [&](quint32 at, quint32 bits, quint32 id) {
        putBits(blk, at, r.idLen, id);
        putBits(blk, at + bits - 1, 1, 1);
    };
    // object 2: on F the boot block's part of the disc (the first 4K), and in the map's zone both copies of the
    // map and the root directory
    if (z == 0 && r.nzones > 1) {
        const quint32 bits = 0x1000u >> r.log2bpmb;
        object(lo, bits, 2);
        freeFrom = lo + bits;
    }
    if (z == mapZone) {
        const quint32 bits = quint32((2 * quint64(sec * r.nzones) + DirBytes) >> r.log2bpmb);
        object(freeFrom, bits, 2);
        freeFrom += bits;
    }
    // object 1: what the last zone maps past the disc's end
    const quint64 zoneEnd = NewMap::zoneDiscBit(r, z) + (hi - lo), discBits = r.discSize >> r.log2bpmb;
    if (zoneEnd > discBits) {
        freeTo = hi - quint32(zoneEnd - discBits);
        object(freeTo, hi - freeTo, 1);
    }
    putBits(blk, freeFrom + (freeTo - freeFrom) - 1, 1, 1);      // one free fragment, the zone's free chain
    putBits(blk, 8, 15, freeFrom - 8);
    blk[2] = char(quint8(blk[2]) | 0x80);                          // FreeLink's top bit, as RISC OS has it
    blk[3] = char(z == r.nzones - 1 ? 0xFF : 0);                   // CrossCheck: the zones' EOR to &FF
    if (z == 0) memcpy(blk + 4, r.serialize().constData(), DiscRecordBytes);
    blk[0] = char(NewMap::zoneCheck(blk, sec));
}

// F's boot block: an empty defect list (its end mark), the disc record without its id and name, the check byte.
static QByteArray blankBootBlock(DiscRecord r) {
    QByteArray bb(512, 0);
    bb[3] = char(0x20);
    r.discId = 0;
    r.discName = QByteArray(NameLen, 0);
    QByteArray rec = r.serialize();
    for (int k = 0; k < NameLen; ++k) rec[22 + k] = 0;
    bb.replace(0x1C0, DiscRecordBytes, rec);
    bb[511] = char(bootChecksum(bb));
    return bb;
}

static QByteArray blankNewMap(bool hd, const QString &name, quint16 discId) {
    const DiscRecord r = blankRecord(hd, name, discId);
    const int sec = int(r.secSize());
    QByteArray img(int(r.discSize), 0), map(sec * r.nzones, 0);
    for (int z = 0; z < r.nzones; ++z) blankZone(r, z, map.data() + z * sec);
    const int mapAt = int(NewMap::zoneDiscBit(r, r.nzones / 2) << r.log2bpmb);
    img.replace(mapAt, map.size(), map);
    img.replace(mapAt + map.size(), map.size(), map);
    img.replace(mapAt + 2 * map.size(), DirBytes, Dir::make(r.root, r.root, name, "Nick").serialize());
    if (hd) img.replace(int(BootBlockAt), 512, blankBootBlock(r));
    return img;
}

// A blank disc as RISC OS 3.11's *Format leaves it (compared byte for byte with discs it formatted in Arculator; only
// the disc id, which *Format takes from the clock, differs). The disc name: zeros after it in the old map (D), spaces
// in the disc record (E, F); the root directory has it as its title and name, then a CR and zeros, sequence number 0.
QByteArray Disc::blank(Format f, const QString &name, quint16 discId, QString *err) {
    if (f == Format::D) return blankD(name, discId);
    if (f == Format::E || f == Format::F) return blankNewMap(f == Format::F, name, discId);
    *err = formatName(f) + " discs can't be made";
    return QByteArray();
}

} // namespace Arc
