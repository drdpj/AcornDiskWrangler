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
// arctest - the Archimedes floppies (src/arcfs.h): ADFS D, E and F read as RISC OS 3.11 reads them.
//
//   arctest <32-bit ADFS dir>
//
// The directory holds disc images (*.adf) and, in made/, the discs RISC OS 3.11 made in Arculator with RISC OS's own
// manifests of them and of the owner's discs (design/test-scripts/arculator/makeall.sh): for each disc, every object
// with its load and exec addresses, length, attributes and OS_CRC must be what RISC OS said. Also: the map and the
// directory tree check clean, every directory serialises back to the bytes it was read from (what writing relies
// on), and the formats not opened (E+ and F+, hard discs) are recognised and refused with the reason.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <cstdio>
#include <functional>

#include "adfs.h"
#include "arcfs.h"

static int fails = 0;
#define CHECK(c, what) do { if (!(c)) { printf("  FAIL line %d: %s\n", __LINE__, qPrintable(QString(what))); ++fails; } } while (0)

// OS_CRC with an increment of 1 (CRC-16/ARC), as tests/arccheck.py finds RISC OS 3.11 computes it
static quint16 osCrc(const QByteArray &d) {
    quint16 c = 0;
    for (char ch : d) {
        c ^= quint8(ch);
        for (int i = 0; i < 8; ++i) c = (c & 1) ? quint16((c >> 1) ^ 0xA001) : quint16(c >> 1);
    }
    return c;
}

static QString h8(quint32 v) { return QString("%1").arg(v, 8, 16, QChar('0')).toUpper(); }

struct Opened {
    Adfs::Image img;
    Arc::Disc disc;
    bool ok = false;
    QString err;
};

static void open(Opened &o, const QString &path) {
    const quint64 size = QFileInfo(path).size();
    o.ok = o.img.openRaw(path, size, &o.err) && o.disc.attach(&o.img.linear(), size, &o.err);
}

// The disc's listing in the manifest's form; every directory also re-serialised and compared
static QStringList listing(const Arc::Disc &d, const QString &what) {
    QStringList out;
    std::function<void(quint32, const QString &)> walk = [&](quint32 ind, const QString &path) {
        Arc::Dir dir;
        QString e;
        if (!d.readDir(ind, &dir, &e)) { CHECK(false, what + " " + path + ": " + e); return; }
        CHECK(dir.serialize() == dir.raw, what + " " + path + ": the directory does not serialise to the bytes read");
        for (const Arc::Entry &x : dir.entries) {
            const QString p = path + "." + x.name();
            QString crc = "-";
            if (!x.isDir()) {
                if (!(x.osAttributes() & 1)) crc = "----";
                else if (!x.length) crc = "0000";
                else {
                    QByteArray b;
                    if (!d.readFile(x, &b, &e)) { CHECK(false, what + " " + p + ": " + e); continue; }
                    CHECK(quint32(b.size()) == x.length, what + " " + p + ": read short");
                    crc = QString("%1").arg(osCrc(b), 4, 16, QChar('0')).toUpper();
                }
            }
            out << QStringList{p, h8(x.load), h8(x.exec), h8(x.length), h8(x.osAttributes()), x.isDir() ? "2" : "1", crc}.join('\t');
            if (x.isDir()) walk(x.ind, p);
        }
    };
    walk(d.rootInd(), "$");
    return out;
}

static void realDiscs(const QString &dir) {
    const QDir made(dir + "/made");
    QStringList discs;
    for (const QFileInfo &fi : QDir(dir).entryInfoList({"*.adf", "*.ADF"}, QDir::Files, QDir::Name))
        discs << fi.filePath();
    for (const QFileInfo &fi : made.entryInfoList({"*.adf"}, QDir::Files, QDir::Name)) discs << fi.filePath();
    CHECK(discs.size() >= 9, QString("expected the owner's six discs and the three made ones, found %1").arg(discs.size()));
    int compared = 0;
    for (const QString &path : discs) {
        const QString base = QFileInfo(path).completeBaseName();
        Opened o;
        open(o, path);
        CHECK(o.ok, base + ": " + o.err);
        if (!o.ok) continue;
        const dw::fs::Report r = o.disc.check();
        CHECK(r.ok(), base + ": " + r.errors.join("; "));
        // the map's blocks pass their own check byte
        if (o.disc.newMap()) CHECK(o.disc.freeBytes() <= o.disc.size(), base + ": free space larger than the disc");
        const QStringList mine = listing(o.disc, base);
        QString mf = made.filePath(base + "/manifest.txt");
        if (!QFile::exists(mf)) mf = made.filePath("owner-" + base + "/manifest.txt");
        QFile f(mf);
        if (!f.open(QIODevice::ReadOnly)) { CHECK(false, base + ": no RISC OS manifest (" + mf + ")"); continue; }
        QStringList theirs;
        for (const QByteArray &l : f.readAll().split('\n')) if (!l.trimmed().isEmpty()) theirs << QString::fromLatin1(l);
        CHECK(mine.size() == theirs.size(), QString("%1: %2 objects here, %3 in RISC OS's manifest").arg(base).arg(mine.size()).arg(theirs.size()));
        int diffs = 0;
        for (int i = 0; i < qMin(mine.size(), theirs.size()); ++i)
            if (mine[i] != theirs[i] && diffs++ < 5) CHECK(false, base + ":\n    here " + mine[i] + "\n    RISC OS " + theirs[i]);
        // the free space RISC OS reported (*Free: "Bytes free &xxxxxxxx")
        QFile fr(made.filePath((QFile::exists(made.filePath(base + "/free.txt")) ? base : "owner-" + base) + "/free.txt"));
        if (fr.open(QIODevice::ReadOnly)) {
            const QString t = QString::fromLatin1(fr.readAll());
            const int i = t.indexOf("Bytes free &");
            bool ok = false;
            const quint64 free = i < 0 ? 0 : t.mid(i + 12, 8).toULongLong(&ok, 16);
            CHECK(ok && free == o.disc.freeBytes(), QString("%1: %2 bytes free here, RISC OS says %3").arg(base).arg(o.disc.freeBytes()).arg(free));
        }
        printf("  %s: %s, %d objects as RISC OS lists them\n", qPrintable(base), qPrintable(Arc::formatName(o.disc.format())), int(mine.size()));
        ++compared;
    }
    CHECK(compared == discs.size(), "not every disc was compared");
}

// E+ and F+ (a disc record with format version 1) and hard discs (density 0) are recognised, and refused with why
static void refused(const QString &dir) {
    QFile f(dir + "/made/ro311-E.adf");
    CHECK(f.open(QIODevice::ReadOnly), "ro311-E.adf");
    const QByteArray e = f.readAll();
    auto reader = [](const QByteArray &d) {
        return [d](quint64 off, int len) { return off + quint64(len) <= quint64(d.size()) ? d.mid(int(off), len) : QByteArray(); };
    };
    Arc::Found found = Arc::identify(reader(e), quint64(e.size()));
    CHECK(found.format == Arc::Format::E && found.why.isEmpty(), "E identified as " + Arc::formatName(found.format));
    auto patched = [&](int at, quint8 v) {
        QByteArray d = e;
        d[4 + at] = char(v);
        d[0] = char(Arc::NewMap::zoneCheck(d.constData(), 1024));
        return d;
    };
    found = Arc::identify(reader(patched(44, 1)), quint64(e.size()));
    CHECK(found.format == Arc::Format::EPlus && found.why.contains("not supported"), "E+: " + found.why);
    found = Arc::identify(reader(patched(3, 0)), quint64(e.size()));
    CHECK(found.format == Arc::Format::E && found.why.contains("hard disc"), "hard disc: " + found.why);
    QByteArray junk(819200, 0);
    CHECK(Arc::identify(reader(junk), 819200).format == Arc::Format::None, "zeros recognised");
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc < 2) { printf("usage: arctest <32-bit ADFS dir>\n"); return 2; }
    const QString dir = QString::fromLocal8Bit(argv[1]);
    printf("real and RISC OS-made discs:\n");
    realDiscs(dir);
    printf("formats recognised but not opened:\n");
    refused(dir);
    printf(fails ? "arctest: %d FAILED\n" : "arctest: ALL OK\n", fails);
    return fails ? 1 : 0;
}
