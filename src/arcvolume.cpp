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
#include <QMap>
#include <functional>

#include <diskwrangler/fs/usage.h>

using dw::fs::AttrSpec;
using dw::fs::AttrValues;
using dw::fs::NodeKind;
using dw::fs::Path;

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
    type.key = "type"; type.label = "Type"; type.type = AttrSpec::Hex; type.bits = 12; type.editable = false; type.sample = "FFF";
    return v << load << exec << type;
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
        if (e.hasStamp()) { x.attrs["type"] = e.fileType(); x.modified = e.stamp(); }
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
    for (const Entry &e : d.entries) out->append(entry(e));
    return true;
}

bool ArcVolume::read(const Path &file, QByteArray *out, QString *err) const {
    quint32 p;
    Entry e;
    if (!find(file, &p, &e, err)) return false;
    if (e.isDir()) { *err = displayPath(file) + " is a directory"; return false; }
    return m_disc->readFile(e, out, err);
}

// Writing comes with series arc-2; until then the volume is mounted read-only and these are never reached.
bool ArcVolume::write(const Path &, const QString &, const QByteArray &, const AttrValues &, const QDateTime &, bool,
                      QString *err) {
    *err = formatName(m_disc->format()) + " discs can't be changed yet";
    return false;
}

bool ArcVolume::remove(const Path &, QString *err) {
    *err = formatName(m_disc->format()) + " discs can't be changed yet";
    return false;
}

bool ArcVolume::setAttrs(const Path &, const AttrValues &, QString *err) {
    *err = formatName(m_disc->format()) + " discs can't be changed yet";
    return false;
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
    } else {                                     // what RISC OS gives a new file: WR/r
        v["read"] = v["write"] = v["pubread"] = true;
        bool ro = false;
        for (auto f = families.begin(); f != families.end(); ++f) ro = ro || f.value().value("readonly").toBool();
        v["locked"] = ro;
    }
    return v;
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

bool ArcVolume::usage(dw::fs::UsageSink *sink, QString *err) const {
    using dw::fs::Use;
    Q_UNUSED(err);
    const dw::device::Linear &lin = *m_disc->linear();
    const quint64 size = m_disc->size();
    const int sec = m_disc->newMap() ? int(m_disc->record().secSize()) : 1024;
    auto mark = [&](const QVector<Extent> &xs, Use u, int owner) {
        for (const Extent &x : xs)
            if (x.start < size && x.length)
                sink->mark(lin, qint64(x.start), qint64(qMin<quint64>(x.length, size - x.start)), u, owner,
                           qint64(x.start / quint64(sec)), sec);
    };
    const bool nm = m_disc->newMap();
    const quint32 share = nm ? 1u << (m_disc->record().log2SecSize + m_disc->record().shareSize) : 0;   // shared files' unit
    // Every piece first, by disc object: a directory's 2048 bytes, a file's bytes. Then, on a new map, each disc
    // object's rest goes to its directory (or, if it holds files only, its first file): a file alone in its disc
    // object owns all of it, the end of its last fragment too. D allocates in whole sectors.
    struct Piece { QVector<Extent> xs; Use use; int owner; };
    QMap<quint32, QVector<Piece>> byObject;     // E, F: disc object -> its pieces, the directory's first
    QVector<Piece> pieces;                      // D
    std::function<void(quint32, const Path &, int)> walk = [&](quint32 ind, const Path &path, int depth) {
        if (depth > 64) return;
        QString e;
        Piece dp{{}, Use::Directory, sink->owner(path, path.isRoot() ? QString("$") : QString())};
        m_disc->extents(ind, DirBytes, &dp.xs, &e);
        if (nm) byObject[(ind >> 8) & 0x7FFF].prepend(dp); else pieces << dp;
        Dir d;
        if (!m_disc->readDir(ind, &d, &e)) return;
        for (const Entry &en : d.entries) {
            const Path p = path.child(en.name());
            if (en.isDir()) { walk(en.ind, p, depth + 1); continue; }
            if (!en.length) continue;
            Piece fp{{}, Use::File, sink->owner(p)};
            // A file owns what is allocated to it: on a new map its share units (a file alone in its disc object
            // owns the whole object, below), on D whole sectors.
            const quint32 unit = nm && (en.ind & 0xFF) ? share : quint32(sec);
            m_disc->extents(en.ind, (quint64(en.length) + unit - 1) / unit * unit, &fp.xs, &e);
            if (nm) byObject[(en.ind >> 8) & 0x7FFF] << fp; else pieces << fp;
        }
    };
    walk(m_disc->rootInd(), Path(), 0);
    if (!nm) mark(m_disc->mapExtents(), Use::Map, -1);
    for (const Piece &p : pieces) mark(p.xs, p.use, p.owner);
    for (auto it = byObject.begin(); it != byObject.end(); ++it) {
        QVector<Extent> all;
        for (const Piece &p : it.value()) { mark(p.xs, p.use, p.owner); all += p.xs; }
        const Piece &first = it.value().first();
        if (it.key() == 2) {                    // object 2's rest: the boot block (F) and both copies of the map
            mark(subtract(m_disc->newMapData().object(2), all), Use::Map, -1);
            continue;
        }
        mark(subtract(m_disc->newMapData().object(it.key()), all), first.use, first.owner);
    }
    for (const Extent &x : m_disc->freeExtents())
        if (x.start < size)
            sink->markFree(lin, qint64(x.start), qint64(qMin<quint64>(x.length, size - x.start)), {}, -1,
                           qint64(x.start / quint64(sec)), sec);
    if (nm) {                                   // allocated in the map, but no directory holds it
        for (const NewMap::Fragment &f : m_disc->newMapData().fragments())
            if (!f.free && f.id > 2 && !byObject.contains(f.id))
                mark({Extent{f.start, f.length}}, Use::Lost, -1);
    } else {                                    // D: used in the old map, but nothing has it
        QVector<Extent> said = m_disc->mapExtents() + m_disc->freeExtents();
        for (const Piece &p : pieces) said += p.xs;
        mark(subtract({Extent{0, size}}, said), Use::Lost, -1);
    }
    return true;
}

} // namespace Arc
