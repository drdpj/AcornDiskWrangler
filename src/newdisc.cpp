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
#include "newdisc.h"

#include <QFile>
#include <diskwrangler/app/clock.h>
#include <QSaveFile>
#include <QDateTime>
#include <deque>
#include <diskwrangler/fs/dfs/dfs.h>
#include <diskwrangler/fs/fat/fat.h>
#include <diskwrangler/fs/presets.h>
#include <diskwrangler/tape/records.h>
#include <diskwrangler/tape/tapefile.h>

#include "adfs.h"
#include "arcfs.h"
#include <diskwrangler/fs/dfs/dfs.h>
#include "diskformat.h"
#include <diskwrangler/fs/fat/fat.h>

using namespace Adfs;

namespace NewDisc {

// This program's own presets: ADFS, and the DOS Plus 640K disc (an ADFS disc too, made around Acorn's DOSBOOT).
static void addOwnPresets(dw::fs::PresetRegistry &r) {
    struct P { const char *id, *name, *suffix; int cyls, heads; };
    static const P adfs[] = {
        {"adfs-s", "ADFS S - 160K, 40 track, single-sided", "ads", 40, 1},
        {"adfs-m", "ADFS M - 320K, 80 track, single-sided", "adm", 80, 1},
        {"adfs-l", "ADFS L - 640K, 80 track, double-sided", "adl", 80, 2},
    };
    for (const P &a : adfs) {
        dw::fs::Preset p;
        p.id = a.id;
        p.name = a.name;
        p.fsId = "adfs";
        p.source = "acorn";
        p.cylinders = a.cyls;
        p.heads = a.heads;
        p.sectors = 16;
        p.sectorSize = 256;
        p.bytes = quint64(a.cyls) * quint64(a.heads) * 16 * 256;
        p.containers = QStringList{"raw", "imd", "edsk", "dsk"};
        p.suffix = a.suffix;
        p.doubleSided = p.sideOrder = a.heads == 2;
        p.titleWhat = "Disc name";
        p.titleMax = 10;
        r.add(p);
    }
    // The Archimedes' floppies (series arc-2), as RISC OS 3.11's *Format makes them: always in disc-address order
    // (the sides interleaved), so there is no side order to choose
    static const P arc[] = {
        {"adfs-d", "ADFS D - 800K, RISC OS (old map, 77-entry directories)", "adf", 80, 2},
        {"adfs-e", "ADFS E - 800K, RISC OS (new map)", "adf", 80, 2},
        {"adfs-f", "ADFS F - 1.6M, RISC OS high density (new map)", "adf", 80, 2},
    };
    for (const P &a : arc) {
        dw::fs::Preset p;
        p.id = a.id;
        p.name = a.name;
        p.fsId = "adfs";
        p.source = "acorn";
        p.cylinders = a.cyls;
        p.heads = a.heads;
        p.sectors = QByteArray(a.id) == "adfs-f" ? 10 : 5;
        p.sectorSize = 1024;
        p.bytes = quint64(a.cyls) * quint64(a.heads) * quint64(p.sectors) * 1024;
        p.containers = QStringList{"raw", "imd"};
        p.suffix = a.suffix;
        p.doubleSided = true;
        p.sideOrder = false;
        p.titleWhat = "Disc name";
        p.titleMax = 10;
        r.add(p);
    }
    dw::fs::Preset h;
    h.id = "dos-640";
    h.name = "Acorn DOS Plus 640K (ADFS-compatible, with DOSBOOT)";
    h.fsId = "fat";
    h.source = "acorn";
    h.cylinders = 80;
    h.heads = 2;
    h.sectors = 16;
    h.sectorSize = 256;
    h.bytes = 655360;
    h.containers = QStringList{"raw", "imd", "edsk", "dsk"};
    h.suffix = "adl";
    h.doubleSided = h.sideOrder = true;
    h.titleWhat = "Volume label";
    h.titleMax = 11;
    h.notes = "An ADFS disc whose boot track holds DOSBOOT, with the DOS Plus filesystem after it; the boot code is "
              "copied from an existing DOS Plus 640K disc or a DOSBOOT file";
    h.extra["needsDosboot"] = true;
    r.add(h);
    dw::fs::Preset t;                                   // a cassette tape: no size, no sides, no title
    t.id = "uef";
    t.name = "Tape (UEF) - BBC Micro and Electron cassette";
    t.fsId = "cfs";
    t.source = "acorn";
    t.containers = QStringList{"uef"};
    t.suffix = "uef";
    t.notes = "A UEF tape image (gzip), to which files are saved as the BBC Micro's MOS saves them";
    r.add(t);
}

void addPresets(dw::fs::PresetRegistry &r) {
    addOwnPresets(r);
    dw::dfs::addPresets(r);
    dw::fat::addPresets(r);
}

// What this program offers, in its order, and the type create() makes for each.
static const struct { Type type; const char *id; } offered[] = {
    {AdfsS, "adfs-s"}, {AdfsM, "adfs-m"}, {AdfsL, "adfs-l"}, {ArcD, "adfs-d"}, {ArcE, "adfs-e"}, {ArcF, "adfs-f"},
    {DfsSs40, "dfs-ss40"}, {DfsSs80, "dfs-ss80"}, {DfsDs40, "dfs-ds40"}, {DfsDs80, "dfs-ds80"},
    {WatSs40, "wat-ss40"}, {WatSs80, "wat-ss80"}, {WatDs40, "wat-ds40"}, {WatDs80, "wat-ds80"},
    {AtomSs40, "atom-ss40"}, {AtomSs80, "atom-ss80"}, {AtomDs40, "atom-ds40"}, {AtomDs80, "atom-ds80"},
    {Acorn800, "dos-800"}, {Acorn640, "dos-640"},
    {Pc360, "pc-360"}, {Pc720, "pc-720"}, {Pc1200, "pc-1200"}, {Pc1440, "pc-1440"}, {Uef, "uef"}};

const QVector<TypeInfo> &types() {
    static const QVector<TypeInfo> t = [] {
        dw::fs::PresetRegistry &r = dw::fs::presets();
        addPresets(r);
        static std::deque<QByteArray> text;             // what the TypeInfos' strings point at, for the program's life
        auto keep = [](const QString &s) { text.push_back(s.toUtf8()); return text.back().constData(); };
        QVector<TypeInfo> v;
        for (const auto &o : offered) {
            const dw::fs::Preset *p = r.find(QString::fromLatin1(o.id));
            if (!p) continue;
            v.append({o.type, keep(p->name), keep(p->suffix), p->sideOrder, p->titleMax, keep(p->titleWhat), keep(p->id)});
        }
        return v;
    }();
    return t;
}

const TypeInfo &info(Type t) {
    for (const TypeInfo &i : types())
        if (i.type == t) return i;
    return types().first();
}

static void put16(char *p, quint32 v) { p[0] = char(v & 0xFF); p[1] = char((v >> 8) & 0xFF); }

// A DOS boot sector with a full BPB for a PC floppy; not bootable (the code just asks the BIOS to try the next
// boot device).
static QByteArray pcBootSector(const dw::fat::Params &p, quint32 spt, quint32 heads) {
    QByteArray b(512, 0);
    char *s = b.data();
    s[0] = char(0xEB); s[1] = 0x3C; s[2] = char(0x90);              // jmp 0x3E
    memcpy(s + 3, "MSDOS5.0", 8);                                    // the OEM name most DOS versions expect
    put16(s + 0x0B, p.bps);
    s[0x0D] = char(p.spc);
    put16(s + 0x0E, p.res);
    s[0x10] = char(p.nfats);
    put16(s + 0x11, p.rootEnt);
    put16(s + 0x13, p.total);
    s[0x15] = char(p.media);
    put16(s + 0x16, p.spf);
    put16(s + 0x18, spt);
    put16(s + 0x1A, heads);
    s[0x24] = 0x00;                                                  // drive 0
    s[0x26] = 0x29;                                                  // extended BPB follows
    quint32 serial = quint32(dw::now().toMSecsSinceEpoch() & 0xFFFFFFFF);   // dw::now(): repeatable under SOURCE_DATE_EPOCH
    for (int i = 0; i < 4; ++i) s[0x27 + i] = char((serial >> (8 * i)) & 0xFF);
    memcpy(s + 0x2B, "NO NAME    ", 11);
    memcpy(s + 0x36, "FAT12   ", 8);
    s[0x3E] = char(0xCD); s[0x3F] = 0x18;                            // int 18h: no bootable disc here
    s[0x40] = char(0xEB); s[0x41] = char(0xFE);                      // jmp $
    s[0x1FE] = 0x55; s[0x1FF] = char(0xAA);
    return b;
}

// Empty FAT(s): media byte, then the two reserved FAT12 entries.
static void putFats(QByteArray &img, const dw::fat::Params &p, quint64 fatOff) {
    for (quint32 i = 0; i < p.nfats; ++i) {
        char *f = img.data() + fatOff + quint64(i) * p.spf * p.bps;
        f[0] = char(p.media); f[1] = char(0xFF); f[2] = char(0xFF);
    }
}

static bool printable(const QString &t, QString *err) {
    for (QChar c : t)
        if (c.unicode() < 0x20 || c.unicode() > 0x7E) {
            *err = QString("character '%1' cannot be used in the title").arg(c);
            return false;
        }
    return true;
}

// Track 0 side 0 of a DOS Plus 640K disc (16 x 256 bytes, the same place in either side order): free space map
// (2720 sectors, nothing free, so ADFS never allocates over the DOS data), root directory "Acorn DOS Boot Disc"
// holding DOSBOOT (WR, load/exec &04000000), and DOSBOOT itself at sectors 7-15 - as on Acorn's own discs.
static bool hybridBootTrack(const QString &src, QByteArray *track, QString *err) {
    QFile f(src);
    if (src.isEmpty() || !f.open(QIODevice::ReadOnly)) {
        *err = "choose a DOS Plus 640K disc image, or a DOSBOOT file, to copy the boot code from";
        return false;
    }
    qint64 size = f.size();
    DiskInfo di = detectDisk(src);
    if (di.kind == DiskInfo::AdfsDosHybrid) {
        *track = f.read(4096);
        Dir d;
        QString e;
        if (track->size() != 4096 || !Dir::parse(RootSector, track->mid(2 * 256, DirBytes), &d, &e) || d.indexOf("dosboot") < 0) {
            *err = src + " has no DOSBOOT file in its ADFS catalogue";
            return false;
        }
        return true;
    }
    if (size < 1 || size > MaxDosBoot || di.kind != DiskInfo::Unknown) {
        *err = QString("%1 is neither a DOS Plus 640K disc image nor a DOSBOOT file (at most %2 bytes)")
                   .arg(src, QString::number(MaxDosBoot));
        return false;
    }
    QByteArray boot = f.readAll();
    QByteArray img = makeBlankImage(2720, QString(), false).left(4096);
    Dir d;
    QString e;
    if (!Dir::parse(RootSector, img.mid(2 * 256, DirBytes), &d, &e)) { *err = "internal error: " + e; return false; }
    QByteArray title = QByteArray("Acorn DOS Boot Disc");               // fills the 19-byte title field exactly
    memcpy(d.tail.data() + 14, title.constData(), 19);
    Entry x;
    x.setName("dosboot");
    x.setFlag(Entry::R, true);
    x.setFlag(Entry::W, true);
    x.load = x.exec = 0x04000000;
    x.length = quint32(boot.size());
    x.sin = FirstDataSector;                                          // sector 7
    x.seq = d.seq;
    d.entries.append(x);
    QByteArray dir = d.serialize();
    memcpy(img.data() + 2 * 256, dir.constData(), size_t(dir.size()));
    memcpy(img.data() + FirstDataSector * 256, boot.constData(), size_t(boot.size()));
    *track = img;
    return true;
}

// A blank disc being made: its bytes in its own sector numbering, and what it must be detected as.
struct Blank {
    QByteArray img;
    dw::device::SideOrder sides;
    DiskInfo::Kind kind = DiskInfo::Unknown;
    dw::fat::Format fmt = dw::fat::FmtPc720;
    bool dosLabel = false;                       // its title is a FAT volume label
};

static bool is40Track(Type t) {
    return t == DfsSs40 || t == DfsDs40 || t == WatSs40 || t == WatDs40 || t == AtomSs40 || t == AtomDs40;
}

static bool isDoubleSidedDfs(Type t) {
    return t == DfsDs40 || t == DfsDs80 || t == WatDs40 || t == WatDs80 || t == AtomDs40 || t == AtomDs80;
}

static void setSides(Blank *b, int trackBytes, bool sideFirst = false, int cylinders = 80) {
    b->sides.trackBytes = trackBytes;
    b->sides.cylinders = cylinders;
    b->sides.sideFirst = sideFirst;
}

// A tape: a file of chunks, made and checked by the core's tape module.
static bool createTape(const QString &path, const QString &title, QString *err) {
    if (!title.isEmpty()) { *err = "a tape has no title"; return false; }
    dw::tape::TapeFile tape;
    tape.createBlank(dw::tape::Kind::Uef, true);
    if (!tape.setChunks({dw::tape::uef::text(0x0000, "Acorn Disk Wrangler")}, err) || !tape.saveAs(path, true, err))
        return false;
    if (detectDisk(path).kind != DiskInfo::Tape) {
        QFile::remove(path);
        *err = "internal error: the new tape was not detected as one";
        return false;
    }
    return true;
}

static void blankAdfs(Type t, const QString &title, Blank *b) {
    b->img = makeBlankImage(t == AdfsS ? 640 : t == AdfsM ? 1280 : 2560, title);
    if (t == AdfsL) setSides(b, 4096, true);                  // ADFS L counts side 0 first
    b->kind = DiskInfo::Adfs;
}

// An Atom disc's catalogue is the one the Atom's FORMAT writes: no files and the size (its title bytes are whatever its
// buffer held; zeros here).
static void blankDfs(Type t, Blank *b) {
    const bool ds = isDoubleSidedDfs(t);
    const bool wat = t == WatSs40 || t == WatSs80 || t == WatDs40 || t == WatDs80;
    const int tracks = is40Track(t) ? 40 : 80, sec = tracks * 10;
    b->img = QByteArray(sec * 256 * (ds ? 2 : 1), 0);
    for (int side = 0; side < (ds ? 2 : 1); ++side) {
        char *cat = b->img.data() + (side ? 10 * 256 : 0);   // each side's catalogue is on its own track 0
        cat[256 + 6] = char((sec >> 8) & 3);                 // boot option 0, sector count
        cat[256 + 7] = char(sec & 0xFF);
        if (wat) {                                           // Watford's second catalogue in sectors 2-3
            for (int i = 0; i < 8; ++i) cat[512 + i] = char(0xAA);
            cat[768 + 6] = char((sec >> 8) & 3);
            cat[768 + 7] = char(sec & 0xFF);
        }
    }
    if (ds) setSides(b, 2560, false, tracks);
    b->kind = DiskInfo::Dfs;
}

static void blankAcorn800(Blank *b) {
    const dw::fat::Params p = dw::fat::Volume::standard(dw::fat::FmtAcorn800);
    b->img = QByteArray(int(p.total * p.bps), 0);
    putFats(b->img, p, 0);
    setSides(b, 5 * 1024);
    b->kind = DiskInfo::DosAcorn800;
    b->fmt = dw::fat::FmtAcorn800;
    b->dosLabel = true;
}

// The boot track (ADFS catalogue + DOSBOOT) and an empty DOS Plus FAT at sector 16 (side 0, cylinder 1: DOS Plus and
// ADFS both number this disc side 0 first).
static bool blankHybrid(const QString &bootSource, Blank *b, QString *err) {
    QByteArray track;
    if (!hybridBootTrack(bootSource, &track, err)) return false;
    b->img = QByteArray(655360, 0);
    memcpy(b->img.data(), track.constData(), 4096);
    const dw::fat::Params p = dw::fat::Volume::standard(dw::fat::FmtAcorn640);
    putFats(b->img, p, quint64(p.res) * p.bps);
    setSides(b, 4096, true);
    b->kind = DiskInfo::AdfsDosHybrid;
    b->fmt = dw::fat::FmtAcorn640;
    b->dosLabel = true;
    return true;
}

// A PC disc: always interleaved, so no side layout.
static void blankPc(dw::fat::Format fmt, quint32 sectorsPerTrack, Blank *b) {
    const dw::fat::Params p = dw::fat::Volume::standard(fmt);
    b->img = QByteArray(int(p.total * p.bps), 0);
    const QByteArray boot = pcBootSector(p, sectorsPerTrack, 2);
    memcpy(b->img.data(), boot.constData(), 512);
    putFats(b->img, p, quint64(p.res) * p.bps);
    b->kind = DiskInfo::DosPc;
    b->fmt = fmt;
    b->dosLabel = true;
}

// As RISC OS 3.11's *Format makes them; the disc id from the clock, as *Format takes it.
static bool blankArc(Arc::Format format, const QString &title, Blank *b, QString *err) {
    const quint16 id = quint16((dw::now().toMSecsSinceEpoch() / 10) & 0xFFFF);
    b->img = Arc::Disc::blank(format, title, id, err);
    if (b->img.isEmpty()) return false;
    setSides(b, (format == Arc::Format::F ? 10 : 5) * 1024);   // interleaved: disc-address order
    b->kind = DiskInfo::Arc;
    return true;
}

static bool makeBlank(Type t, const QString &title, const QString &bootSource, Blank *b, QString *err) {
    switch (t) {
    case AdfsS: case AdfsM: case AdfsL:
        if (!printable(title, err)) return false;
        blankAdfs(t, title, b);
        return true;
    case DfsSs40: case DfsSs80: case DfsDs40: case DfsDs80:
    case WatSs40: case WatSs80: case WatDs40: case WatDs80:
    case AtomSs40: case AtomSs80: case AtomDs40: case AtomDs80: blankDfs(t, b); return true;
    case Acorn800: blankAcorn800(b); return true;
    case Acorn640: return blankHybrid(bootSource, b, err);
    case Pc360: blankPc(dw::fat::FmtPc360, 9, b); return true;
    case Pc720: blankPc(dw::fat::FmtPc720, 9, b); return true;
    case Pc1200: blankPc(dw::fat::FmtPc1200, 15, b); return true;
    case Pc1440: blankPc(dw::fat::FmtPc1440, 18, b); return true;
    case ArcD: case ArcE: case ArcF:
        if (!printable(title, err)) return false;
        return blankArc(t == ArcD ? Arc::Format::D : t == ArcE ? Arc::Format::E : Arc::Format::F, title, b, err);
    case Uef: break;                                      // createTape's
    }
    return true;
}

// A title that lives in a catalogue or directory is set with the normal (staged, validated) code.
static bool putTitle(const QString &path, Type t, const QString &title, const Blank &b, QString *err) {
    const quint32 size = quint32(b.img.size());
    Image im;
    const bool opened = b.kind == DiskInfo::AdfsDosHybrid ? im.open(path, err, 655360, b.sides)
                                                          : im.openRaw(path, size, err, b.sides);
    if (!opened) return false;
    if (b.kind == DiskInfo::Dfs) {
        dw::dfs::Layout lay;
        lay.doubleSided = b.sides.doubleSided();
        lay.interleaved = true;
        lay.sectorsPerSide = is40Track(t) ? 400 : 800;
        lay.atom = isAtom(t);                                // the Atom DOS's *TITLE
        for (int side = 0; side < (lay.doubleSided ? 2 : 1); ++side) {
            dw::dfs::Disc d;
            if (!d.attach(&im, side, lay, err) || !d.setTitle(title, err)) return false;
        }
    } else {
        dw::fat::Volume v;
        if (!(b.kind == DiskInfo::DosPc ? v.attach(&im, 0, size, err) : v.attachFormat(&im, 0, size, b.fmt, err)))
            return false;
        if (!v.setLabel(title, err)) return false;
    }
    return im.commit(err, false, nullptr);
}

// Reads it back the way Open will: the format and side order must come out as made. (A blank ADFS or FAT disc reads the
// same in either side order, so detection can only confirm what it can see.)
static bool madeRight(const QString &path, const Blank &b, QString *err) {
    const DiskInfo di = detectDisk(path);
    if (di.kind != b.kind) {
        *err = QString("internal error: the new image was detected as \"%1\"").arg(di.description);
        return false;
    }
    if (di.sides.doubleSided() != b.sides.doubleSided() ||
        (b.sides.doubleSided() && di.sidesConfirmed && di.sides.sequential != b.sides.sequential)) {
        *err = "internal error: the new image's side order was not detected correctly";
        return false;
    }
    return true;
}

bool create(const QString &path, Type t, const QString &titleIn, bool sequential, QString *err,
            const QString &bootSource) {
    const TypeInfo &ti = info(t);
    const QString title = titleIn.trimmed();
    if (title.size() > ti.titleMax) {
        *err = QString("the %1 can be at most %2 characters").arg(QString(ti.titleWhat).toLower()).arg(ti.titleMax);
        return false;
    }
    if (t == Uef) return createTape(path, title, err);

    Blank b;
    if (!makeBlank(t, title, bootSource, &b, err)) return false;
    b.sides.sequential = sequential && ti.doubleSided;
    const QByteArray file = dw::device::layoutFile(b.img, b.sides);
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(file) != file.size() || !out.commit()) {
        *err = "could not write " + path + ": " + out.errorString();
        return false;
    }
    const bool titled = !title.isEmpty() && (b.kind == DiskInfo::Dfs || b.dosLabel);
    if ((titled && !putTitle(path, t, title, b, err)) || !madeRight(path, b, err)) {
        QFile::remove(path);
        return false;
    }
    return true;
}

} // namespace NewDisc
