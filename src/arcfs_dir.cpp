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

#include <QTimeZone>
#include <algorithm>

namespace Arc {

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
    // RISC OS 3.11 writes the name, a CR when it is shorter than ten, and leaves the rest as its buffer had it
    // (zeros in a new directory); zeros here
    nameRaw = QByteArray(NameLen, 0);
    const QByteArray l = n.toLatin1().left(NameLen);
    memcpy(nameRaw.data(), l.constData(), size_t(l.size()));
    if (l.size() < NameLen) nameRaw[l.size()] = 0x0d;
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

// FileCore folds names with the territory's upper-case table (Territory_UpperCaseTable; RISC OS 3.11's UK one, dumped
// in Arculator for arc-2): a-z to A-Z, &E0-&FE to &C0-&DE but for &F7, &FF to Y, and &82 &86 &9B to &81 &85 &9A.
quint8 Dir::upper(quint8 c) {
    if (c >= 'a' && c <= 'z') return quint8(c - 32);
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return quint8(c - 32);
    switch (c) {
    case 0xFF: return 'Y';
    case 0x82: return 0x81;
    case 0x86: return 0x85;
    case 0x9B: return 0x9A;
    default: return c;
    }
}

// The same name as FileCore takes it: compared through upper(), a control character ending a name.
int Dir::indexOf(const QString &name) const {
    const QByteArray want = name.toLatin1();
    for (int i = 0; i < entries.size(); ++i) {
        const QByteArray &have = entries[i].nameRaw;
        bool same = true;
        for (int k = 0; same && k < NameLen; ++k) {
            quint8 x = k < have.size() ? quint8(have[k]) : 0, y = k < want.size() ? quint8(want[k]) : 0;
            if (x < 32) x = 0;
            if (y < 32) y = 0;
            same = upper(x) == upper(y);
            if (!x) break;
        }
        if (same) return i;
    }
    return -1;
}

// FileCore's order: byte by byte through upper() (RISC OS 3.11 in Arculator, every Latin-1 character tried), a name
// that ends (a control character, or ten characters) before the other comes first.
bool Dir::nameLess(const QByteArray &a, const QByteArray &b) {
    for (int i = 0; i < NameLen; ++i) {
        quint8 x = i < a.size() ? quint8(a[i]) : 0, y = i < b.size() ? quint8(b[i]) : 0;
        if (x < 32) x = 0;
        if (y < 32) y = 0;
        x = upper(x);
        y = upper(y);
        if (x != y) return x < y;
        if (!x) return false;
    }
    return false;
}

void Dir::sortEntries() {
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Entry &a, const Entry &b) { return nameLess(a.nameRaw, b.nameRaw); });
}

void Dir::bumpSeq() {
    int lo = (seq & 15) + 1, hi = seq >> 4;
    if (lo > 9) { lo = 0; ++hi; }
    if (hi > 9) hi = 0;
    seq = quint8(hi << 4 | lo);
}

Dir Dir::make(quint32 ind, quint32 parent, const QString &name, const QByteArray &marker) {
    Dir d;
    d.ind = ind;
    d.parent = parent;
    d.marker = marker;
    d.seq = 0;                             // writeDir makes it 1, as RISC OS's new directories have
    Entry n;
    n.setName(name);
    d.dirName = n.nameRaw;
    d.title = QByteArray(19, 0);
    memcpy(d.title.data(), n.nameRaw.constData(), NameLen);
    return d;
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
                         .arg(hex(ind), hex(quint8(d[DirBytes - 1]), 2), hex(want, 2));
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

} // namespace Arc
