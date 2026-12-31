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

#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include "hostpolicy.h"

using dw::fs::NodeKind;

namespace Acorn {

static const quint16 AcornField = 0x4341;                // "AC"

// A name's folders and its own part. A zip can hold any text here: "", "." and ".." are no names of anything.
static QStringList partsOf(const QString &name) {
    QStringList parts = name.split('/', Qt::SkipEmptyParts);
    parts.removeAll(".");
    for (QString &p : parts) if (p == "..") p = "__";
    return parts;
}

int ZipVolume::folderNode(const QStringList &parts) {
    int at = 0;
    QString zipPath;
    for (const QString &part : parts) {
        zipPath += "/" + part;
        const auto known = m_folders.constFind(zipPath);
        at = known != m_folders.constEnd() ? *known : addNode(at, part, NodeKind::Dir);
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
bool ZipVolume::takeAcornField(const dw::archive::ZipFile::Entry &z, dw::TransferItem *it) {
    QByteArray f;
    if (!z.extraField(AcornField, &f) || !f.startsWith("ARC0")) return false;
    auto word = [&f](int at, quint32 otherwise) {
        if (at + 4 > f.size()) return otherwise;
        quint32 v = 0;
        for (int k = 3; k >= 0; --k) v = v << 8 | quint8(f[at + k]);
        return v;
    };
    const quint32 load = word(4, 0), exec = word(8, load), bits = word(12, 0x33);     // the bytes above the first aren't attributes
    setAcorn(it, load, exec, bits);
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

bool ZipVolume::open(const QString &path, QString *err) {
    clearNodes();
    m_folders.clear();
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
            at = addNode(dir, name, NodeKind::File);
        }
        Node &n = m_nodes[at];
        n.source = i;
        n.entry.size = z.isDir ? 0 : z.size;
        n.entry.modified = z.when;
        n.entry.problem = z.problem;
        if (!z.isDir && infs.contains(z.name)) takeInf(infs[z.name], &n.item);
        else if (n.item.sourceFs.isEmpty()) takeAcornField(z, &n.item);
    }
    takeHostFsNames();
    finishNodes();
    return true;
}

// A HostFS name's suffix is its addresses, not part of it. (Any other file whose name on a disc differs is called what
// it is in the zip: the kit's rule.)
QString ZipVolume::hostNameFor(const dw::fs::Entry &e) const {
    static const QRegularExpression suffix(",([0-9A-Fa-f]{3}|[0-9A-Fa-f]{8}-[0-9A-Fa-f]{8})$");
    return e.label.isEmpty() || !e.name.contains(suffix) ? QString() : QString(e.name).remove(suffix);
}

} // namespace Acorn
