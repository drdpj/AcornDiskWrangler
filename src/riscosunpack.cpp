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
#include "riscosunpack.h"

#include <QVector>

namespace Acorn {
namespace Unpack {

bool known(quint8 method) {
    return method == StoredOld || method == Stored || method == Packed || method == Crunched
        || method == Squashed || method == Compressed;
}

quint16 crc16(const char *data, int n) {
    static const QVector<quint16> table = [] {
        QVector<quint16> t(256);
        for (int i = 0; i < 256; ++i) {
            quint16 c = quint16(i);
            for (int k = 0; k < 8; ++k) c = quint16(c & 1 ? c >> 1 ^ 0xA001 : c >> 1);
            t[i] = c;
        }
        return t;
    }();
    quint16 crc = 0;
    for (int i = 0; i < n; ++i) crc = quint16(crc >> 8 ^ table[(crc ^ quint8(data[i])) & 0xFF]);
    return crc;
}

QByteArray garble(const QByteArray &data, const QByteArray &password, int first) {
    QByteArray out = data;
    char *p = out.data();
    for (int i = 0; i < int(out.size()); ++i) p[i] = char(p[i] ^ password.at((i + first) % int(password.size())));
    return out;
}

// ArcFS pads the packed data with zeros, which unpack to a few zeros more than the file.
static const quint32 MaxPadding = 64;

static bool dropPadding(QByteArray *out, quint32 size) {
    for (int i = size; i < out->size(); ++i) if (out->at(i) != 0) return false;
    if (quint32(out->size()) > size) out->truncate(int(size));
    return quint32(out->size()) == size;
}

// Runs: &90 n is the byte before it, n in all; &90 0 is &90 itself.
static bool expandRuns(const QByteArray &in, quint32 size, QByteArray *out) {
    const char Mark = char(0x90);
    char last = 0;
    out->clear();
    for (int i = 0; i < in.size(); ++i) {
        int n = 1;
        if (in[i] != Mark) {
            last = in[i];
        } else {
            if (++i == in.size()) return false;
            const int count = quint8(in[i]);
            if (count == 0) last = Mark;
            else n = count - 1;
        }
        if (quint32(out->size()) + quint32(n) > size + MaxPadding) return false;
        out->append(n, last);
    }
    return true;
}

// The codes of an LZW stream: 9 bits at first, low bit first. They are written eight at a time, so that when their
// length changes, what is left of the eight is skipped.
class CodeReader {
public:
    CodeReader(const QByteArray &data, int from) : m_data(data), m_group(from) {}
    int bits() const { return m_bits; }
    void setBits(int bits) {
        if (m_used > 0) m_group += m_bits;               // eight codes of m_bits bits are m_bits bytes
        m_used = 0;
        m_bits = bits;
    }
    int next() {                                         // -1: the end
        const int bit = int(m_used) * m_bits, at = m_group + bit / 8;
        const int shift = int(bit % 8);
        if (at + (shift + m_bits + 7) / 8 > m_data.size()) return -1;
        quint32 v = 0;
        for (int k = 0; k * 8 < shift + m_bits; ++k) v |= quint32(quint8(m_data[at + k])) << (8 * k);
        if (++m_used == 8) { m_used = 0; m_group += m_bits; }
        return int(v >> shift & ((1u << m_bits) - 1));
    }

private:
    const QByteArray &m_data;
    int m_group;                                   // where the eight codes being read start
    int m_used = 0, m_bits = 9;
};

// LZW as Unix compress has it: code 256 clears the table. Stops with false at more than limit bytes.
static bool expandLzw(const QByteArray &in, int from, int maxBits, quint64 limit, QByteArray *out) {
    const int Clear = 256, First = 257, tableSize = 1 << maxBits;
    QVector<quint16> prefix(tableSize);
    QByteArray suffix(tableSize, 0), text;
    CodeReader codes(in, from);
    int free = First, before = -1;                       // the next code to be defined; the code before (-1: none yet)
    char firstByte = 0;
    out->clear();
    for (;;) {
        if (free > (1 << codes.bits()) - 1 && codes.bits() < maxBits) codes.setBits(codes.bits() + 1);
        const int code = codes.next();
        if (code < 0) return true;
        if (code == Clear) {
            free = First;
            before = -1;
            codes.setBits(9);
            continue;
        }
        if (before < 0 ? code > 255 : code > free || (code == free && free == tableSize)) return false;
        text.clear();                                    // the code's bytes, last first
        int c = code;
        if (before >= 0 && code == free) { text.append(firstByte); c = before; }      // the one about to be defined
        for (; c > 255; c = prefix[c]) text.append(suffix[c]);
        firstByte = char(c);
        text.append(firstByte);
        if (quint64(out->size()) + quint64(text.size()) > limit) return false;
        for (int k = int(text.size()); k > 0; --k) out->append(text[k - 1]);
        if (before >= 0 && free < tableSize) {
            prefix[free] = quint16(before);
            suffix[free++] = firstByte;
        }
        before = code;
    }
}

bool unpack(quint8 method, int bits, const QByteArray &packed, quint32 size, QByteArray *out) {
    out->clear();
    if (!known(method) || size > MaxSize) return false;
    if (method == StoredOld || method == Stored) *out = packed;
    else if (method == Packed && !expandRuns(packed, size, out)) return false;
    if (method == Crunched || method == Squashed || method == Compressed) {
        int from = 0;
        if (bits == 0 && method == Squashed) bits = 13;
        if (bits == 0 && !packed.isEmpty()) { bits = quint8(packed[0]) & 0x1F; from = 1; }
        if (packed.size() > from && (bits < 9 || bits > 16)) return false;
        // of a crunched file LZW gives the runs: at worst &90 0 for each byte
        const quint64 limit = quint64(size) * (method == Crunched ? 2 : 1) + MaxPadding;
        QByteArray plain;
        if (packed.size() > from && !expandLzw(packed, from, bits, limit, &plain)) return false;
        if (method != Crunched) *out = plain;
        else if (!expandRuns(plain, size, out)) return false;
    }
    return dropPadding(out, size);
}

} // namespace Unpack
} // namespace Acorn
