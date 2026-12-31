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
#include "riscosarchive.h"

#include <QFile>
#include <algorithm>

#include "riscosunpack.h"

namespace Acorn {

static const char ArcFsMark[] = "Archive";               // and the zero after it
static const qint64 MaxArchive = 1024 * 1024 * 1024;     // it is read whole
static const int ArcFsHeader = 96, ArcFsEntry = 36, SparkName = 13, MaxDepth = 100;
static const quint8 SparkMark = 0x1A, AcornBit = 0x80;
static const quint32 NoLength = 0xFFFFFFFF;              // an ArcFS folder's

static quint32 le(const QByteArray &b, qint64 at, int bytes) {
    quint32 v = 0;
    for (int k = bytes - 1; k >= 0; --k) v = v << 8 | quint8(b[int(at + k)]);
    return v;
}

// Bytes from the mark to the data: Acorn's entries have load, exec and attributes too, and method 1 has one length only
static int sparkHeaderSize(quint8 method) {
    return 25 + ((method & 0x7F) == Unpack::StoredOld ? 0 : 4) + (method & AcornBit ? 12 : 0);
}

// ------------------------------------------------------------------------------------------------ which kind

static bool plausibleName(const QByteArray &field) {
    const int n = int(field.indexOf('\0'));
    if (n <= 0) return false;
    for (int i = 0; i < n; ++i) if (quint8(field[i]) <= 32 || field[i] == 127) return false;
    return true;
}

// A Spark archive has no signature but the byte each entry starts with, so its entries are followed until one is Acorn's:
// Arc's own archives, from PCs, have the same shape and none.
static bool looksLikeSpark(QFile *f) {
    for (qint64 at = 0;;) {
        if (!f->seek(at)) return false;
        const QByteArray h = f->read(25);
        if (h.size() < 25 || quint8(h[0]) != SparkMark) return false;
        const quint8 method = quint8(h[1]), low = method & 0x7F;
        if (low == 0 || (low > Unpack::Squashed && low != Unpack::Compressed)) return false;
        if (!plausibleName(h.mid(2, SparkName))) return false;
        if (method & AcornBit) return true;
        at += sparkHeaderSize(method) + qint64(le(h, 15, 4));
        if (at >= f->size()) return false;
    }
}

RiscosArchive::Kind RiscosArchive::identify(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return None;
    if (f.read(sizeof ArcFsMark) == QByteArray(ArcFsMark, sizeof ArcFsMark)) return ArcFs;
    return looksLikeSpark(&f) ? Spark : None;
}

// ------------------------------------------------------------------------------------------------ opening

quint32 RiscosArchive::word(qint64 at, int bytes) const { return le(m_data, at, bytes); }

// A name ends at the first control character. RISC OS shows a PC's '.' as '/'.
QString RiscosArchive::nameAt(qint64 at, int max) const {
    int n = 0;
    while (n < max && quint8(m_data[int(at + n)]) >= 32 && m_data[int(at + n)] != 127) ++n;
    const QString s = QString::fromLatin1(m_data.mid(int(at), n)).replace('.', '/');
    return s.isEmpty() ? QString("_") : s;
}

bool RiscosArchive::open(const QString &path, QString *err) {
    m_entries.clear();
    m_notes.clear();
    m_passwords.clear();
    m_path = path;
    m_kind = identify(path);
    const QString what = m_kind == Spark ? "Spark" : "ArcFS";
    QFile f(path);
    if (m_kind == None) { *err = "not a Spark or ArcFS archive"; return false; }
    if (!f.open(QIODevice::ReadOnly)) { *err = f.errorString(); return false; }
    if (f.size() > MaxArchive) { *err = "this archive is too large to open"; return false; }
    m_data = f.readAll();
    if (m_kind == ArcFs) {
        if (!readArcFs(err)) return false;
        findLocked();
        return true;
    }
    if (!readSpark(0, m_data.size(), -1, 0))
        note("The archive is damaged or cut short: files after the last one listed may be missing.");
    if (m_entries.isEmpty()) { *err = "this " + what + " archive is damaged or cut short"; return false; }
    findLocked();
    return true;
}

static QString methodProblem(quint8 method) {
    return Unpack::known(method) ? QString() : QString("packed by a method that can't be read (%1)").arg(method);
}

static QDateTime dosTime(quint32 date, quint32 time) {
    return QDateTime(QDate(1980 + int(date >> 9), int(date >> 5 & 15), int(date & 31)),
                     QTime(int(time >> 11), int(time >> 5 & 63), int(time & 31) * 2));
}

// The entry whose mark is at *at, which becomes where its data starts. false: there is no whole header before end.
bool RiscosArchive::sparkHeader(qint64 *at, qint64 end, Entry *e) const {
    if (*at + 2 > end || quint8(m_data[int(*at)]) != SparkMark) return false;
    const quint8 method = quint8(m_data[int(*at + 1)]);
    const int size = sparkHeaderSize(method);
    if (*at + size > end) return false;
    e->method = method & 0x7F;
    e->acorn = method & AcornBit;
    e->name = nameAt(*at + 2, SparkName);
    e->packed = word(*at + 15);
    e->when = dosTime(word(*at + 19, 2), word(*at + 21, 2));
    e->crc = quint16(word(*at + 23, 2));
    e->size = e->method == Unpack::StoredOld ? e->packed : word(*at + 25);
    if (e->acorn) {
        e->load = word(*at + size - 12);
        e->exec = word(*at + size - 8);
        e->attributes = word(*at + size - 4) & 0xFF;
    }
    *at += size;
    e->offset = *at;
    e->problem = methodProblem(e->method);
    return true;
}

// A folder is an archive stored in the archive, and so can a file be. What tells them apart is the checksum: a file's is
// right, and a folder's is never worked out (&600B, or 0, in real archives). When the end of it is missing, a folder is
// the likelier: most archives are one folder.
bool RiscosArchive::isSparkFolder(const Entry &e, qint64 end) const {
    if (!e.acorn || e.method != Unpack::Stored || e.load >> 8 != 0xFFFDDC) return false;
    if (e.packed == 0 || e.offset >= end || quint8(m_data[int(e.offset)]) != SparkMark) return false;
    if (e.offset + e.packed > end) return true;
    return Unpack::crc16(m_data.constData() + e.offset, int(e.packed)) != e.crc;
}

// The entries from at, until the mark that ends them. false: they don't end properly before end.
bool RiscosArchive::readSpark(qint64 at, qint64 end, int parent, int depth) {
    for (;;) {
        const bool marked = at + 2 <= end && quint8(m_data[int(at)]) == SparkMark;
        if (marked && (m_data[int(at + 1)] & 0x7F) == 0) return true;
        Entry e;
        if (!sparkHeader(&at, end, &e)) return false;
        e.parent = parent;
        const bool whole = at + e.packed <= end;
        e.isDir = depth < MaxDepth && isSparkFolder(e, end);
        if (!whole && !e.isDir) e.problem = "the archive is cut short in this file";
        m_entries << e;
        if (e.isDir && !readSpark(at, qMin(end, at + e.packed), int(m_entries.size()) - 1, depth + 1) && whole)
            note("The folder " + e.name + " is damaged: files in it may be missing.");
        if (!whole) return false;
        at += e.packed;
    }
}

RiscosArchive::Entry RiscosArchive::arcFsEntry(qint64 at, qint64 dataStart) const {
    Entry e;
    e.method = quint8(m_data[int(at)]) & 0x7F;
    e.name = nameAt(at + 1, 11);
    e.size = word(at + 12);
    e.load = word(at + 16);
    e.exec = word(at + 20);
    const quint32 attributes = word(at + 24), where = word(at + 32);
    e.attributes = attributes & 0xFF;
    e.bits = int(attributes >> 8 & 0xFF);
    e.crc = quint16(attributes >> 16);
    e.hasCrc = e.crc != 0;                               // some archives have 0 for every file
    e.packed = word(at + 28);
    // the top bit alone doesn't make a folder: an empty file can have it too
    e.isDir = where >> 31 && e.packed == NoLength && e.size == NoLength;
    if (e.isDir) { e.packed = e.size = 0; return e; }
    e.offset = e.packed == 0 ? 0 : dataStart + (where & 0x7FFFFFFF);
    e.problem = methodProblem(e.method);
    if (e.problem.isEmpty() && e.offset + e.packed > m_data.size())
        e.problem = "the archive is cut short: this file's data is missing";
    return e;
}

// The entries follow one another, a folder's after it and then an end mark, so they are read in order: the pointers from
// a folder to what follows it aren't needed.
bool RiscosArchive::readArcFs(QString *err) {
    const QString damaged = "this ArcFS archive is damaged or cut short";
    if (m_data.size() < ArcFsHeader) { *err = damaged; return false; }
    const qint64 length = word(8), dataStart = word(12), format = word(24);
    if (format != 0 && format != 10) {
        *err = QString("this ArcFS archive is of a newer kind (%1), which can't be read").arg(format);
        return false;
    }
    const qint64 headersEnd = ArcFsHeader + length;
    if (length % ArcFsEntry || headersEnd > m_data.size() || dataStart < headersEnd) { *err = damaged; return false; }
    QVector<int> folders{-1};
    for (qint64 at = ArcFsHeader; at < headersEnd; at += ArcFsEntry) {
        const quint8 info = quint8(m_data[int(at)]);
        if (info == 1) continue;                         // deleted
        if (info == 0) {                                 // the end of a folder
            folders.removeLast();
            if (folders.isEmpty()) break;
            continue;
        }
        Entry e = arcFsEntry(at, dataStart);
        e.parent = folders.last();
        m_entries << e;
        if (e.isDir) folders << int(m_entries.size()) - 1;
        if (folders.size() > MaxDepth) { *err = damaged; return false; }
    }
    return true;
}

// ------------------------------------------------------------------------------------------------ reading

// The data as it is unpacked, and its checksum right (if there is one)
static bool unpacksTo(const RiscosArchive::Entry &e, const QByteArray &packed, QByteArray *out) {
    return Unpack::unpack(e.method, e.bits, packed, e.size, out)
           && (!e.hasCrc || Unpack::crc16(out->constData(), int(out->size())) == e.crc);
}

// Where LZW's longest code comes first in the data (Spark), the password's first byte goes with it, and so ArcFS, which
// keeps it elsewhere, starts at the second. nspark leaves Spark's as it is and starts after it: the checksum decides.
bool RiscosArchive::unpackWith(const Entry &e, const QByteArray &password, QByteArray *out) const {
    const QByteArray packed = m_data.mid(int(e.offset), int(e.packed));
    const bool lzw = e.method == Unpack::Crunched || e.method == Unpack::Compressed;
    if (lzw && m_kind == ArcFs) return unpacksTo(e, Unpack::garble(packed, password, 1), out);
    if (unpacksTo(e, Unpack::garble(packed, password), out)) return true;
    return lzw && unpacksTo(e, packed.left(1) + Unpack::garble(packed.mid(1), password), out);
}

bool RiscosArchive::unpackEntry(const Entry &e, QByteArray *out) const {
    if (unpacksTo(e, m_data.mid(int(e.offset), int(e.packed)), out)) return true;
    for (const QByteArray &p : m_passwords) if (unpackWith(e, p, out)) return true;
    out->clear();
    return false;
}

void RiscosArchive::findLocked() {
    quint64 left = 64 * 1024 * 1024;                     // enough for any real one, and soon done
    QByteArray data;
    for (Entry &e : m_entries) {
        if (e.isDir || !e.problem.isEmpty() || e.size > left) continue;
        left -= e.size;
        e.locked = !unpackEntry(e, &data);
    }
}

int RiscosArchive::lockedFiles() const {
    return int(std::count_if(m_entries.begin(), m_entries.end(), [](const Entry &e) { return e.locked; }));
}

int RiscosArchive::unlock(const QByteArray &password) {
    if (password.isEmpty()) return 0;
    int opened = 0;
    QByteArray data;
    for (Entry &e : m_entries) {
        if (!e.locked || !unpackWith(e, password, &data)) continue;
        e.locked = false;
        ++opened;
    }
    if (opened > 0) m_passwords << password;
    return opened;
}

bool RiscosArchive::read(int i, QByteArray *out, QString *err) const {
    if (i < 0 || i >= m_entries.size() || m_entries[i].isDir) { if (err) *err = "not a file"; return false; }
    const Entry &e = m_entries[i];
    if (!e.problem.isEmpty()) { if (err) *err = e.problem; return false; }
    if (unpackEntry(e, out)) return true;
    if (err) *err = lockedWhy();
    return false;
}

} // namespace Acorn
