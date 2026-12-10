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
// arcfs.h - the Archimedes' ADFS floppies: D (old map, new directories), E and F (new map, new directories), as
// RISC OS's FileCore keeps them. E+ and F+ (RISC OS 4's big directories) are recognised but not opened yet; hard
// discs of these formats are not opened (floppy images only, owner, 10 Dec 2026).
//
// Facts from the RISC OS 3 Programmer's Reference Manual (FileCore chapter, and its RISC OS 3.6 addendum for
// share_size) and Acorn's FileCore source (1998) where the manual leaves a point open; docs/disc-formats.md says
// which, and how each was checked against RISC OS 3.11 itself.
//
//   D  800K, 5 x 1024-byte sectors a track, 80 tracks, sides interleaved. The old map (as ADFS L's, in 256-byte
//      units) in disc address 0-&1FF; the root directory at &400 (2048 bytes).
//   E  800K, the same shape. A new map of one zone at disc address 0, a second copy after it; the root directory in
//      object 2 after them (&203: two sectors in).
//   F  1.6M, 10 x 1024-byte sectors a track (high density). A boot block at &C00 whose disc record says where the
//      map is: at the start of the middle zone (nzones / 2), the copy after it, then the root directory.
//
// A floppy image holds the disc in disc address order (track 0 side 0, track 0 side 1, ...), so these discs are
// read through a dw::device::Linear with no side translation: byte n of the Linear is disc address n.
//
// Nothing here writes to the image except through the Linear, which stages every change in the container; the
// window and acorndw save through Image::commit as for every other disc (rules 1-4 of AGENTS.md).
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <diskwrangler/device/linear.h>
#include <diskwrangler/fs/volume.h>

#include "adfs.h"

namespace Arc {

const int DirBytes = 2048;                 // a new directory (D, E, F)
const int MaxDirEntries = 77;
const int EntryBytes = 26;
const int DirTailBytes = 41;               // last-entry marker .. check byte
const int NameLen = 10;
const int DiscRecordBytes = 60;
const quint32 BootBlockAt = 0xC00;         // F (and hard discs): the boot block, its disc record at &1C0 in it
const quint32 OldMapRootAt = 0x400;        // D: the root directory, after the old map's sector

enum class Format { None, D, E, F, EPlus, FPlus };
QString formatName(Format f);              // "ADFS E", "ADFS F+"
bool isBig(Format f);                      // E+ / F+: big directories (RISC OS 4), not opened yet

// The disc record (PRM, "Disc record"; RISC OS 3.6 adds share_size and big_flag; RISC OS 4 the format version and
// the root directory's size, the bytes that mark E+ and F+).
struct DiscRecord {
    quint8 log2SecSize = 10, secsPerTrack = 5, heads = 2, density = 2, idLen = 15, log2bpmb = 7, skew = 1,
           bootOption = 0, lowSector = 0, nzones = 1;
    quint16 zoneSpare = 0;
    quint32 root = 0, discSize = 0;
    quint16 discId = 0;
    QByteArray discName = QByteArray(10, ' ');
    quint8 shareSize = 0, bigFlag = 0, formatVersion = 0;
    quint32 rootSize = 0;
    QByteArray raw;                        // the 60 bytes as read (kept: reserved bytes are written back as found)

    static bool parse(const QByteArray &b, DiscRecord *out);
    bool plausible() const;                // sizes a floppy or FileCore can have
    QByteArray serialize() const;
    quint32 secSize() const { return 1u << log2SecSize; }
    quint32 secBits() const { return secSize() * 8; }
    quint32 zoneBits() const { return secBits() - zoneSpare; }        // allocation bits in a whole zone
    quint32 idsPerZone() const { return zoneBits() / (idLen + 1u); }
    quint32 bpmb() const { return 1u << log2bpmb; }
    QString name() const;                  // the disc name, trimmed
};

// One 26-byte entry of a new directory: name (control character terminated, top-bit characters allowed), load,
// exec, length, indirect disc address, attributes.
struct Entry {
    enum Att : quint8 { R = 1, W = 2, L = 4, D = 8, PR = 0x10, PW = 0x20 };   // as on the disc (locked is bit 2)
    QByteArray nameRaw = QByteArray(NameLen, 0x0d);
    quint32 load = 0, exec = 0, length = 0, ind = 0;
    quint8 atts = 0;

    QString name() const;                  // Latin-1, as RISC OS's character set agrees with it for names
    void setName(const QString &n);
    bool isDir() const { return atts & D; }
    bool has(Att a) const { return atts & a; }
    bool hasStamp() const { return (load & 0xFFF00000u) == 0xFFF00000u; }
    quint32 fileType() const { return (load >> 8) & 0xFFF; }
    QDateTime stamp() const;
    // OS_File's attributes (FileCore's ReadExtAtts): the locked bit moves from bit 2 to 3, bits 4-7 pass through as
    // they are (RISC OS 3 gives 6 and 7 no meaning, but real discs have them set and RISC OS reports them), and a
    // directory has no R or W.
    quint8 osAttributes() const {
        const quint8 a = isDir() ? (atts & (L | D | 0xF0)) : atts;
        return quint8((a & 3) | ((a & 4) << 1) | (a & 0xF0));
    }
};

// A new directory (2048 bytes, 77 entries): header, entries, tail (PRM, "Directories").
struct Dir {
    quint32 ind = 0;                       // where it is (the indirect disc address its parent's entry gives)
    quint8 seq = 0;                        // StartMasSeq = EndMasSeq
    QByteArray marker = "Nick";            // "Hugo" or "Nick" at both ends
    QVector<Entry> entries;
    quint32 parent = 0;
    QByteArray title = QByteArray(19, 0x0d), dirName = QByteArray(NameLen, 0x0d);
    QByteArray raw;                        // as read: the unused bytes are written back as they were

    QString titleText() const;
    int indexOf(const QString &name) const;          // case-insensitive, as FileCore compares names
    void sortEntries();                              // FileCore keeps a directory sorted, case-insensitively
    QByteArray serialize() const;                    // with its check byte
    static quint8 checkByte(const QByteArray &raw, int nEntries);
    // Problems that make it unreadable go to *err (false); others (a check byte that is wrong) to *problems.
    static bool parse(quint32 ind, const QByteArray &raw, Dir *out, QStringList *problems, QString *err);
};

// A piece of a disc object: a byte range of the disc.
struct Extent {
    quint64 start = 0, length = 0;
};

// The new map (E, F): zones of allocation bits; each fragment an id (idlen bits, LSB first), zeros, a 1 bit.
class NewMap {
public:
    struct Fragment {
        int zone = 0;
        quint32 bit = 0;                   // its first bit inside its map block
        quint32 bits = 0;                  // its length in map bits
        quint32 id = 0;                    // the object's id; for a free fragment, the link to the next
        bool free = false;
        quint64 start = 0, length = 0;     // on the disc, in bytes
    };
    bool parse(const QByteArray &map, const DiscRecord &rec, QStringList *errors);
    const QVector<Fragment> &fragments() const { return m_frags; }
    // An object's fragments in FileCore's order: from zone id / ids per zone (object 2: the map's zone) upwards,
    // wrapping round.
    QVector<Extent> object(quint32 id) const;
    quint64 freeBytes() const;
    quint64 largestFree() const;
    QSet<quint32> ids() const;                       // every allocated id (1, 2 and objects)
    static quint8 zoneCheck(const char *block, int secSize);   // PRM, Calculating ZoneCheck
    // The first allocation bit of zone z across the whole disc, and the range of allocation bits inside its block.
    static quint64 zoneDiscBit(const DiscRecord &rec, int z);
    static void zoneRange(const DiscRecord &rec, int z, quint32 *lo, quint32 *hi);

private:
    QByteArray m_map;
    DiscRecord m_rec;
    QVector<Fragment> m_frags;
};

// What a file holds that the identification sees.
struct Found {
    Format format = Format::None;
    QString why;                           // E+ / F+, or a hard disc: why it isn't opened
    DiscRecord rec;
};
// What kind of Archimedes floppy the first bytes of an image say it is (read is given the disc's bytes, in disc
// address order: at least the first 0x1000 bytes, and the map). size: the image's size.
Found identify(const std::function<QByteArray(quint64 off, int len)> &read, quint64 size);

// An opened D, E or F floppy, over the disc's Linear (staged writes included in every read).
class Disc {
public:
    bool attach(dw::device::Linear *lin, quint64 size, QString *err);
    void detach();
    bool attached() const { return m_lin != nullptr; }
    dw::device::Linear *linear() const { return m_lin; }
    Format format() const { return m_format; }
    bool newMap() const { return m_format != Format::D; }
    const DiscRecord &record() const { return m_rec; }
    quint64 size() const { return m_size; }
    quint32 rootInd() const { return m_root; }
    QString discName() const;
    int bootOption() const;

    bool readDir(quint32 ind, Dir *d, QString *err) const;
    bool readFile(const Entry &e, QByteArray *out, QString *err) const;
    // Where an object's bytes are on the disc: its pieces (for the disc map), length bytes from its start.
    bool extents(quint32 ind, quint64 length, QVector<Extent> *out, QString *err) const;
    // The parts of the disc the map keeps for itself: the new map's object 2 up to the root directory (boot block,
    // both copies of the map), or the old map.
    QVector<Extent> mapExtents() const;
    QVector<Extent> freeExtents() const;
    quint64 freeBytes() const;
    quint64 largestFree() const;
    const NewMap &newMapData() const { return m_map; }

    dw::fs::Report check() const;          // the map and the whole directory tree
    bool reload(QString *err);             // read the map again from the (staged) disc

private:
    bool readBytes(quint64 off, quint64 len, QByteArray *out, QString *err) const;
    bool objectExtents(quint32 ind, quint64 length, QVector<Extent> *out, QString *err) const;

    dw::device::Linear *m_lin = nullptr;
    quint64 m_size = 0;
    Format m_format = Format::None;
    DiscRecord m_rec;
    quint32 m_root = 0;
    quint64 m_mapAt = 0;                   // E, F: where the map's first copy is
    QByteArray m_mapRaw;                   // both copies as read
    NewMap m_map;
    Adfs::FsMap m_oldMap;                  // D
    QStringList m_mapErrors;
};

} // namespace Arc
