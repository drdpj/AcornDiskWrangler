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

#include <algorithm>

namespace Arc {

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
            errs << QString("map zone %1: check byte %2, should be %3").arg(z).arg(hex(quint8(blk[0]), 2), hex(zoneCheck(blk, sec), 2));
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

void NewMap::refresh() {
    std::sort(m_frags.begin(), m_frags.end(), [](const Fragment &a, const Fragment &b) {
        return a.zone != b.zone ? a.zone < b.zone : a.bit < b.bit;
    });
    QVector<Fragment> out;
    for (const Fragment &f : std::as_const(m_frags)) {
        if (f.free && !out.isEmpty() && out.last().free && out.last().zone == f.zone && out.last().bit + out.last().bits == f.bit) {
            out.last().bits += f.bits;
            continue;
        }
        out << f;
    }
    for (Fragment &f : out) {
        quint32 lo, hi;
        zoneRange(m_rec, f.zone, &lo, &hi);
        f.start = (zoneDiscBit(m_rec, f.zone) + (f.bit - lo)) << m_rec.log2bpmb;
        f.length = quint64(f.bits) << m_rec.log2bpmb;
    }
    m_frags = out;
}

// What to take from which free fragment for need map bits: (fragment, bits). A fragment taken in part leaves a free
// fragment of at least minBits.
bool NewMap::chooseFree(quint32 need, QVector<QPair<int, quint32>> *take, QString *err) const {
    const quint32 bpmb = m_rec.bpmb(), mb = minBits();
    // the free fragments that lie on the disc, by disc address (the map's order)
    QVector<int> freeIdx;
    quint64 total = 0;
    for (int i = 0; i < m_frags.size(); ++i)
        if (m_frags[i].free && m_frags[i].start < m_rec.discSize) { freeIdx << i; total += m_frags[i].bits; }
    if (total < need) {
        *err = QString("there isn't room on the disc (%1 bytes needed, %2 free)")
                   .arg(quint64(need) * bpmb).arg(total * bpmb);
        return false;
    }
    const auto fits = [mb](quint32 have, quint32 want) { return have == want || have >= want + mb; };
    for (int i : std::as_const(freeIdx))
        if (fits(m_frags[i].bits, need)) { *take << qMakePair(i, need); return true; }
    // the first that holds it, all of it (what is over is too small to keep free)
    for (int i : std::as_const(freeIdx))
        if (m_frags[i].bits >= need) { *take << qMakePair(i, m_frags[i].bits); return true; }
    // several: the largest first
    std::stable_sort(freeIdx.begin(), freeIdx.end(),
                     [this](int a, int b) { return m_frags[a].bits > m_frags[b].bits; });
    quint32 left = need;
    for (int i : std::as_const(freeIdx)) {
        if (!left) break;
        const quint32 have = m_frags[i].bits;
        quint32 n = have <= left ? have : qMax(left, mb);
        if (!fits(have, n)) n = have;
        *take << qMakePair(i, n);
        left -= qMin(left, n);
    }
    if (left) *err = "there isn't room on the disc";
    return !left;
}

// An unused object id, from the zone of the object's first fragment (FileCore looks for an object from zone id / ids
// per zone onwards), else from any zone. 0: none.
quint32 NewMap::unusedId(int zone) const {
    const QSet<quint32> used = ids();
    const quint32 ipz = qMax<quint32>(1, m_rec.idsPerZone());
    const quint32 maxId = m_rec.idLen >= 31 ? 0x7FFFFFFFu : (1u << m_rec.idLen) - 1;
    for (int k = 0; k < m_rec.nzones; ++k) {
        const quint32 z = quint32((zone + k) % m_rec.nzones);
        for (quint32 id = qMax<quint32>(3, z * ipz); id < (z + 1) * ipz && id <= maxId; ++id)
            if (!used.contains(id)) return id;
    }
    return 0;
}

bool NewMap::allocate(quint64 bytes, quint32 *id, QString *err) {
    const quint32 bpmb = m_rec.bpmb();
    const quint32 need = qMax<quint32>(minBits(), quint32((bytes + bpmb - 1) / bpmb));
    QVector<QPair<int, quint32>> take;
    if (!chooseFree(need, &take, err)) return false;
    const quint32 got = unusedId(m_frags[take.first().first].zone);
    if (!got) { *err = "the map has no unused object id left"; return false; }
    for (const auto &t : std::as_const(take)) {
        if (t.second < m_frags[t.first].bits) {
            Fragment rest = m_frags[t.first];
            rest.bit += t.second;
            rest.bits -= t.second;
            m_frags << rest;               // stays free
        }
        Fragment &f = m_frags[t.first];
        f.bits = t.second;
        f.free = false;
        f.id = got;
    }
    refresh();
    *id = got;
    return true;
}

void NewMap::release(quint32 id) {
    for (Fragment &f : m_frags)
        if (!f.free && f.id == id) f.free = true;
    refresh();
}

QByteArray NewMap::encode() const {
    QByteArray map = m_map;
    const int sec = int(m_rec.secSize());
    for (int z = 0; z < m_rec.nzones; ++z) {
        char *blk = map.data() + z * sec;
        quint32 lo, hi;
        zoneRange(m_rec, z, &lo, &hi);
        quint32 prevFree = 8;              // the FreeLink field: the first link counts from bit 8
        bool any = false;
        putBits(blk, 8, 15, 0);
        for (const Fragment &f : m_frags) {
            if (f.zone != z) continue;
            putBits(blk, f.bit, int(f.bits), 0);
            putBits(blk, f.bit, m_rec.idLen, f.free ? 0 : f.id);
            putBits(blk, f.bit + f.bits - 1, 1, 1);
            if (f.free) {                  // the previous free fragment (or FreeLink) links on to this one
                putBits(blk, prevFree, prevFree == 8 ? 15 : m_rec.idLen, f.bit - prevFree);
                prevFree = f.bit;
                any = true;
            }
        }
        Q_UNUSED(any);
        Q_UNUSED(hi);
        if (z == 0) {
            const QByteArray r = m_rec.serialize();
            memcpy(blk + 4, r.constData(), DiscRecordBytes);
        }
        blk[0] = char(zoneCheck(blk, sec));
    }
    return map;
}

} // namespace Arc
