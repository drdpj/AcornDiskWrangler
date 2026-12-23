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
#include "arcvolume.h"

#include <QJsonObject>
#include <QTimeZone>
#include <QMap>

#include <diskwrangler/app/clock.h>
#include <diskwrangler/fs/dfs/dfs.h>
#include <diskwrangler/fs/dfs/dfsvolume.h>
#include <diskwrangler/fs/usage.h>
#include <diskwrangler/xfer/transferitem.h>

using dw::fs::AttrSpec;
using dw::fs::AttrValues;
using dw::fs::NodeKind;
using dw::fs::Path;
using dw::fs::Use;

namespace Arc {

static QString hex8(quint32 v) { return QString("%1").arg(v, 8, 16, QChar('0')).toUpper(); }

// FileCore's names: up to ten characters, none of the ones its paths and wildcards use ($ & @ ^ % \ . : # * " |),
// no spaces or control characters; top-bit characters are allowed in new directories (PRM, Directories).
static bool validChar(QChar c) {
    const ushort u = c.unicode();
    if (u <= 32 || u == 127 || u > 255) return false;
    return !QString("$&@^%\\.:#*\"|").contains(c);
}

bool NameRules::valid(const QString &name, NodeKind kind, QString *why) const {
    auto no = [&](const QString &w) { if (why) *why = w; return false; };
    if (kind == NodeKind::Namespace) return no("ADFS has no namespaces");
    if (name.isEmpty()) return no("a name can't be empty");
    if (name.size() > NameLen) return no(QString("a name is at most %1 characters").arg(NameLen));
    for (QChar c : name)
        if (!validChar(c)) return no(QString("'%1' can't be in a RISC OS name").arg(c));
    return true;
}

QString NameRules::fromHost(const QString &hostName, NodeKind) const {
    QString s;
    for (QChar c : hostName) {
        if (c == '.') s += '/';                  // RISC OS's own swap of . and / with other systems
        else if (validChar(c)) s += c;
        else if (c == ' ') s += '_';
        if (s.size() == NameLen) break;
    }
    return s.isEmpty() ? QString("File") : s;
}

dw::fs::Caps ArcVolume::caps() const {
    dw::fs::Caps c;
    c.dirs = true;
    c.title = true;
    c.dates = true;                              // a stamped load/exec address carries one
    c.settableDates = true;                      // ... and it can be set (attribute "date")
    c.rename = c.renameAcrossDirs = true;
    c.maxEntriesPerDir = MaxDirEntries;
    return c;
}

// RISC OS's access: owner read and write, locked, public read and write (no E: new directories have no such bit)
static const struct { const char *key, *label, *letter; quint8 bit; } kAccess[] = {
    {"read", "R", "R", Entry::R},      {"write", "W", "W", Entry::W},      {"locked", "L", "L", Entry::L},
    {"pubread", "r", "r", Entry::PR},  {"pubwrite", "w", "w", Entry::PW},
};

QVector<AttrSpec> ArcVolume::fileAttrs() const {
    QVector<AttrSpec> v;
    for (const auto &f : kAccess) {
        AttrSpec a;
        a.key = f.key;
        a.label = f.label;
        a.type = AttrSpec::Bool;
        a.dirs = true;                           // directories have access too
        a.sample = "L";
        a.letter = f.letter;
        a.retroFamily = "acorn";
        a.retroKey = "access";
        v << a;
    }
    AttrSpec load;
    load.key = "load"; load.label = "Load"; load.type = AttrSpec::Hex; load.sample = "FFFF1900";
    load.retroFamily = "acorn"; load.retroKey = "load";
    AttrSpec exec = load;
    exec.key = "exec"; exec.label = "Exec"; exec.retroKey = "exec";
    AttrSpec type;
    type.key = "type"; type.label = "Type"; type.type = AttrSpec::Hex; type.bits = 12; type.sample = "FFF";
    AttrSpec date;                               // a stamped file's date (the Type / date column shows it)
    date.key = "date"; date.label = "Date"; date.type = AttrSpec::Date; date.column = false;
    return v << load << exec << type << date;
}

// As RISC OS's *Info shows it: L W R, then the public w r
QStringList ArcVolume::attrLetterOrder() const { return {"locked", "write", "read", "pubwrite", "pubread"}; }

QVector<AttrSpec> ArcVolume::volumeAttrs() const {
    AttrSpec title;
    title.key = "title"; title.label = "Disc name"; title.type = AttrSpec::Text; title.sample = "MMMMMMMMMM";
    AttrSpec boot;
    boot.key = "boot"; boot.label = "Boot option"; boot.type = AttrSpec::Choice;
    for (int i = 0; i < 4; ++i) boot.choices << Adfs::bootOptionName(i);
    return {title, boot};
}

AttrValues ArcVolume::volumeValues() const { return {{"title", m_disc->discName()}, {"boot", m_disc->bootOption()}}; }

dw::fs::VolumeInfo ArcVolume::info() const {
    dw::fs::VolumeInfo i;
    i.title = m_disc->discName();
    i.total = qint64(m_disc->size());
    i.free = qint64(m_disc->freeBytes());
    i.largestFree = qint64(m_disc->largestFree());
    return i;
}

dw::fs::Entry ArcVolume::entry(const Entry &e) {
    dw::fs::Entry x;
    x.name = e.name();
    x.kind = e.isDir() ? NodeKind::Dir : NodeKind::File;
    x.size = e.isDir() ? 0 : e.length;
    for (const auto &f : kAccess) x.attrs[f.key] = e.has(Entry::Att(f.bit));
    if (!e.isDir()) {
        x.attrs["load"] = e.load;
        x.attrs["exec"] = e.exec;
        if (e.hasStamp()) { x.attrs["type"] = e.fileType(); x.attrs["date"] = e.stamp(); x.modified = e.stamp(); }
    }
    return x;
}

bool ArcVolume::dirInd(const Path &dir, quint32 *ind, QString *err) const {
    quint32 at = m_disc->rootInd();
    for (const QString &part : dir.parts) {
        Dir d;
        if (!m_disc->readDir(at, &d, err)) return false;
        const int i = d.indexOf(part);
        if (i < 0 || !d.entries[i].isDir()) { *err = "no such directory: " + displayPath(dir); return false; }
        at = d.entries[i].ind;
    }
    *ind = at;
    return true;
}

bool ArcVolume::find(const Path &node, quint32 *parent, Entry *e, QString *err) const {
    if (node.isRoot()) { *err = "$ itself"; return false; }
    Dir d;
    if (!dirInd(node.parent(), parent, err) || !m_disc->readDir(*parent, &d, err)) return false;
    const int i = d.indexOf(node.name());
    if (i < 0) { *err = "not found: " + displayPath(node); return false; }
    *e = d.entries[i];
    return true;
}

bool ArcVolume::list(const Path &dir, QVector<dw::fs::Entry> *out, QString *err) const {
    quint32 ind;
    Dir d;
    if (!dirInd(dir, &ind, err) || !m_disc->readDir(ind, &d, err)) return false;
    out->clear();
    for (const Entry &e : std::as_const(d.entries)) out->append(entry(e));
    return true;
}

bool ArcVolume::stat(const Path &node, dw::fs::Entry *out, QString *err) const {
    if (node.isRoot()) return Volume::stat(node, out, err);
    quint32 p;
    Entry e;
    if (!find(node, &p, &e, err)) return false;
    *out = entry(e);
    return true;
}

bool ArcVolume::read(const Path &file, QByteArray *out, QString *err) const {
    quint32 p;
    Entry e;
    if (!find(file, &p, &e, err)) return false;
    if (e.isDir()) { *err = displayPath(file) + " is a directory"; return false; }
    return m_disc->readFile(e, out, err);
}

static bool validName(const NameRules &r, const QString &name, dw::fs::NodeKind k, QString *err) {
    QString why;
    if (r.valid(name, k, &why)) return true;
    *err = name + ": " + why;
    return false;
}

void ArcVolume::stamp(Entry *e, quint32 type, const QDateTime &when) {
    const QDateTime epoch(QDate(1900, 1, 1), QTime(0, 0), QTimeZone::utc());
    const qint64 ms = epoch.msecsTo(when.isValid() ? when : dw::now().toUTC());     // the program's clock
    const quint64 cs = ms > 0 ? quint64(ms) / 10 : 0;
    e->load = 0xFFF00000u | (type & 0xFFF) << 8 | quint32((cs >> 32) & 0xFF);
    e->exec = quint32(cs);
}

bool ArcVolume::applyAttrs(Entry *e, const AttrValues &a, QString *err) {
    for (auto it = a.begin(); it != a.end(); ++it) {
        const QString &k = it.key();
        bool known = k == "load" || k == "exec" || k == "type" || k == "date";
        for (const auto &f : kAccess) known = known || k == f.key;
        if (!known) { *err = "RISC OS files have no attribute " + k; return false; }
    }
    for (const auto &f : kAccess)
        if (a.contains(f.key)) e->atts = a.value(f.key).toBool() ? quint8(e->atts | f.bit) : quint8(e->atts & ~f.bit);
    if (e->isDir()) {
        for (const char *k : {"load", "exec", "type", "date"})
            if (a.contains(k)) { *err = QString("a directory's %1 can't be set").arg(k); return false; }
        return true;
    }
    if (a.contains("load")) e->load = a.value("load").toUInt();
    if (a.contains("exec")) e->exec = a.value("exec").toUInt();
    if (a.contains("type")) {
        const quint32 t = a.value("type").toUInt();
        if (t > 0xFFF) { *err = "a file type is three hex digits"; return false; }
        if (e->hasStamp()) e->load = (e->load & ~0xFFF00u) | t << 8;
        else stamp(e, t, QDateTime());
    }
    if (a.contains("date")) {
        const QDateTime d = a.value("date").toDateTime();
        if (!d.isValid()) { *err = "not a date"; return false; }
        stamp(e, e->hasStamp() ? e->fileType() : 0xFFD, d.toUTC());
    }
    return true;
}

bool ArcVolume::write(const Path &dir, const QString &name, const QByteArray &data, const AttrValues &attrs,
                      const QDateTime &, bool replace, QString *err) {
    if (!validName(m_names, name, NodeKind::File, err)) return false;
    quint32 pind;
    Dir d;
    if (!dirInd(dir, &pind, err) || !m_disc->readDir(pind, &d, err)) return false;
    Entry e;
    e.atts = Entry::R | Entry::W;            // what RISC OS 3.11 gives a new file: WR
    const int i = d.indexOf(name);
    if (i >= 0) {
        const Entry old = d.entries[i];
        if (old.isDir()) { *err = displayPath(dir.child(name)) + " is a directory"; return false; }
        if (!replace) { *err = displayPath(dir.child(name)) + " already exists"; return false; }
        d.entries.remove(i);
        if (!m_disc->release(d, old, err)) return false;
        e.atts = old.atts;                   // what isn't given stays as it was: access (bits 6 and 7 too), load, exec
        e.load = old.load;
        e.exec = old.exec;
    } else if (d.entries.size() >= MaxDirEntries) {
        *err = QString("%1 is full (%2 entries)").arg(displayPath(dir), QString::number(MaxDirEntries));
        return false;
    }
    e.setName(name);
    e.length = quint32(data.size());
    if (!applyAttrs(&e, attrs, err)) return false;
    if (!m_disc->allocFile(d, e.length, &e.ind, err)) return false;
    if (e.length && !m_disc->writeObject(e.ind, data, err)) return false;
    d.entries << e;
    d.sortEntries();
    return m_disc->writeDir(&d, err);
}

bool ArcVolume::mkdir(const Path &dir, const QString &name, QString *err) {
    if (!validName(m_names, name, NodeKind::Dir, err)) return false;
    quint32 pind;
    Dir d;
    if (!dirInd(dir, &pind, err) || !m_disc->readDir(pind, &d, err)) return false;
    if (d.indexOf(name) >= 0) { *err = displayPath(dir.child(name)) + " already exists"; return false; }
    if (d.entries.size() >= MaxDirEntries) {
        *err = QString("%1 is full (%2 entries)").arg(displayPath(dir), QString::number(MaxDirEntries));
        return false;
    }
    // as OS_File 8 makes one: stamped Data with the time it was made, 2048 bytes, D only
    Entry e;
    e.setName(name);
    e.atts = Entry::D;
    e.length = DirBytes;
    stamp(&e, 0xFFD, QDateTime());
    if (!m_disc->allocDir(&e.ind, err)) return false;
    // RISC OS 3.11 marks a new directory Hugo on D (its root, from *Format, is Nick), Nick on E and F
    Dir nd = Dir::make(e.ind, pind, name, m_disc->format() == Format::D ? QByteArray("Hugo") : QByteArray("Nick"));
    if (!m_disc->writeDir(&nd, err)) return false;
    d.entries << e;
    d.sortEntries();
    return m_disc->writeDir(&d, err);
}

bool ArcVolume::removeTree(quint32 ind, QString *err) {
    Dir d;
    if (!m_disc->readDir(ind, &d, err)) return false;
    while (!d.entries.isEmpty()) {
        const Entry e = d.entries.takeLast();
        if (e.isDir() && !removeTree(e.ind, err)) return false;
        if (!m_disc->release(d, e, err)) return false;
    }
    return true;
}

bool ArcVolume::remove(const Path &node, QString *err) {
    quint32 pind;
    Entry e;
    if (!find(node, &pind, &e, err)) return false;
    Dir d;
    if (!m_disc->readDir(pind, &d, err)) return false;
    if (e.isDir() && !removeTree(e.ind, err)) return false;
    d.entries.remove(d.indexOf(e.name()));
    if (!m_disc->release(d, e, err)) return false;
    return m_disc->writeDir(&d, err);
}

// Two names FileCore takes as the same (its case folding, Dir::upper)
static bool sameName(const QString &a, const QString &b) {
    const QByteArray x = a.toLatin1(), y = b.toLatin1();
    if (x.size() != y.size()) return false;
    for (int i = 0; i < x.size(); ++i)
        if (Dir::upper(quint8(x[i])) != Dir::upper(quint8(y[i]))) return false;
    return true;
}

// A directory renamed or moved: FileCore writes its new name into its tail padded with spaces, and leaves the title
// (and so the parent's ind, set by the caller) as it was (RISC OS 3.11 in Arculator, design/test-scripts/arculator Beh)
static void renameDirTail(Dir *d, const QString &name) {
    d->dirName = name.toLatin1().leftJustified(NameLen, ' ', true);
}

bool ArcVolume::rename(const Path &from, const Path &to, QString *err) {
    quint32 fromInd, toInd;
    Entry e;
    if (!find(from, &fromInd, &e, err)) return false;
    if (!validName(m_names, to.name(), e.isDir() ? NodeKind::Dir : NodeKind::File, err)) return false;
    if (!dirInd(to.parent(), &toInd, err)) return false;
    if (e.isDir()) {                             // not into itself
        const Path tp = to.parent();
        bool inside = tp.parts.size() >= from.parts.size();
        for (int k = 0; inside && k < from.parts.size(); ++k)
            inside = sameName(tp.parts[k], from.parts[k]);
        if (inside) { *err = "a directory can't be moved into itself"; return false; }
    }
    Dir src;
    if (!m_disc->readDir(fromInd, &src, err)) return false;
    const int i = src.indexOf(e.name());
    Entry moved = src.entries[i];
    moved.setName(to.name());
    if (fromInd == toInd) {
        const int j = src.indexOf(to.name());
        if (j >= 0 && j != i) { *err = displayPath(to) + " already exists"; return false; }
        if (e.name() == to.name()) return true;
        src.entries[i] = moved;
        src.sortEntries();
        if (!m_disc->writeDir(&src, err)) return false;
    } else {
        Dir dst;
        if (!m_disc->readDir(toInd, &dst, err)) return false;
        if (dst.indexOf(to.name()) >= 0) { *err = displayPath(to) + " already exists"; return false; }
        if (dst.entries.size() >= MaxDirEntries) {
            *err = QString("%1 is full (%2 entries)").arg(displayPath(to.parent()), QString::number(MaxDirEntries));
            return false;
        }
        src.entries.remove(i);
        if (!e.isDir() && e.shared() && e.length) {
            // a small file shares its disc object with its directory's other small files: its bytes move with it
            QByteArray data;
            if (!m_disc->readFile(e, &data, err) || !m_disc->release(src, e, err)) return false;
            if (!m_disc->allocFile(dst, e.length, &moved.ind, err) || !m_disc->writeObject(moved.ind, data, err)) return false;
        }
        if (!m_disc->writeDir(&src, err)) return false;
        if (!m_disc->readDir(toInd, &dst, err)) return false;      // as it is now (the map may have changed, not it)
        dst.entries << moved;
        dst.sortEntries();
        if (!m_disc->writeDir(&dst, err)) return false;
    }
    if (e.isDir()) {                             // its own tail: its parent, and its name
        Dir self;
        if (!m_disc->readDir(e.ind, &self, err)) return false;
        self.parent = toInd;
        renameDirTail(&self, to.name());
        if (!m_disc->writeDir(&self, err)) return false;
    }
    return true;
}

bool ArcVolume::setAttrs(const Path &node, const AttrValues &a, QString *err) {
    quint32 pind;
    Entry e;
    if (!find(node, &pind, &e, err)) return false;
    Dir d;
    if (!m_disc->readDir(pind, &d, err)) return false;
    Entry &x = d.entries[d.indexOf(e.name())];
    if (!applyAttrs(&x, a, err)) return false;
    return m_disc->writeDir(&d, err);
}

bool ArcVolume::setVolumeAttrs(const AttrValues &a, QString *err) {
    for (auto it = a.begin(); it != a.end(); ++it) {
        if (it.key() == "title") {
            const QString t = it.value().toString();
            if (t.size() > NameLen) { *err = QString("a disc name is at most %1 characters").arg(NameLen); return false; }
            for (QChar c : t)
                if (c.unicode() < 32 || c.unicode() > 255) { *err = QString("'%1' can't be in a disc name").arg(c); return false; }
            if (!m_disc->setDiscName(t, err)) return false;
        } else if (it.key() == "boot") {
            if (!m_disc->setBootOption(it.value().toInt(), err)) return false;
        } else {
            *err = "RISC OS discs have no " + it.key();
            return false;
        }
    }
    return true;
}

QMap<QString, QJsonObject> ArcVolume::toRetro(const dw::fs::Entry &e) const {
    QJsonObject a;
    if (!e.isDir()) {
        a["load"] = hex8(e.attrs.value("load").toUInt());
        a["exec"] = hex8(e.attrs.value("exec").toUInt());
    }
    QString s;                                   // the retro-files letters: owner L W R, public w r
    if (e.attrs.value("locked").toBool()) s += 'L';
    if (e.attrs.value("write").toBool()) s += 'W';
    if (e.attrs.value("read").toBool()) s += 'R';
    if (e.attrs.value("pubwrite").toBool()) s += 'w';
    if (e.attrs.value("pubread").toBool()) s += 'r';
    a["access"] = s;
    return {{"acorn", a}};
}

AttrValues ArcVolume::fromRetro(const QMap<QString, QJsonObject> &families, NodeKind kind) const {
    AttrValues v;
    const QJsonObject a = families.value("acorn");
    if (kind == NodeKind::File)
        for (const char *k : {"load", "exec"}) {
            bool ok = false;
            const quint32 n = a.value(k).toString().toUInt(&ok, 16);
            if (ok) v[k] = n;
        }
    if (a.contains("access")) {                  // case-sensitive: lower case letters are the public access
        const QString s = a.value("access").toString();
        v["read"] = s.contains('R');
        v["write"] = s.contains('W');
        v["locked"] = s.contains('L');
        v["pubread"] = s.contains('r');
        v["pubwrite"] = s.contains('w');
    } else {                                     // what RISC OS 3.11 gives a new file: WR
        v["read"] = v["write"] = true;
        v["pubread"] = false;
        bool ro = false;
        for (auto f = families.begin(); f != families.end(); ++f) ro = ro || f.value().value("readonly").toBool();
        v["locked"] = ro;
    }
    return v;
}

dw::fs::Placement ArcVolume::placeIncoming(const dw::TransferItem &item, const Path &targetDir) const {
    dw::fs::Placement p;
    p.dir = targetDir;
    if (item.sourceFs != "dfs" || item.isDir) {
        p.name = m_names.fromHost(item.name, item.isDir ? NodeKind::Dir : NodeKind::File);
        return p;
    }
    QChar letter;
    QString name;
    dw::dfs::splitName(item.name, &letter, &name);
    const dw::dfs::LetterPlace lp = dw::dfs::placeLetter(letter, name, m_flatten, [](QChar ch) { return validChar(ch); });
    if (lp.how == dw::dfs::LetterPlace::Subdir) p.dir = targetDir.child(lp.subdir);
    p.name = m_names.fromHost(lp.name, NodeKind::File);
    p.warning = lp.warning;
    return p;
}

bool ArcVolume::parsePath(const QString &text, Path *out, QString *err) const {
    QString t = text.trimmed();
    *out = Path();
    if (t.isEmpty() || t == "/" || t == "$") return true;
    if (t.startsWith("$.")) t = t.mid(2);
    else if (t.startsWith('$')) { *err = "a path starts $. or is just the name: " + text; return false; }
    const QStringList parts = t.split('.');
    for (const QString &p : parts)
        if (p.isEmpty()) { *err = "empty name in the path: " + text; return false; }
    out->parts = parts;
    return true;
}

QString ArcVolume::displayPath(const Path &p) const { return p.isRoot() ? QString("$") : "$." + p.parts.join('.'); }

// ------------------------------------------------------------------------------------------------ the disc map

// The bytes of xs that none of minus covers
static QVector<Extent> subtract(const QVector<Extent> &xs, const QVector<Extent> &minus) {
    QVector<Extent> out = xs;
    for (const Extent &m : minus) {
        QVector<Extent> next;
        for (const Extent &x : out) {
            const quint64 xe = x.start + x.length, me = m.start + m.length;
            if (me <= x.start || m.start >= xe) { next << x; continue; }
            if (m.start > x.start) next << Extent{x.start, m.start - x.start};
            if (me < xe) next << Extent{me, xe - me};
        }
        out = next;
    }
    return out;
}

namespace {
// Marks an Archimedes floppy on the disc map. Every piece is found first, by disc object: a directory's 2048 bytes, a
// file's bytes. Then, on a new map, each disc object's rest goes to its directory (or, if it holds files only, its
// first file): a file alone in its disc object owns all of it, the end of its last fragment too. D allocates in whole
// sectors.
class UsageMarker {
public:
    UsageMarker(const Disc *disc, dw::fs::UsageSink *sink)
        : m_disc(disc), m_sink(sink), m_newMap(disc->newMap()), m_size(disc->size()),
          m_sec(m_newMap ? int(disc->record().secSize()) : 1024),
          m_share(m_newMap ? 1u << (disc->record().log2SecSize + disc->record().shareSize) : 0) {}
    void findPieces(quint32 ind, const Path &path, int depth = 0);
    void markOldMap();
    void markNewMap();

private:
    struct Piece { QVector<Extent> xs; Use use; int owner; };
    void mark(const QVector<Extent> &xs, Use u, int owner);
    void markFree();

    const Disc *m_disc;
    dw::fs::UsageSink *m_sink;
    const bool m_newMap;
    const quint64 m_size;
    const int m_sec;
    const quint32 m_share;                      // E, F: shared files' unit
    QMap<quint32, QVector<Piece>> m_byObject;   // E, F: disc object -> its pieces, the directory's first
    QVector<Piece> m_pieces;                    // D
};
}

void UsageMarker::mark(const QVector<Extent> &xs, Use u, int owner) {
    for (const Extent &x : xs)
        if (x.start < m_size && x.length)
            m_sink->mark(*m_disc->linear(), qint64(x.start), qint64(qMin<quint64>(x.length, m_size - x.start)), u,
                         owner, qint64(x.start / quint64(m_sec)), m_sec);
}

void UsageMarker::markFree() {
    const auto freeSpace = m_disc->freeExtents();
    for (const Extent &x : freeSpace)
        if (x.start < m_size)
            m_sink->markFree(*m_disc->linear(), qint64(x.start), qint64(qMin<quint64>(x.length, m_size - x.start)), {},
                             -1, qint64(x.start / quint64(m_sec)), m_sec);
}

// A directory's piece, and those of all in it.
void UsageMarker::findPieces(quint32 ind, const Path &path, int depth) {
    if (depth > 64) return;
    QString e;
    Piece dp{{}, Use::Directory, m_sink->owner(path, path.isRoot() ? QString("$") : QString())};
    m_disc->extents(ind, DirBytes, &dp.xs, &e);
    if (m_newMap) m_byObject[(ind >> 8) & 0x7FFF].prepend(dp);
    else m_pieces << dp;
    Dir d;
    if (!m_disc->readDir(ind, &d, &e)) return;
    for (const Entry &en : std::as_const(d.entries)) {
        const Path p = path.child(en.name());
        if (en.isDir()) { findPieces(en.ind, p, depth + 1); continue; }
        if (!en.length) continue;
        Piece fp{{}, Use::File, m_sink->owner(p)};
        // A file owns what is allocated to it: on a new map its share units (a file alone in its disc object
        // owns the whole object: markNewMap), on D whole sectors.
        const quint32 unit = m_newMap && (en.ind & 0xFF) ? m_share : quint32(m_sec);
        m_disc->extents(en.ind, (quint64(en.length) + unit - 1) / unit * unit, &fp.xs, &e);
        if (m_newMap) m_byObject[(en.ind >> 8) & 0x7FFF] << fp;
        else m_pieces << fp;
    }
}

// D: the rest of the disc is used in the old map, but nothing has it.
void UsageMarker::markOldMap() {
    mark(m_disc->mapExtents(), Use::Map, -1);
    QVector<Extent> said = m_disc->mapExtents() + m_disc->freeExtents();
    for (const Piece &p : std::as_const(m_pieces)) {
        mark(p.xs, p.use, p.owner);
        said += p.xs;
    }
    markFree();
    mark(subtract({Extent{0, m_size}}, said), Use::Lost, -1);
}

void UsageMarker::markNewMap() {
    const NewMap &map = m_disc->newMapData();
    for (auto it = m_byObject.constBegin(); it != m_byObject.constEnd(); ++it) {
        QVector<Extent> all;
        for (const Piece &p : it.value()) { mark(p.xs, p.use, p.owner); all += p.xs; }
        const Piece &first = it.value().first();
        // object 2's rest: the boot block (F) and both copies of the map
        if (it.key() == 2) mark(subtract(map.object(2), all), Use::Map, -1);
        else mark(subtract(map.object(it.key()), all), first.use, first.owner);
    }
    markFree();
    for (const NewMap::Fragment &f : map.fragments())       // allocated in the map, but no directory holds it
        if (!f.free && f.id > 2 && !m_byObject.contains(f.id)) mark({Extent{f.start, f.length}}, Use::Lost, -1);
}

bool ArcVolume::usage(dw::fs::UsageSink *sink, QString *) const {
    UsageMarker m(m_disc, sink);
    m.findPieces(m_disc->rootInd(), Path());
    if (m_disc->newMap()) m.markNewMap();
    else m.markOldMap();
    return true;
}

} // namespace Arc
