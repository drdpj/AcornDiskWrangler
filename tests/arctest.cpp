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
//
// Writing (series arc-2): blank D, E and F discs as RISC OS 3.11's *Format makes them (byte for byte with the blanks
// it made, made/blank-?.adf, but for the disc id); then on each blank and each RISC OS-made disc a long seeded run of
// every kind of change (files added of many sizes, replaced, deleted, renamed, moved, directories made, moved and
// deleted with their contents, attributes, types, dates, disc name, boot option), each checked as it is made against
// a model of what the disc should hold: check() clean, the listing the model's, every directory serialising to its own
// bytes and in FileCore's order, reload() giving the same; the disc full and a directory full refused; everything
// added then deleted again giving the map back as it was. The discs are saved, opened again and compared, and written
// with their expected manifests to <out dir> for arccheck.py and RISC OS (arcrun.py).
#include <QCoreApplication>
#include <QDir>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QFile>
#include <QFileInfo>
#include <cstdio>
#include <functional>

#include "adfs.h"
#include "arcfs.h"
#include "arcvolume.h"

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

// ------------------------------------------------------------------------------------------------- writing

// A blank disc made here is RISC OS's own blank but for the disc id (map record bytes 20-21, D: old map &1FB-&1FC)
static void blanks(const QString &dir) {
    for (const auto f : {Arc::Format::D, Arc::Format::E, Arc::Format::F}) {
        const QString letter = Arc::formatName(f).right(1);
        QFile rf(dir + "/made/blank-" + letter + ".adf");
        if (!rf.open(QIODevice::ReadOnly)) { CHECK(false, "no RISC OS blank " + rf.fileName()); continue; }
        const QByteArray theirs = rf.readAll();
        QString err;
        // their id, so that only the bytes that must differ are left out of the comparison
        Opened probe;
        open(probe, rf.fileName());
        CHECK(probe.ok, "blank-" + letter + ": " + probe.err);
        if (!probe.ok) continue;
        const quint16 id = f == Arc::Format::D ? quint16(quint8(theirs[0x1FB]) | quint8(theirs[0x1FC]) << 8) : probe.disc.record().discId;
        const QByteArray mine = Arc::Disc::blank(f, "Blank" + letter, id, &err);
        CHECK(!mine.isEmpty(), "blank " + letter + ": " + err);
        CHECK(mine.size() == theirs.size(), QString("blank %1: %2 bytes, RISC OS's %3").arg(letter).arg(mine.size()).arg(theirs.size()));
        int diffs = 0;
        for (int i = 0; i < qMin(mine.size(), theirs.size()); ++i)
            if (mine[i] != theirs[i] && diffs++ < 8)
                CHECK(false, QString("blank %1: byte &%2 is &%3, RISC OS has &%4").arg(letter).arg(i, 0, 16)
                                 .arg(quint8(mine[i]), 2, 16, QChar('0')).arg(quint8(theirs[i]), 2, 16, QChar('0')));
        printf("  blank %s: %s\n", qPrintable(letter), diffs ? "DIFFERS" : "the same as RISC OS's");
    }
}

// What a disc should hold
struct Node {
    bool dir = false;
    QByteArray data;
    quint32 load = 0, exec = 0;
    quint8 atts = 0;                       // as on the disc
};
typedef QMap<QString, Node> Model;         // "$.A.B" -> node; keys keep the names' case

static QString upperAscii(const QString &s) {             // as FileCore folds a name (Arc::Dir::upper)
    QString u = s;
    for (QChar &c : u) if (c.unicode() < 256) c = QChar(Arc::Dir::upper(quint8(c.unicode())));
    return u;
}

static Model modelOf(const Arc::Disc &d) {
    Model m;
    std::function<void(quint32, const QString &)> walk = [&](quint32 ind, const QString &path) {
        Arc::Dir dir;
        QString e;
        if (!d.readDir(ind, &dir, &e)) return;
        for (const Arc::Entry &x : dir.entries) {
            Node n;
            n.dir = x.isDir();
            n.load = x.load;
            n.exec = x.exec;
            n.atts = x.atts;
            if (!n.dir) d.readFile(x, &n.data, &e);
            m[path + "." + x.name()] = n;
            if (x.isDir()) walk(x.ind, path + "." + x.name());
        }
    };
    walk(d.rootInd(), "$");
    return m;
}

// The model as RISC OS lists it (the manifest's lines), each directory in FileCore's order (Arc::Dir::upper)
static QStringList modelListing(const Model &m) {
    QStringList out;
    std::function<void(const QString &)> walk = [&](const QString &path) {
        QStringList kids;
        for (auto it = m.begin(); it != m.end(); ++it)
            if (it.key().startsWith(path + ".") && !it.key().mid(path.size() + 1).contains('.')) kids << it.key().mid(path.size() + 1);
        std::sort(kids.begin(), kids.end(), [](const QString &a, const QString &b) {
            const QString x = upperAscii(a), y = upperAscii(b);
            for (int i = 0; i < qMin(x.size(), y.size()); ++i) if (x[i] != y[i]) return x[i].unicode() < y[i].unicode();
            return x.size() < y.size();
        });
        for (const QString &k : kids) {
            const Node &n = m[path + "." + k];
            Arc::Entry e;
            e.atts = n.atts;
            const quint32 len = n.dir ? 2048 : quint32(n.data.size());
            QString crc = "-";
            if (!n.dir) crc = !(e.osAttributes() & 1) ? "----" : len ? QString("%1").arg(osCrc(n.data), 4, 16, QChar('0')).toUpper() : "0000";
            out << QStringList{path + "." + k, h8(n.load), h8(n.exec), h8(len), h8(e.osAttributes()), n.dir ? "2" : "1", crc}.join('\t');
            if (n.dir) walk(path + "." + k);
        }
    };
    walk("$");
    return out;
}

static dw::fs::Path pathOf(const QString &p) {
    dw::fs::Path r;
    if (p != "$") r.parts = p.mid(2).split('.');
    return r;
}

// Every check that follows a change: the disc checks clean, lists as the model says (directories compared without
// their load and exec, which carry the time they were made), each directory in order and serialising to its bytes,
// and reload() changes nothing
static bool same(Arc::Disc &d, const Model &want, const QString &what) {
    const dw::fs::Report r = d.check();
    CHECK(r.ok(), what + ": " + r.errors.join("; "));
    QStringList mine = listing(d, what);
    const Model got = modelOf(d);
    Model w = want;
    for (auto it = w.begin(); it != w.end(); ++it)
        if (it->dir && got.contains(it.key())) { it->load = got[it.key()].load; it->exec = got[it.key()].exec; }
    const QStringList theirs = modelListing(w);
    bool ok = mine == theirs && r.ok();
    if (mine != theirs) {
        int n = 0;
        for (int i = 0; i < qMax(mine.size(), theirs.size()) && n < 4; ++i)
            if (mine.value(i) != theirs.value(i)) {
                CHECK(false, what + ":\n      disc  " + mine.value(i) + "\n      model " + theirs.value(i));
                ++n;
            }
    }
    const quint64 freeBefore = d.freeBytes();
    QString e;
    CHECK(d.reload(&e), what + ": reload: " + e);
    CHECK(listing(d, what) == mine && d.freeBytes() == freeBefore, what + ": reload() reads back something else");
    return ok;
}

static QByteArray pattern(int n, quint32 seed) {
    QByteArray b(n, 0);
    QRandomGenerator g(seed);
    for (int i = 0; i < n; ++i) b[i] = char(g.generate());
    return b;
}

struct Run {
    Opened o;
    Arc::ArcVolume *v = nullptr;
    Model m;
    QString name;
    int steps = 0;
};

static void writeManifest(const QString &path, const QStringList &lines) {
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write((lines.join('\n') + '\n').toLatin1());
}

// One disc through every kind of change. base: the image to start from (copied); out: where the result goes
static void exercise(const QString &base, const QString &tag, const QString &outDir, quint32 seed) {
    QTemporaryDir tmp;
    const QString path = tmp.filePath(tag + ".adf");
    QFile::copy(base, path);
    QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    Opened o;
    open(o, path);
    CHECK(o.ok, tag + ": " + o.err);
    if (!o.ok) return;
    Arc::ArcVolume v(&o.disc);
    Model m = modelOf(o.disc);
    const Model original = m;
    const QByteArray mapBefore = [&] { QByteArray b; QString e; o.img.linear().read(0, 0x10000, &b, &e); return b; }();
    const quint64 freeBefore = o.disc.freeBytes();
    QRandomGenerator g(seed);
    QString err;
    int step = 0, made = 0;
    auto label = [&](const QString &w) { return QString("%1 step %2 (%3)").arg(tag).arg(step).arg(w); };
    auto dirs = [&] {
        QStringList d{"$"};
        for (auto it = m.begin(); it != m.end(); ++it) if (it->dir) d << it.key();
        return d;
    };
    auto childrenOf = [&](const QString &d) {
        int n = 0;
        for (auto it = m.begin(); it != m.end(); ++it)
            if (it.key().startsWith(d + ".") && !it.key().mid(d.size() + 1).contains('.')) ++n;
        return n;
    };
    auto keyOf = [&](const QString &dir, const QString &name) {   // an existing entry's key, any case
        for (auto it = m.begin(); it != m.end(); ++it)
            if (it.key().compare(dir + "." + name, Qt::CaseInsensitive) == 0) return it.key();
        return QString();
    };
    static const int sizes[] = {0, 1, 10, 100, 700, 1023, 1024, 1025, 1500, 2047, 2048, 2049, 3000, 5000, 9000, 20000, 65536, 100000};
    QStringList added;                     // paths this run made at the top level, to take away at the end
    for (step = 0; step < 160; ++step) {
        const QStringList ds = dirs();
        const QString d = ds[int(g.bounded(ds.size()))];
        QStringList files;
        for (auto it = m.begin(); it != m.end(); ++it) if (!it->dir) files << it.key();
        const int op = int(g.bounded(100));
        if (op < 40 || files.isEmpty()) {                           // add a file (or replace one)
            const int n = sizes[g.bounded(int(sizeof sizes / sizeof *sizes))];
            const QString name = QString("f%1%2").arg(made++).arg(g.bounded(2) ? "x" : "Y");
            const QByteArray data = pattern(n, seed + quint32(step));
            dw::fs::AttrValues a{{"load", quint32(0xFFFFFD00 | step)}, {"exec", quint32(0x12345678 + step)}};
            if (childrenOf(d) >= Arc::MaxDirEntries) {
                CHECK(!v.write(pathOf(d), name, data, a, QDateTime(), false, &err) && err.contains("full"), label("full directory: " + err));
                continue;
            }
            const quint64 freeNow = o.disc.freeBytes();
            if (!v.write(pathOf(d), name, data, a, QDateTime(), false, &err)) {
                // only a disc that hasn't the room may refuse (the transaction would undo what it staged)
                CHECK(err.contains("room") && quint64(n) + 2048 > freeNow, label("add " + d + "." + name + ": " + err));
                QString re;
                o.disc.reload(&re);
                if (!same(o.disc, m, label("after a refused add"))) return;
                continue;
            }
            Node x;
            x.data = data;
            x.load = 0xFFFFFD00 | quint32(step);
            x.exec = 0x12345678 + quint32(step);
            x.atts = Arc::Entry::R | Arc::Entry::W;
            m[d + "." + name] = x;
            if (d == "$") added << d + "." + name;
            if (!same(o.disc, m, label("add " + d + "." + name + QString(" %1 bytes").arg(n)))) return;
        } else if (op < 50) {                                       // replace a file
            const QString f = files[int(g.bounded(files.size()))];
            const QByteArray data = pattern(sizes[g.bounded(int(sizeof sizes / sizeof *sizes))], seed ^ quint32(step));
            const int dot = f.lastIndexOf('.');
            if (!v.write(pathOf(f.left(dot)), f.mid(dot + 1), data, {}, QDateTime(), true, &err)) {
                CHECK(err.contains("room"), label("replace " + f + ": " + err));
                QString re;
                o.img.revert();                 // as a failed transaction would
                o.disc.reload(&re);
                m = modelOf(o.disc);
                continue;
            }
            m[f].data = data;
            if (!same(o.disc, m, label("replace " + f))) return;
        } else if (op < 62) {                                       // delete a file
            const QString f = files[int(g.bounded(files.size()))];
            CHECK(v.remove(pathOf(f), &err), label("remove " + f + ": " + err));
            m.remove(f);
            added.removeAll(f);
            if (!same(o.disc, m, label("remove " + f))) return;
        } else if (op < 70) {                                       // a new directory
            const QString name = QString("D%1").arg(made++);
            if (childrenOf(d) >= Arc::MaxDirEntries || o.disc.largestFree() < 2048) continue;
            if (!v.mkdir(pathOf(d), name, &err)) { CHECK(err.contains("room"), label("mkdir: " + err)); continue; }
            Node x;
            x.dir = true;
            x.atts = Arc::Entry::D;
            m[d + "." + name] = x;
            if (d == "$") added << d + "." + name;
            if (!same(o.disc, m, label("mkdir " + d + "." + name))) return;
        } else if (op < 82) {                                       // rename or move a file or a directory
            QStringList all = m.keys();
            const QString f = all[int(g.bounded(all.size()))];
            const QString to = ds[int(g.bounded(ds.size()))];
            if (m[f].dir && (to == f || to.startsWith(f + "."))) {
                CHECK(!v.rename(pathOf(f), pathOf(to + ".In"), &err), label("moved a directory into itself"));
                continue;
            }
            const QString name = QString("r%1").arg(made++);
            const int dot = f.lastIndexOf('.');
            if (to != f.left(dot) && childrenOf(to) >= Arc::MaxDirEntries) continue;
            if (!v.rename(pathOf(f), pathOf(to + "." + name), &err)) {
                CHECK(err.contains("room"), label("rename " + f + " to " + to + "." + name + ": " + err));
                o.img.revert();
                QString re;
                o.disc.reload(&re);
                m = modelOf(o.disc);
                continue;
            }
            Model n;
            for (auto it = m.begin(); it != m.end(); ++it) {
                QString k = it.key();
                if (k == f) k = to + "." + name;
                else if (k.startsWith(f + ".")) k = to + "." + name + k.mid(f.size());
                n[k] = it.value();
            }
            if (added.removeAll(f) && to == "$") added << to + "." + name;
            else if (to == "$") added << to + "." + name;
            m = n;
            if (!same(o.disc, m, label("rename " + f + " to " + to + "." + name))) return;
        } else if (op < 94) {                                       // attributes, type, date
            QStringList all = m.keys();
            const QString f = all[int(g.bounded(all.size()))];
            Node &x = m[f];
            dw::fs::AttrValues a;
            for (const auto &k : {std::make_pair("read", Arc::Entry::R), std::make_pair("write", Arc::Entry::W),
                                  std::make_pair("locked", Arc::Entry::L), std::make_pair("pubread", Arc::Entry::PR),
                                  std::make_pair("pubwrite", Arc::Entry::PW)})
                if (g.bounded(2)) {
                    const bool on = g.bounded(2);
                    a[k.first] = on;
                    x.atts = on ? quint8(x.atts | k.second) : quint8(x.atts & ~k.second);
                }
            if (!x.dir) {
                const int w = int(g.bounded(3));
                if (w == 0) { a["load"] = quint32(0x1900 + step); a["exec"] = quint32(0x8023); x.load = 0x1900 + quint32(step); x.exec = 0x8023; }
                if (w == 1) {
                    const quint32 t = g.bounded(0x1000);
                    a["type"] = t;
                    if ((x.load & 0xFFF00000u) == 0xFFF00000u) x.load = (x.load & ~0xFFF00u) | t << 8;
                    else { Arc::Entry e; Arc::ArcVolume::stamp(&e, t, QDateTime()); x.load = e.load; x.exec = e.exec; }
                }
                if (w == 2) {
                    const QDateTime when(QDate(1987 + step % 30, 1 + step % 12, 1 + step % 28), QTime(step % 24, step % 60, 7, 120), QTimeZone::utc());
                    a["date"] = when;
                    Arc::Entry e;
                    e.load = x.load;
                    Arc::ArcVolume::stamp(&e, (x.load & 0xFFF00000u) == 0xFFF00000u ? e.fileType() : 0xFFD, when);
                    x.load = e.load;
                    x.exec = e.exec;
                }
            }
            CHECK(v.setAttrs(pathOf(f), a, &err), label("attrs " + f + ": " + err));
            if (!same(o.disc, m, label("attrs " + f))) return;
        } else if (op < 97) {                                       // the disc's name and boot option
            const QString t = QString("Disc%1").arg(step);
            const int boot = step % 4;
            CHECK(v.setVolumeAttrs({{"title", t}, {"boot", boot}}, &err), label("disc name: " + err));
            CHECK(o.disc.discName() == t && o.disc.bootOption() == boot, label("disc name read back: " + o.disc.discName()));
            if (!same(o.disc, m, label("disc name"))) return;
        } else {                                                    // a directory with all it holds
            QStringList dd = ds.mid(1);
            if (dd.isEmpty()) continue;
            const QString f = dd[int(g.bounded(dd.size()))];
            CHECK(v.remove(pathOf(f), &err), label("remove " + f + ": " + err));
            for (const QString &k : m.keys()) if (k == f || k.startsWith(f + ".")) m.remove(k);
            added.removeAll(f);
            if (!same(o.disc, m, label("remove directory " + f))) return;
        }
    }
    // saved, opened again: the same
    Adfs::Report post;
    CHECK(o.img.commit(&err, false, &post), tag + ": commit: " + err);
    Opened again;
    open(again, path);
    CHECK(again.ok, tag + ": reopen: " + again.err);
    if (again.ok) same(again.disc, m, tag + " saved and opened again");
    if (!outDir.isEmpty()) {
        QFile::remove(outDir + "/" + tag + ".adf");
        QFile::copy(path, outDir + "/" + tag + ".adf");
        writeManifest(outDir + "/" + tag + ".manifest", listing(again.disc, tag));
    }
    printf("  %s: %d changes, %d objects, %llu bytes free\n", qPrintable(tag), step, int(m.size()), (unsigned long long)again.disc.freeBytes());
    Q_UNUSED(original);
    Q_UNUSED(mapBefore);
    Q_UNUSED(freeBefore);
}

// Everything added then deleted again: the map is the bytes it was (free fragments joined up again, the free chain
// as it was), the free space too; a file too big for the disc and a 78th entry are refused
static dw::fs::Path P(const QStringList &l) { return dw::fs::Path(l); }

static void roundTrip(const QString &base, const QString &tag) {
    QTemporaryDir tmp;
    const QString path = tmp.filePath(tag + ".adf");
    QFile::copy(base, path);
    QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    Opened o;
    open(o, path);
    CHECK(o.ok, tag + ": " + o.err);
    if (!o.ok) return;
    Arc::ArcVolume v(&o.disc);
    QString err;
    const quint64 mapLen = o.disc.newMap() ? quint64(o.disc.record().nzones) * o.disc.record().secSize() * 2 : 512;
    const quint64 mapAt = o.disc.newMap() ? o.disc.mapExtents().first().start : 0;
    auto mapBytes = [&] {
        QByteArray b;
        QString e;
        o.img.linear().read(qint64(o.disc.format() == Arc::Format::F ? 0 : mapAt), qint64(o.disc.format() == Arc::Format::F ? o.disc.size() : mapLen), &b, &e);
        if (o.disc.format() == Arc::Format::F) {          // F: the map is in the middle zone, after its first block
            const quint64 at = Arc::NewMap::zoneDiscBit(o.disc.record(), o.disc.record().nzones / 2) << o.disc.record().log2bpmb;
            b = b.mid(int(at), int(mapLen));
        }
        return b;
    };
    dw::fs::Entry fill;                    // the RISC OS discs that were filled: room made first
    if (v.stat(P({"Fill"}), &fill, &err)) CHECK(v.remove(P({"Fill"}), &err), tag + ": " + err);
    const QByteArray before = mapBytes();
    const quint64 freeBefore = o.disc.freeBytes();
    // a file bigger than the free space: refused, nothing changed
    CHECK(!v.write(P({}), "TooBig", QByteArray(int(freeBefore) + 1, 'x'), {}, QDateTime(), false, &err) && err.contains("room"),
          tag + ": a file bigger than the disc: " + err);
    CHECK(mapBytes() == before, tag + ": a refused file changed the map");
    CHECK(v.mkdir(P({}), "Many", &err), tag + ": " + err);
    for (int i = 0; i < Arc::MaxDirEntries; ++i)
        CHECK(v.write(P({"Many"}), QString("n%1").arg(i), pattern(i * 97 % 3000, quint32(i)), {}, QDateTime(), false, &err), tag + ": " + err);
    CHECK(!v.write(P({"Many"}), "n77", QByteArray("x"), {}, QDateTime(), false, &err) && err.contains("full"), tag + ": a 78th entry: " + err);
    // that directory with a name holding %1 (which the program refuses in a new name): the message shows it as it is
    auto renameInRoot = [&](const QString &from, const QString &to) {
        Arc::Dir root;
        CHECK(o.disc.readDir(o.disc.rootInd(), &root, &err) && root.indexOf(from) >= 0, tag + ": " + err);
        root.entries[root.indexOf(from)].setName(to);
        CHECK(o.disc.writeDir(&root, &err), tag + ": " + err);
    };
    renameInRoot("Many", "Man%1%2");
    CHECK(!v.write(P({"Man%1%2"}), "n77", "x", {}, QDateTime(), false, &err) && err == "$.Man%1%2 is full (77 entries)",
          tag + ": a 78th entry in Man%1%2: " + err);
    CHECK(!v.mkdir(P({"Man%1%2"}), "n77", &err) && err == "$.Man%1%2 is full (77 entries)", tag + ": " + err);
    CHECK(v.write(P({}), "Lone", "x", {}, QDateTime(), false, &err), tag + ": " + err);
    CHECK(!v.rename(P({"Lone"}), P({"Man%1%2", "Lone"}), &err) && err == "$.Man%1%2 is full (77 entries)",
          tag + ": a file moved into it: " + err);
    CHECK(v.remove(P({"Lone"}), &err), tag + ": " + err);
    renameInRoot("Man%1%2", "Many");
    CHECK(v.mkdir(P({}), "Other", &err) && v.mkdir(P({"Other"}), "Deeper", &err), tag + ": " + err);
    for (int i = 0; i < 12; ++i)
        CHECK(v.write(P({"Other", "Deeper"}), QString("m%1").arg(i), pattern(i * 1500, quint32(i)), {}, QDateTime(), false, &err), tag + ": " + err);
    CHECK(v.rename(P({"Many", "n5"}), P({"Other", "n5"}), &err), tag + ": " + err);   // a shared file moves its bytes
    CHECK(v.rename(P({"Other", "Deeper"}), P({"Many", "Deeper"}), &err), tag + ": " + err);   // a directory between directories
    const dw::fs::Report r = o.disc.check();
    CHECK(r.ok(), tag + ": " + r.errors.join("; "));
    CHECK(v.remove(P({"Many"}), &err) && v.remove(P({"Other"}), &err), tag + ": " + err);
    CHECK(o.disc.freeBytes() == freeBefore, QString("%1: %2 bytes free after, %3 before").arg(tag).arg(o.disc.freeBytes()).arg(freeBefore));
    const QByteArray after = mapBytes();
    int diffs = 0;
    for (int i = 0; i < qMin(before.size(), after.size()); ++i)
        if (before[i] != after[i] && diffs++ < 4) CHECK(false, QString("%1: map byte %2 was &%3, is &%4").arg(tag).arg(i).arg(quint8(before[i]), 2, 16).arg(quint8(after[i]), 2, 16));
    printf("  %s: 77 entries, nested and moved, all deleted: the map %s\n", qPrintable(tag), diffs ? "DIFFERS" : "as it was");
}

// Names as FileCore takes them, on the disc RISC OS 3.11 wrote every Latin-1 name character to (made/ro311-names-E,
// design/test-scripts/arculator/bas/Beh.bas): a name found through its territory's upper-case table and no other,
// names added in its order, the renamed and moved directory's tail as RISC OS wrote it
static QString L1(const char *s) { return QString::fromLatin1(s); }
static void names(const QString &dir) {
    QTemporaryDir tmp;
    const QString path = tmp.filePath("names.adf");
    QFile::copy(dir + "/made/ro311-names-E.adf", path);
    QFile(path).setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    Opened o;
    open(o, path);
    CHECK(o.ok, "names: " + o.err);
    if (!o.ok) return;
    Arc::ArcVolume v(&o.disc);
    QString err;
    dw::fs::Entry e;
    struct { QStringList path; const char *found; } finds[] = {
        // RISC OS made A&81 then A&82, one name to FileCore: it kept the later name
        {{"N3", L1("AY")}, "A\xFF"},  {{"N3", L1("ay")}, "A\xFF"},  {{"N2", L1("A\xC0")}, "A\xE0"},
        {{"N2", L1("a\xD7")}, "A\xD7"}, {{"N3", L1("A\xF7")}, "A\xF7"}, {{"N1", L1("A\x81")}, "A\x82"},
        {{"N2", L1("A\xF7")}, nullptr},  {{"N3", L1("A\xD7")}, nullptr}, {{"N0", L1("aA")}, "Aa"},
    };
    for (const auto &f : finds) {
        const bool got = v.stat(P(f.path), &e, &err);
        if (!f.found) CHECK(!got, "names: " + f.path.join('.') + " found " + e.name);
        else CHECK(got && e.name == L1(f.found), "names: " + f.path.join('.') + " gave " + (got ? e.name : err));
    }
    // a name of the same folding is the file already there; others are added in FileCore's order
    CHECK(!v.write(P({"N3"}), L1("Ay"), QByteArray("x"), {}, QDateTime(), false, &err) && err.contains("exists"), "names: Ay over A\xFF: " + err);
    for (const char *n : {"A\xFFZ", "AYA", "A\xDE" "0", "A\xFE" "1", "A\x9B", "B"})
        CHECK(v.write(P({"N3"}), L1(n), QByteArray("x"), {}, QDateTime(), false, &err), QString("names: %1: %2").arg(L1(n), err));
    const dw::fs::Report r = o.disc.check();
    CHECK(r.ok(), "names: " + r.errors.join("; "));
    // Dir1, renamed Dir2, moved to Dir3.Moved: RISC OS left its title and wrote its name padded with spaces, and the
    // new parent's ind; the same done here gives the same tail
    auto tail = [&](const QStringList &p, Arc::Dir *out) {
        quint32 ind = o.disc.rootInd();
        for (const QString &n : p) {
            Arc::Dir d;
            if (!o.disc.readDir(ind, &d, &err)) return false;
            const int i = d.indexOf(n);
            if (i < 0) return false;
            ind = d.entries[i].ind;
        }
        return o.disc.readDir(ind, out, &err);
    };
    Arc::Dir theirs, ours, dir3;
    CHECK(tail({"Dir3", "Moved"}, &theirs) && tail({"Dir3"}, &dir3), "names: " + err);
    CHECK(v.mkdir(P({}), "Dir4", &err) && v.rename(P({"Dir4"}), P({"Dir5"}), &err) &&
          v.rename(P({"Dir5"}), P({"Dir3", "Moved2"}), &err) && tail({"Dir3", "Moved2"}, &ours), "names: " + err);
    CHECK(theirs.dirName == QByteArray("Moved     ") && theirs.title.startsWith("Dir1\r"), "names: RISC OS's tail is not as noted");
    CHECK(ours.dirName == QByteArray("Moved2    ") && ours.title.startsWith("Dir4\r") && ours.parent == theirs.parent &&
          theirs.parent == dir3.ind, "names: a moved directory's tail is not as RISC OS writes it");
    printf("  ro311-names-E: names found and ordered as RISC OS 3.11 takes them\n");
}

// A small file in its directory's own disc object, as a disc from elsewhere might have it: the directory's sectors are
// never room for another file, and the object isn't freed with the file (deliberate change 34).
static void sharedWithDirectory() {
    const QString tag = "shared with its directory";
    QTemporaryDir tmp;
    const QString path = tmp.filePath("e.adf");
    QString err;
    QFile f(path);
    const QByteArray blank = Arc::Disc::blank(Arc::Format::E, "Shared", 1, &err);
    CHECK(f.open(QIODevice::WriteOnly) && f.write(blank) == blank.size(), tag + ": " + err);
    f.close();
    Opened o;
    open(o, path);
    CHECK(o.ok, tag + ": " + o.err);
    if (!o.ok) return;
    Arc::ArcVolume v(&o.disc);
    // a hole of 3K, the rest of the disc full: the directory gets all of the hole, a sector more than it needs
    CHECK(v.write(P({}), "Hole", QByteArray(3072, 'h'), {}, QDateTime(), false, &err), tag + ": " + err);
    CHECK(v.write(P({}), "Rest", QByteArray(int(o.disc.freeBytes()), 'r'), {}, QDateTime(), false, &err), tag + ": " + err);
    CHECK(v.remove(P({"Hole"}), &err) && v.mkdir(P({}), "Sub", &err), tag + ": " + err);
    Arc::Dir root, sub;
    CHECK(o.disc.readDir(o.disc.rootInd(), &root, &err) && root.indexOf("Sub") >= 0, tag + ": " + err);
    const quint32 at = root.entries[root.indexOf("Sub")].ind;
    CHECK(o.disc.readDir(at, &sub, &err), tag + ": " + err);
    Arc::Entry one;
    one.setName("One");
    one.length = 900;
    one.atts = Arc::Entry::R | Arc::Entry::W;
    one.ind = at | 3;                             // the object's third sector: the directory has the first two
    sub.entries << one;
    CHECK(o.disc.writeObject(one.ind, QByteArray(900, '1'), &err) && o.disc.writeDir(&sub, &err), tag + ": " + err);
    CHECK(v.remove(P({"Rest"}), &err) && o.disc.check().ok(), tag + ": the disc is sound: " + err);
    QByteArray got;
    CHECK(v.write(P({"Sub"}), "Two", QByteArray(900, '2'), {}, QDateTime(), false, &err), tag + ": add: " + err);
    CHECK(v.read(P({"Sub", "Two"}), &got, &err) && got == QByteArray(900, '2'), tag + ": the file added reads back");
    CHECK(v.read(P({"Sub", "One"}), &got, &err) && got == QByteArray(900, '1'), tag + ": the other is as it was");
    CHECK(v.remove(P({"Sub", "One"}), &err), tag + ": remove: " + err);
    CHECK(v.read(P({"Sub", "Two"}), &got, &err) && o.disc.check().ok(), tag + ": sound after that: " + o.disc.check().errors.join("; "));
    const quint64 before = o.disc.freeBytes();
    CHECK(v.remove(P({"Sub"}), &err) && o.disc.freeBytes() > before && o.disc.check().ok(),
          tag + ": the directory's object freed with it: " + err);
    printf("  %s: kept\n", qPrintable(tag));
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc < 2) { printf("usage: arctest <32-bit ADFS dir> [<out dir>]\n"); return 2; }
    const QString dir = QString::fromLocal8Bit(argv[1]);
    const QString out = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
    if (!out.isEmpty()) QDir().mkpath(out);
    printf("real and RISC OS-made discs:\n");
    realDiscs(dir);
    printf("formats recognised but not opened:\n");
    refused(dir);
    printf("blank discs:\n");
    blanks(dir);
    printf("names:\n");
    names(dir);
    printf("writing:\n");
    for (const char *b : {"blank-D", "blank-E", "blank-F", "ro311-D", "ro311-E", "ro311-F"})
        roundTrip(dir + "/made/" + b + ".adf", QString("round-") + b);
    sharedWithDirectory();
    quint32 seed = 1;
    for (const char *b : {"blank-D", "blank-E", "blank-F", "ro311-D", "ro311-E", "ro311-F"})
        exercise(dir + "/made/" + b + ".adf", QString("w-") + b, out, seed++);
    printf(fails ? "arctest: %d FAILED\n" : "arctest: ALL OK\n", fails);
    return fails ? 1 : 0;
}
