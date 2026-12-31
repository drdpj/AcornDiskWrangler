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
// riscosunpack.h - unpacking the files in RISC OS's Spark and ArcFS archives (riscosarchive.h). QtCore only. Both use the
// PC archiver Arc's methods, and Unix compress's. Written from descriptions of the formats and checked against real
// archives (docs/disc-formats.md).
#pragma once

#include <QByteArray>
#include <QString>

namespace Acorn {
namespace Unpack {

enum Method : quint8 {                   // the low 7 bits of an entry's method byte
    StoredOld = 1, Stored = 2,
    Packed = 3,                          // runs of one byte
    Crunched = 8,                        // LZW, up to 12 bits, of the runs
    Squashed = 9,                        // LZW, up to 13 bits
    Compressed = 0x7F                    // LZW, up to 16 bits, as Unix compress
};
bool known(quint8 method);               // false: one of Arc's old ones (4 to 7), or no method at all

const quint32 MaxSize = 512u * 1024 * 1024;      // of one file: as much as the largest Acorn disc
                                                 // (and the program can count its bytes in an int, as Qt 5 does)

// A file of size bytes. bits: the longest LZW code (ArcFS keeps it in its catalogue); 0: the data's first byte says, or
// for Squashed 13. false: the data is damaged, or doesn't unpack to that size.
bool unpack(quint8 method, int bits, const QByteArray &packed, quint32 size, QByteArray *out);

// Data packed with a password, or back again: each byte exclusive-or'd with the password's next, over and over, from the
// password's byte at first.
QByteArray garble(const QByteArray &data, const QByteArray &password, int first = 0);

quint16 crc16(const char *data, int n);    // Arc's: x^16 + x^15 + x^2 + 1, low bit first, from 0

} // namespace Unpack
} // namespace Acorn
