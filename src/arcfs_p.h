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
// arcfs_p.h - what the parts of namespace Arc share: arcfs.cpp (the disc record, identification, reading, Check),
// arcfs_dir.cpp (directories), arcfs_map.cpp (the new map) and arcfs_write.cpp (changes, new discs).
#pragma once

#include "arcfs.h"

namespace Arc {

inline quint32 le16(const char *p) { return quint8(p[0]) | quint32(quint8(p[1])) << 8; }
inline quint32 le24(const char *p) { return le16(p) | quint32(quint8(p[2])) << 16; }
inline quint32 le32(const char *p) { return le24(p) | quint32(quint8(p[3])) << 24; }
inline void put16(char *p, quint32 v) { p[0] = char(v); p[1] = char(v >> 8); }
inline void put24(char *p, quint32 v) { put16(p, v); p[2] = char(v >> 16); }
inline void put32(char *p, quint32 v) { put24(p, v); p[3] = char(v >> 24); }
inline QString hex(quint64 v, int w = 6) { return QString("&%1").arg(v, w, 16, QChar('0')).toUpper(); }

inline void putBits(char *block, quint32 p, int n, quint32 v) {
    for (int i = 0; i < n; ++i) {
        const quint32 q = p + i;
        if (i < 32 && ((v >> i) & 1)) block[q >> 3] = char(quint8(block[q >> 3]) | (1u << (q & 7)));
        else block[q >> 3] = char(quint8(block[q >> 3]) & ~(1u << (q & 7)));
    }
}

// The boot block's check byte (PRM, "Calculating the boot block's checksum byte"): an 8-bit add with carry of the
// other bytes, from the end down, starting at 0 with the carry clear.
inline quint8 bootChecksum(const QByteArray &b) {
    unsigned sum = 0, carry = 0;
    for (int i = b.size() - 2; i >= 0; --i) {
        const unsigned t = sum + quint8(b[i]) + carry;
        carry = t >> 8;
        sum = t & 0xff;
    }
    return quint8(sum);
}

} // namespace Arc
