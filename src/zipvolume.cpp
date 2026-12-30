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
#include "zipvolume.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <algorithm>

#include "arcfs.h"
#include "hostpolicy.h"

using dw::fs::AttrSpec;
using dw::fs::Entry;
using dw::fs::NodeKind;
using dw::fs::Path;

namespace Acorn {

static const quint16 AcornField = 0x4341;                // "AC"

// OS_File's attributes, in the order they are listed
static const struct { const char *key, *label; char letter; quint8 bit; } Access[] = {
    {"locked", "Locked", 'L', 0x08}, {"write", "Write", 'W', 0x02}, {"read", "Read", 'R', 0x01},
    {"execute", "Execute", 'E', 0x04}, {"pubwrite", "Public write", 'w', 0x20}, {"pubread", "Public read", 'r', 0x10}};

bool ZipNameRules::valid(const QString &, NodeKind, QString *why) const {
    if (why) *why = ZipVolume::readOnlyWhy();
    return false;
}

dw::fs::Caps ZipVolume::caps() const {
    dw::fs::Caps c;
    c.dirs = true;
    c.rename = false;
    c.dates = true;
    return c;
}

QVector<AttrSpec> ZipVolume::fileAttrs() const {
    QVector<AttrSpec> v;
    for (const auto &f : Access) {
        AttrSpec a;
        a.key = f.key;
        a.label = f.label;
        a.type = AttrSpec::Bool;
        a.editable = false;
        a.dirs = true;
        a.sample = "L";
        a.letter = QChar(f.letter);
        v << a;
    }
    for (const char *key : {"load", "exec", "type"}) {
        AttrSpec a;
        a.key = key;
        a.label = a.key.left(1).toUpper() + a.key.mid(1);
        a.type = AttrSpec::Hex;
        a.bits = a.key == "type" ? 12 : 32;
        a.sample = a.key == "type" ? "FFF" : "FFFFFFFF";
        a.editable = false;
        v << a;
    }
    return v;
}

dw::fs::VolumeInfo ZipVolume::info() const {
    dw::fs::VolumeInfo v;
    for (const Node &n : m_nodes) v.total += n.entry.size;
    return v;
}

// ------------------------------------------------------------------------------------------------ opening

// A name's folders and its own part. A zip can hold any text here: "", "." and ".." are no names of anything.
static QStringList partsOf(const QString &name) {
    QStringList parts = name.split('/', Qt::SkipEmptyParts);
    parts.removeAll(".");
    for (QString &p : parts) if (p == "..") p = "__";
    return parts;
}

// A node called name in a folder, or "NAME (2)" when that is taken.
int ZipVolume::addNode(int parent, const QString &dir, const QString &name, NodeKind kind) {
    const QString in = dir.isEmpty() ? QString() : dir + "/";
    Node n;
    n.entry.name = name;
    for (int k = 2; m_index.contains(in + n.entry.name); ++k) n.entry.name = QString("%1 (%2)").arg(name, QString::number(k));
    n.entry.kind = kind;
    n.path = in + n.entry.name;
    n.item.name = name;
    n.item.isDir = kind == NodeKind::Dir;
    const int at = m_nodes.size();
    m_nodes << n;
    m_nodes[parent].kids << at;
    m_index.insert(n.path, at);
    return at;
}

int ZipVolume::folderNode(const QStringList &parts) {
    int at = 0;
    QString zipPath;
    for (const QString &part : parts) {
        zipPath += "/" + part;
        const auto known = m_folders.constFind(zipPath);
        at = known != m_folders.constEnd() ? *known : addNode(at, QString(m_nodes[at].path), part, NodeKind::Dir);
        m_folders.insert(zipPath, at);
    }
    return at;
}

// The .inf files that are another file's: that file's name in the zip -> its .inf's entry. A file with RISC OS's own
// field needs none, so an .inf beside it is a file like any.
QHash<QString, int> ZipVolume::sidecars() const {
    QSet<QString> plain;
    QByteArray field;
    const auto &entries = m_zip.entries();
    for (const auto &e : entries) if (!e.isDir && !e.extraField(AcornField, &field)) plain.insert(e.name);
    QHash<QString, int> h;
    for (int i = 0; i < entries.size(); ++i) {
        const QString &n = entries[i].name;
        if (!entries[i].isDir && n.endsWith(".inf", Qt::CaseInsensitive) && plain.contains(n.left(n.size() - 4))) h.insert(n.left(n.size() - 4), i);
    }
    return h;
}

// A name as Acorn's filing systems have it: a zip has other characters for the ones DOS can't hold, all of them ones an
// Acorn name can't (mdfs.net, Docs/Comp/BBC/Filing/Metadata).
static QString acornName(QString name) {
    static const struct { char zip, acorn; } swapped[] = {{'.', '/'}, {'#', '?'}, {'$', '>'}, {'@', '='}, {'&', '+'}, {'%', ';'}};
    for (const auto &s : swapped) name.replace(s.zip, s.acorn);
    return name;
}

// Acorn's own field: "ARC0", load, exec, attributes. It may stop early: then exec is load, and the access WRwr. false:
// the entry has none.
static bool takeAcornField(const dw::archive::ZipFile::Entry &z, dw::TransferItem *it) {
    QByteArray f;
    if (!z.extraField(AcornField, &f) || !f.startsWith("ARC0")) return false;
    auto word = [&f](int at, quint32 otherwise) {
        if (at + 4 > f.size()) return otherwise;
        quint32 v = 0;
        for (int k = 3; k >= 0; --k) v = v << 8 | quint8(f[at + k]);
        return v;
    };
    const quint32 load = word(4, 0), exec = word(8, load), bits = word(12, 0x33);     // the bytes above the first aren't attributes
    QString access;
    for (const auto &a : Access)
        if ((bits & a.bit) && !(it->isDir && (a.bit & 0x07))) access += QChar(a.letter);      // a directory has no R, W or E
    QJsonObject o;
    o["access"] = access;
    if (!it->isDir) {
        o["load"] = RetroFiles::hex8(load);
        o["exec"] = RetroFiles::hex8(exec);
    }
    it->attrs["acorn"] = o;
    it->sourceFs = "adfs";
    it->name = acornName(it->name);
    return true;
}

bool ZipVolume::takeInf(int infEntry, dw::TransferItem *it) const {
    QByteArray text;
    InfData inf;
    if (!m_zip.read(infEntry, &text, nullptr) || !parseInf(QString::fromLatin1(text).section('\n', 0, 0), it->name, &inf)) return false;
    applyInf(inf, it);
    return true;
}

// HostFS keeps a file's date as the computer's; a zip's has no time zone, and is taken as RISC OS would show it.
static qint64 hostFsTime(const QDateTime &t) { return t.isValid() ? QDateTime(t.date(), t.time(), QTimeZone::utc()).toMSecsSinceEpoch() : 0; }

void ZipVolume::takeHostFsNames() {
    QVector<int> unnamed;
    bool any = false;
    for (int i = 1; i < m_nodes.size(); ++i) {
        Node &n = m_nodes[i];
        if (n.item.isDir || !n.item.sourceFs.isEmpty()) continue;
        if (applyHostFsName(n.item.name, hostFsTime(n.entry.modified), &n.item)) any = true;
        else unnamed << i;
    }
    if (!any) return;
    for (int i : std::as_const(unnamed)) applyHostFsName(m_nodes[i].item.name + ",fff", hostFsTime(m_nodes[i].entry.modified), &m_nodes[i].item);
}

// The entry's label and attributes, from what the file is on a disc
void ZipVolume::finish(Node *n) {
    if (n->item.name != n->entry.name) n->entry.label = n->item.name;
    const QJsonObject a = n->item.attrs.value("acorn");
    if (a.isEmpty()) return;
    const QString access = a["access"].toString();
    for (const auto &x : Access) n->entry.attrs[x.key] = access.contains(QChar(x.letter));
    if (n->item.isDir) return;
    Arc::Entry e;
    RetroFiles::parseHex(a["load"], &e.load);
    RetroFiles::parseHex(a["exec"], &e.exec);
    n->entry.attrs["load"] = e.load;
    n->entry.attrs["exec"] = e.exec;
    if (n->item.sourceFs == "dfs") { m_mainFs = "dfs"; return; }          // DFS keeps no file types
    if (m_mainFs.isEmpty()) m_mainFs = "adfs";
    const int year = e.hasStamp() ? e.stamp().date().year() : 0;
    if (year < 1981 || year > 2100) return;              // the window's own rule for showing a type
    n->entry.attrs["type"] = e.fileType();
    n->entry.modified = e.stamp();
}

void ZipVolume::listLabels(int folder, const QString &in) {
    for (int k : std::as_const(m_nodes[folder].kids)) {
        const QString path = in + m_nodes[k].entry.shown();
        if (!m_listed.contains(path)) m_listed.insert(path, k);
        if (m_nodes[k].entry.isDir()) listLabels(k, path + "/");
    }
}

bool ZipVolume::open(const QString &path, QString *err) {
    m_nodes = {Node()};
    m_nodes[0].entry.kind = NodeKind::Dir;
    m_index = {{QString(), 0}};
    m_folders.clear();
    m_mainFs.clear();
    m_files = 0;
    if (!m_zip.open(path, err)) return false;
    const auto &entries = m_zip.entries();
    const QHash<QString, int> infs = sidecars();
    QSet<int> used;
    for (auto i = infs.begin(); i != infs.end(); ++i) used.insert(i.value());
    for (int i = 0; i < entries.size(); ++i) {
        const dw::archive::ZipFile::Entry &z = entries[i];
        QStringList parts = partsOf(z.name);
        if (parts.isEmpty() || used.contains(i)) continue;
        int at;
        if (z.isDir) {
            at = folderNode(parts);
        } else {
            const QString name = parts.takeLast();
            const int dir = folderNode(parts);
            at = addNode(dir, QString(m_nodes[dir].path), name, NodeKind::File);
            ++m_files;
        }
        Node &n = m_nodes[at];
        n.zipEntry = i;
        n.entry.size = z.isDir ? 0 : z.size;
        n.entry.modified = z.when;
        n.entry.problem = z.problem;
        if (!z.isDir && infs.contains(z.name)) takeInf(infs[z.name], &n.item);
        else if (n.item.sourceFs.isEmpty()) takeAcornField(z, &n.item);
    }
    takeHostFsNames();
    for (Node &n : m_nodes) {
        finish(&n);
        std::stable_sort(n.kids.begin(), n.kids.end(), [this](int a, int b) {
            return m_nodes[a].item.name.compare(m_nodes[b].item.name, Qt::CaseInsensitive) < 0; });
    }
    m_listed.clear();
    listLabels(0, QString());
    return true;
}

// ------------------------------------------------------------------------------------------------ reading

int ZipVolume::nodeAt(const Path &p) const { return m_index.value(p.parts.join('/'), -1); }

bool ZipVolume::parsePath(const QString &text, Path *out, QString *err) const {
    if (!Volume::parsePath(text, out, err)) return false;
    const int at = m_listed.value(out->parts.join('/'), -1);
    if (nodeAt(*out) < 0 && at >= 0) *out = Path(m_nodes[at].path.split('/'));
    return true;
}

bool ZipVolume::list(const Path &dir, QVector<Entry> *out, QString *err) const {
    const int at = nodeAt(dir);
    if (at < 0 || !m_nodes[at].entry.isDir()) { if (err) *err = displayPath(dir) + ": no such folder"; return false; }
    out->clear();
    for (int k : m_nodes[at].kids) out->append(m_nodes[k].entry);
    return true;
}

bool ZipVolume::stat(const Path &node, Entry *out, QString *err) const {
    const int at = nodeAt(node);
    if (at < 0) { if (err) *err = displayPath(node) + ": not found"; return false; }
    *out = m_nodes[at].entry;
    return true;
}

bool ZipVolume::read(const Path &file, QByteArray *out, QString *err) const {
    const int at = nodeAt(file);
    if (at < 0) { if (err) *err = displayPath(file) + ": not found"; return false; }
    return m_zip.read(m_nodes[at].zipEntry, out, err);
}

dw::fs::Report ZipVolume::check() const {
    dw::fs::Report r;
    int good = 0;
    for (const Node &n : m_nodes) {
        if (n.entry.isDir()) continue;
        QByteArray data;
        QString err;
        if (m_zip.read(n.zipEntry, &data, &err)) ++good;
        else (n.entry.problem.isEmpty() ? r.errors : r.warnings) << n.path + ": " + err;
    }
    r.info << QString("%1 of %2 file%3 unpacked, each with the right checksum").arg(good).arg(m_files).arg(m_files == 1 ? "" : "s");
    return r;
}

// ------------------------------------------------------------------------------------------------ copying out

QString ZipVolume::sourceFsOf(const Path &dir, const Entry &e) const {
    const int at = nodeAt(dir.child(e.name));
    return at < 0 ? QString() : m_nodes[at].item.sourceFs;
}

QMap<QString, QJsonObject> ZipVolume::toRetroIn(const Path &dir, const Entry &e) const {
    const int at = nodeAt(dir.child(e.name));
    return at < 0 ? QMap<QString, QJsonObject>() : m_nodes[at].item.attrs;
}

// A HostFS name's suffix is its addresses, not part of it. (Any other file whose name on a disc differs is called what
// it is in the zip: the kit's rule.)
QString ZipVolume::hostNameFor(const Entry &e) const {
    static const QRegularExpression suffix(",([0-9A-Fa-f]{3}|[0-9A-Fa-f]{8}-[0-9A-Fa-f]{8})$");
    return e.label.isEmpty() || !e.name.contains(suffix) ? QString() : QString(e.name).remove(suffix);
}

} // namespace Acorn
