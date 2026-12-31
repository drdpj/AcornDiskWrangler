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
#include "riscosvolume.h"

#include "arcfs.h"

using dw::fs::NodeKind;
using dw::fs::Path;

namespace Acorn {

bool RiscosVolume::open(const QString &path, QString *err) {
    clearNodes();
    if (!m_archive.open(path, err)) return false;
    QVector<int> nodes;                                  // of each entry
    const auto &entries = m_archive.entries();
    for (int i = 0; i < entries.size(); ++i) {
        const RiscosArchive::Entry &e = entries[i];
        const int at = addNode(e.parent < 0 ? 0 : nodes[e.parent], e.name, e.isDir ? NodeKind::Dir : NodeKind::File);
        nodes << at;
        Node &n = m_nodes[at];
        n.source = i;
        n.entry.size = e.isDir ? 0 : e.size;
        n.entry.modified = e.when;
        n.entry.problem = e.problem;
        if (e.acorn) setAcorn(&n.item, e.load, e.exec, e.attributes);
        Arc::Entry stamp;
        stamp.load = e.load;
        stamp.exec = e.exec;
        if (e.isDir && stamp.hasStamp()) n.entry.modified = stamp.stamp();
    }
    finishNodes();
    markLocked();
    return true;
}

void RiscosVolume::markLocked() {
    for (Node &n : m_nodes) {
        if (n.source < 0) continue;
        const RiscosArchive::Entry &e = m_archive.entries()[n.source];
        n.damaged = e.locked;
        n.entry.problem = e.locked ? RiscosArchive::lockedWhy() : e.problem;
    }
}

int RiscosVolume::unlock(const QString &password) {
    const int opened = m_archive.unlock(password.toLatin1());        // RISC OS's own characters
    markLocked();
    return opened;
}

bool RiscosVolume::parsePath(const QString &text, Path *out, QString *err) const {
    QString t = text.trimmed();
    if (t == "/" || t == "$") t.clear();
    if (t.startsWith("$.")) t = t.mid(2);
    *out = t.isEmpty() ? Path() : Path(t.split('.'));
    if (!out->parts.contains(QString())) return true;
    if (err) *err = "empty name in the path: " + text;
    return false;
}

QString RiscosVolume::displayPath(const Path &p) const { return p.isRoot() ? QString("$") : "$." + p.parts.join('.'); }

QString RiscosVolume::checkedText(int good) const {
    int none = 0;
    for (const auto &e : m_archive.entries()) if (!e.isDir && !e.hasCrc && e.size > 0 && e.problem.isEmpty()) ++none;
    const QString all = ArchiveVolume::checkedText(good);
    return none == 0 ? all : all + QString(", but for %1 that the archive has no checksum for").arg(none);
}

} // namespace Acorn
