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
// mainwindow_copy.cpp - copying out, drops between windows and from other programs, Copy and Paste.
#include "mainwindow.h"
#include "mainwindow_p.h"
#include "dragout.h"

#include <QApplication>
#include <QDataStream>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>

using namespace Adfs;

// ================================================ copying between discs

// Copying out, on the kit's pattern (5d's CP/M exportForCopy): the items are read by exportItems, then what this
// program's copies have always carried is put right: a date only where the tool showed one (ADFS files, 1981-2100; FAT;
// never DFS), as a local date and time.
static void copyDates(dw::TransferItem *t) {
    const QDateTime w = t->when;
    t->when = QDateTime();
    const bool plausible = w.isValid() && w.date().year() >= 1981 && w.date().year() <= 2100;
    if (t->sourceFs == "fat" ? w.isValid() : (t->sourceFs == "adfs" && !t->isDir && plausible)) t->when = QDateTime(w.date(), w.time());
    for (dw::TransferItem &k : t->kids) copyDates(&k);
}

bool MainWindow::exportForCopy(const QVector<Item> &items, QVector<dw::TransferItem> *out, QString *err) const {
    if (!exportItems(items, out, err)) return false;
    for (dw::TransferItem &t : *out) copyDates(&t);
    return true;
}

// A drag's reference as the kit's address: the row the drag was made from, or (a reference that came in a drop's
// payload) the row of the source tree it names, or for a DFS file its name in its side.
bool MainWindow::refItems(int pane, const QVector<DragRef> &refs, QVector<Item> *out, QString *err) const {
    out->clear();
    for (const DragRef &r : refs) {
        if (r.mount >= 0) { out->append(Item(r.mount, r.path)); continue; }
        if (pane == PaneDfs0 || pane == PaneDfs1) {         // a DFS row's parent is its side (one tree shows both)
            if (r.name.size() < 3) { *err = "bad item"; return false; }
            out->append(Item(m_doc.dfsMount(pane == PaneDfs1 || r.parent == 1 ? 1 : 0), dw::fs::Path({r.name})));
            continue;
        }
        QTreeWidget *t = pane == PaneDos ? static_cast<QTreeWidget *>(m_dosTree)
                       : pane == PaneTape ? static_cast<QTreeWidget *>(m_tapeTree)
                       : pane == PaneZip ? static_cast<QTreeWidget *>(m_archiveTree)
                       : pane == PaneArc ? static_cast<QTreeWidget *>(m_arcTree) : static_cast<QTreeWidget *>(m_tree);
        QList<QTreeWidgetItem *> todo;
        for (int i = 0; i < t->topLevelItemCount(); ++i) todo << t->topLevelItem(i);
        bool found = false;
        while (!todo.isEmpty() && !found) {
            QTreeWidgetItem *it = todo.takeFirst();
            if (!it->data(0, RoleIsRoot).toBool() && it->data(0, RoleParent).toUInt() == r.parent &&
                it->data(0, RoleName).toString() == r.name) {
                const dw::ui::PaneRow row = dw::ui::VolumePane::rowOf(it);
                if (row.valid()) { out->append(Item(row.mount, row.path)); found = true; }
            }
            for (int i = 0; i < it->childCount(); ++i) todo << it->child(i);
        }
        if (!found) { *err = QString("'%1' not found").arg(r.name); return false; }
    }
    return true;
}

bool MainWindow::exportRefs(int pane, const QVector<DragRef> &refs, QVector<dw::TransferItem> *out, QString *err) {
    QVector<Item> items;
    if (!refItems(pane, refs, &items, err)) return false;
    return exportForCopy(items, out, err);
}
// Files dragged from another copy of this program or from another tool, described by the retro-files JSON
// (docs/retro-files-format.md): imported like a copy between two of this program's windows.
void MainWindow::onRetroFilesDrop(int pane, quint32 dir, const QByteArray &json) {
    if (!paneEditable(pane)) {
        QMessageBox::warning(this, "Read-only", "The destination is read-only, so nothing was copied.");
        return;
    }
    QVector<dw::TransferItem> items;
    QString err;
    if (!dw::xfer::readJson(json, &items, &err)) { QMessageBox::warning(this, "Copy", err); return; }
    importAll(pane, dir, items, {}, false, true);
}

void MainWindow::onInternalDrop(int pane, quint32 dir, const QByteArray &payload) {
    QDataStream ds(payload);
    quint64 win = 0;
    qint32 srcPane = 0, n = 0;
    ds >> win >> srcPane >> n;
    QVector<DragRef> refs;
    for (int i = 0; i < n && ds.status() == QDataStream::Ok; ++i) {
        DragRef r;
        quint32 par = 0;
        QString nm;
        bool isDir = false;
        ds >> par >> nm >> isDir;
        r.parent = par; r.name = nm; r.isDir = isDir;
        refs.append(r);
    }
    MainWindow *src = byId(win);
    if (!src || refs.isEmpty()) { QMessageBox::warning(this, "Copy", "The source window is no longer open."); return; }
    if (src == this && srcPane == PaneTape && pane == PaneTape) return;   // (a move within the tape: moveTapeRows)
    if (src == this && (srcPane == PaneDfs0 || srcPane == PaneDfs1) && (pane == PaneDfs0 || pane == PaneDfs1)) {
        int to = pane == PaneDfs1 ? 1 : 0;                // within one window: only from one side to the other
        QVector<DragRef> other;
        for (const DragRef &r : refs) if (int(r.parent) != to) other << r;
        if (other.isEmpty()) { statusBar()->showMessage(QString("Those files are already on drive %1.").arg(to * 2), 6000); return; }
        refs = other;
        srcPane = PaneDfs0;                               // the side comes from each ref
    }
    if (!paneEditable(pane)) {
        QMessageBox::warning(this, "Read-only", "The destination is read-only, so nothing was copied.");
        return;
    }
    QVector<dw::TransferItem> items;
    QString err;
    if (!src->exportRefs(srcPane, refs, &items, &err)) { QMessageBox::warning(this, "Copy", err); return; }
    importAll(pane, dir, items, {}, true, true);
}

// ================================================ copy and paste

dw::DragSpec MainWindow::dragSpec(int pane) const {
    dw::DragSpec s = RetroFiles::dragSpec(extractNames(), QFileInfo(m_doc.path()).fileName(), pane);
    if (pane == PaneZip && m_doc.isArchive()) {
        const Acorn::ArchiveVolume *archive = m_doc.archive();
        s.filesystem = archive->acornFiles() ? archive->mainFs() : archive->fsId();
    }
    return s;
}

// Edit > Copy takes a copy of the selection there and then (the kit's publishCopy: a paste in this program gets exactly
// those; the desktop and other programs get the files).
void MainWindow::copySelected() {
    auto *t = static_cast<DropTree *>(currentTree());
    QVector<DragRef> refs = t->refsFor(t->selectedItems());
    if (refs.isEmpty()) { statusBar()->showMessage("Select the files to copy.", 4000); return; }
    int pane = t == m_dfsTree ? PaneDfs0 : t->pane();      // DFS refs carry their side
    QVector<Item> picked;
    QVector<dw::TransferItem> copied;
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    bool ok = refItems(pane, refs, &picked, &err) && exportForCopy(picked, &copied, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) { QMessageBox::warning(this, "Copy", err); return; }
    const int n = publishCopy(copied, dragSpec(pane));
    statusBar()->showMessage(QString("Copied %1 file%2 - Edit > Paste puts %3 into another disc, a folder on the desktop "
                                     "or another program.").arg(n).arg(n == 1 ? "" : "s").arg(n == 1 ? "it" : "them"), 8000);
}

// Edit > Paste: into the directory of the current row (ADFS, DOS) or the side in use (DFS), as Add files would.
void MainWindow::paste() {
    int pane = PaneAdfs;
    quint32 dir = targetDirForItem(m_tree->currentItem());
    if (dosActive()) { pane = PaneDos; dir = dosTargetDir(m_dosTree->currentItem()); }
    else if (dfsSide() >= 0) { pane = dfsSide() ? PaneDfs1 : PaneDfs0; dir = 0; }
    else if (tapeActive()) pane = PaneTape;
    else if (arcActive()) { pane = PaneArc; dir = arcTargetDir(m_arcTree->currentItem()); }
    if (!m_doc.isOpen()) return;
    if (!paneEditable(pane)) { QMessageBox::warning(this, "Paste", "This disc is read-only: " + readOnlyReason() + "."); return; }
    PasteTo to;
    to.copied = [this, pane, dir](const QVector<dw::TransferItem> &items) { importAll(pane, dir, items, {}, true, true); };
    to.retroFiles = [this, pane, dir](const QByteArray &json) { onRetroFilesDrop(pane, dir, json); };
    to.paths = [this, pane, dir](const QStringList &paths) {      // files copied in a file manager: as Add files
        if (pane == PaneAdfs) importPaths(paths, dir);
        else if (pane == PaneTape) tapeImportPaths(paths);
        else if (pane == PaneArc) arcImportPaths(paths, dir);
        else if (pane == PaneDos) dosImportPaths(paths, dir);
        else dfsImportPaths(pane == PaneDfs1 ? 1 : 0, paths);
    };
    if (!pasteClipboard(to))
        statusBar()->showMessage("Nothing to paste: copy some files first (here, in another window, or in a file manager).", 6000);
}
