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
// mainwindow_tree.cpp - the panes' rows, the selection, the title and status line, and which actions are enabled.
#include "mainwindow.h"
#include "mainwindow_p.h"

#include <QAction>
#include <QTabBar>
#include <QFileInfo>
#include <QLabel>
#include <QStyle>
#include <QTabWidget>
#include <algorithm>
#include <diskwrangler/fs/dfs/dfsvolume.h>

using namespace Adfs;

// -------------------------------------------------------------------- tree

// Every pane: an ADFS disc's DOS Plus partition is followed to wherever $.DOS.DRIVE_C is now (as the window always
// has), then the kit shows or hides the tabs (paneShown, paneTitle) and makes the rows (rootLabel, decorateRow). With
// no disc the tab bar is hidden: the empty ADFS pane stays, as the place an image is dropped to open it.
void MainWindow::refresh() {
    m_doc.followDriveC();
    clearRowCache();
    DiscWindow::refresh();
    m_tabs->tabBar()->setVisible(m_doc.isOpen());
}


// After a change (Delete): an ADFS change can move or remove $.DOS.DRIVE_C, so every pane is made again; a DOS or DFS
// change only its own pane, the others left as they are (their selection and current row too), as always; a tape its own.
void MainWindow::refreshChanged(const QVector<int> &mounts) {
    bool all = mounts.isEmpty();
    for (int m : mounts) all = all || paneOf(m) == PaneAdfs || paneOf(m) < 0;
    if (all) { refresh(); return; }
    bool dos = false, dfs = false, tape = false, arc = false;
    for (int m : mounts) (paneOf(m) == PaneDos ? dos : paneOf(m) == PaneTape ? tape : paneOf(m) == PaneArc ? arc : dfs) = true;
    clearRowCache();
    if (dos) m_dosTree->refresh();
    if (dfs) m_dfsTree->refresh();
    if (tape) m_tapeTree->refresh();
    if (arc) m_arcTree->refresh();
    updateUi();
}


void MainWindow::refreshPane(DropTree *t) {
    clearRowCache();
    t->refresh();
    updateUi();
}

void MainWindow::clearRowCache() const {
    m_rowDir.clear();
    m_rowNext.clear();
    m_adfsDirs.clear();
    m_arcDirs.clear();
    m_dosDirs.clear();
    m_seenAdfs.clear();
    m_seenDos.clear();
}

int MainWindow::paneOf(int mount) const {
    if (mount < 0) return -1;
    if (mount == m_doc.adfsMount()) return PaneAdfs;
    if (mount == m_doc.dosMount()) return PaneDos;
    if (mount == m_doc.dfsMount(1)) return PaneDfs1;
    if (mount == m_doc.dfsMount(0)) return PaneDfs0;
    if (mount == m_doc.tapeMount()) return PaneTape;
    if (mount == m_doc.arcMount()) return PaneArc;
    return -1;
}

int MainWindow::mountOf(int pane) const {
    switch (pane) {
    case PaneAdfs: return m_doc.adfsMount();
    case PaneDos: return m_doc.dosMount();
    case PaneDfs1: return m_doc.dfsMount(1);
    case PaneTape: return m_doc.tapeMount();
    case PaneArc: return m_doc.arcMount();
    default: return m_doc.dfsMount(0);
    }
}

QString MainWindow::rootLabel(int mount) const {
    switch (paneOf(mount)) {
    case PaneAdfs: {
        Dir root;
        QString err;
        return m_img.readDir(RootSector, &root, &err) ? dw::rootLabel("$", root.title())
                                                      : dw::rootLabel("$", "unreadable root directory");
    }
    case PaneDos: return dw::rootLabel("C:\\", m_dos.label());
    case PaneDfs1: return dw::rootLabel("Drive 2", m_doc.dfs(1).title());
    case PaneDfs0: return dw::rootLabel("Drive 0", m_doc.dfs(0).title());
    case PaneTape: return dw::rootLabel("Tape", QFileInfo(m_doc.path()).fileName());
    case PaneArc: return dw::rootLabel("$", m_doc.arc().discName());
    }
    return QString();
}

// A deleted file's row (View > Show deleted files; only a DOS (FAT) volume has them): no file to this program's own
// code (the selection, drags, Rename and Properties pass it by), but its parent the directory it is in, so a drop or an
// import with it current goes where it would with a file of that directory current.
void MainWindow::decorateDeletedRow(QTreeWidgetItem *it, int mount, const dw::fs::Deleted &d) const {
    it->setData(0, RoleParent, m_rowDir.value(rowKey(mount, d.dir), 0));
    it->setData(0, RoleName, QString());
    it->setData(0, RoleIsDir, false);
    it->setData(0, RoleIsRoot, false);
    it->setData(0, RoleSector, 0);
    it->setIcon(0, style()->standardIcon(QStyle::SP_FileIcon));
}

// A row's cells, icon and this program's own roles (RoleParent ...: the tests and the drag code read them), from
// Acorn's own classes: the ADFS entry (its sector, load and exec, date stamp), the FAT entry (cluster, attributes,
// date) or the DFS catalogue entry (start sector). The kit makes a directory's rows in the volume's order, so the
// n-th row under a directory is the n-th entry of that directory as read here.
void MainWindow::decorateRow(QTreeWidgetItem *it, int mount, const dw::fs::Path &path, const dw::fs::Entry *entry) const {
    const int pane = paneOf(mount);
    QString err;
    if (!entry) {                                // a root row
        it->setData(0, RoleName, pane == PaneDos ? "\\" : "$");
        it->setData(0, RoleIsDir, true);
        it->setData(0, RoleIsRoot, true);
        if (pane == PaneAdfs) {
            it->setIcon(0, style()->standardIcon(QStyle::SP_DriveHDIcon));
            it->setData(0, RoleParent, 0);
            it->setData(0, RoleSector, RootSector);
            m_rowDir.insert(rowKey(mount, path), RootSector);
            m_seenAdfs.insert(RootSector);
        } else if (pane == PaneDos) {
            it->setIcon(0, style()->standardIcon(QStyle::SP_DriveHDIcon));
            it->setData(0, RoleParent, 0);
            it->setData(0, RoleSector, 0);
            m_rowDir.insert(rowKey(mount, path), 0);
        } else if (pane == PaneArc) {
            it->setIcon(0, style()->standardIcon(QStyle::SP_DriveFDIcon));
            it->setData(0, RoleParent, 0);
            it->setData(0, RoleSector, m_doc.arc().rootInd());
        } else if (pane == PaneTape) {
            it->setIcon(0, style()->standardIcon(QStyle::SP_DriveFDIcon));
            it->setData(0, RoleParent, 0);
            it->setData(0, RoleSector, 0);
        } else {
            const int side = pane == PaneDfs1 ? 1 : 0;
            it->setIcon(0, style()->standardIcon(QStyle::SP_DriveFDIcon));
            it->setData(0, RoleParent, side);
            it->setData(0, RoleSector, 0);
            it->setData(0, RoleSide, side);
        }
        return;
    }
    const QString parentKey = rowKey(mount, path.parent());
    const int pos = m_rowNext[parentKey]++;
    if (pane == PaneTape) {                      // the entry says it all: its label, attributes and any problem
        const bool file = entry->attrs.contains("load");
        it->setText(0, entry->shown());
        it->setText(1, entry->attrs.value("protected").toBool() ? "P" : "");
        if (file) {
            dw::setNumCell(it, 2, hex8(entry->attrs.value("load").toUInt()));
            dw::setNumCell(it, 3, hex8(entry->attrs.value("exec").toUInt()));
            dw::setNumCell(it, 5, QString::number(entry->attrs.value("blocks").toInt()));
        }
        dw::setNumCell(it, 4, QString::number(entry->size));
        it->setToolTip(4, QString("%1 bytes (&%2)").arg(entry->size).arg(entry->size, 0, 16));
        if (file) {
            it->setText(6, entry->problem);
        } else {
            it->setText(6, "can't be read as files");
            for (int c = 0; c < it->columnCount(); ++c) it->setForeground(c, Qt::gray);
        }
        if (!entry->problem.isEmpty() && file) it->setForeground(6, Qt::red);
        if (entry->attrs.value("protected").toBool()) it->setToolTip(1, "Protected: *RUN only (*LOAD and CHAIN say \"Locked\")");
        it->setIcon(0, style()->standardIcon(QStyle::SP_FileIcon));
        it->setData(0, RoleParent, 0);
        it->setData(0, RoleName, entry->name);   // the unique name: what a drag or a copy names it by
        it->setData(0, RoleIsDir, false);
        it->setData(0, RoleSector, pos);
        it->setData(0, RoleIsRoot, false);
        return;
    }
    if (pane == PaneArc) {                       // the directory's entry, read once for all its rows
        if (!m_arcDirs.contains(parentKey)) {
            Arc::Dir d;
            quint32 ind = 0;
            const auto *v = static_cast<const Arc::ArcVolume *>(m_doc.disc().volume(mount));
            if (v->dirInd(path.parent(), &ind, &err)) m_doc.arc().readDir(ind, &d, &err);
            m_arcDirs.insert(parentKey, d);
        }
        const Arc::Dir &d = m_arcDirs[parentKey];
        if (pos >= d.entries.size()) return;
        const Arc::Entry &e = d.entries[pos];
        QString a = e.isDir() ? "D" : "";        // the letters in RISC OS's order: L W R, then public w r
        if (e.has(Arc::Entry::L)) a += "L";
        if (e.has(Arc::Entry::W)) a += "W";
        if (e.has(Arc::Entry::R)) a += "R";
        if (e.has(Arc::Entry::PW)) a += "w";
        if (e.has(Arc::Entry::PR)) a += "r";
        it->setText(0, entry->name);
        it->setText(1, a);
        dw::setNumCell(it, 5, hex8(e.ind).mid(2));
        it->setToolTip(5, e.ind == 1 ? QString("An empty file: no space on the disc")
                                     : QString("Disc object %1, sector offset %2").arg(e.ind >> 8).arg(e.ind & 0xFF));
        it->setData(0, RoleParent, d.ind);
        it->setData(0, RoleName, entry->name);
        it->setData(0, RoleIsDir, e.isDir());
        it->setData(0, RoleSector, e.ind);
        it->setData(0, RoleIsRoot, false);
        it->setIcon(0, style()->standardIcon(e.isDir() ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
        if (!e.isDir()) {
            dw::setNumCell(it, 2, hex8(e.load));
            dw::setNumCell(it, 3, hex8(e.exec));
            dw::setNumCell(it, 4, QString::number(e.length));
            it->setToolTip(4, QString("%1 bytes (&%2)").arg(e.length).arg(e.length, 0, 16));
            if (e.hasStamp())
                it->setText(6, QString("%1   %2").arg(e.fileType(), 3, 16, QChar('0')).toUpper().arg(e.stamp().toString("yyyy-MM-dd hh:mm")));
        }
        return;
    }
    if (pane == PaneAdfs) {
        const quint32 dirSector = m_rowDir.value(parentKey, RootSector);
        if (!m_adfsDirs.contains(dirSector)) {
            Dir d;
            m_img.readDir(dirSector, &d, &err);
            m_adfsDirs.insert(dirSector, d);
        }
        const Dir &d = m_adfsDirs[dirSector];
        if (pos >= d.entries.size()) return;
        const Entry &e = d.entries[pos];
        QString nm = e.name();
        it->setText(0, nm.isEmpty() ? "<bad name>" : nm);
        it->setText(1, e.attrString());
        dw::setNumCell(it, 5, QString::number(e.sin));
        it->setData(0, RoleParent, dirSector);
        it->setData(0, RoleName, nm);
        it->setData(0, RoleIsDir, e.isDir());
        it->setData(0, RoleSector, e.sin);
        it->setData(0, RoleIsRoot, false);
        if (e.isDir()) {
            it->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
            m_rowDir.insert(rowKey(mount, path), e.sin);
        } else {
            it->setIcon(0, style()->standardIcon(QStyle::SP_FileIcon));
            dw::setNumCell(it, 2, hex8(e.load));
            dw::setNumCell(it, 3, hex8(e.exec));
            dw::setNumCell(it, 4, QString::number(e.length));
            it->setToolTip(4, QString("%1 bytes (&%2), %3 sectors").arg(e.length).arg(e.length, 0, 16).arg(sectorsFor(e.length)));
            if (e.hasStamp()) {
                QDateTime t = e.stamp();
                if (t.date().year() >= 1981 && t.date().year() <= 2100)   // else it's just an address like FFFF1900
                    it->setText(6, QString("%1   %2").arg(e.fileType(), 3, 16, QChar('0')).toUpper().arg(t.toString("yyyy-MM-dd hh:mm")));
            }
        }
    } else if (pane == PaneDos) {
        const quint32 dirCluster = m_rowDir.value(parentKey, 0);
        if (!m_dosDirs.contains(dirCluster)) {
            QVector<dw::fat::DEntry> v, l;
            m_dos.listDir(dirCluster, &v, &err);
            for (const dw::fat::DEntry &e : std::as_const(v)) if (e.name != "." && e.name != "..") l << e;   // as the volume lists them
            m_dosDirs.insert(dirCluster, l);
        }
        const QVector<dw::fat::DEntry> &l = m_dosDirs[dirCluster];
        if (pos >= l.size()) return;
        const dw::fat::DEntry &e = l[pos];
        it->setText(0, e.name);
        it->setText(1, e.attrString());
        dw::setNumCell(it, 3, QString::number(e.cluster));
        QDateTime w = e.when();
        if (w.isValid()) it->setText(4, w.toString("yyyy-MM-dd hh:mm"));
        it->setData(0, RoleParent, dirCluster);
        it->setData(0, RoleName, e.name);
        it->setData(0, RoleIsDir, e.isDir());
        it->setData(0, RoleSector, e.cluster);
        it->setData(0, RoleIsRoot, false);
        if (e.isDir()) {
            it->setIcon(0, style()->standardIcon(QStyle::SP_DirIcon));
            m_rowDir.insert(rowKey(mount, path), e.cluster);
        } else {
            it->setIcon(0, style()->standardIcon(QStyle::SP_FileIcon));
            dw::setNumCell(it, 2, QString::number(e.size));
        }
    } else {
        const int side = pane == PaneDfs1 ? 1 : 0;
        QChar dir;
        QString name;
        dw::dfs::splitName(entry->name, &dir, &name);
        const int i = m_doc.dfs(side).indexOf(dir, name);
        if (i < 0) return;
        const dw::dfs::File f = m_doc.dfs(side).files()[i];
        const bool atom = m_doc.dfs(side).atom();
        it->setText(0, dfsShown(side, f.dir, f.name));
        it->setText(1, f.locked ? "L" : "");
        auto addr = [atom](quint32 v) { return atom ? QString("%1").arg(v, 4, 16, QChar('0')).toUpper() : dw::dfs::addrText(v); };
        dw::setNumCell(it, 2, addr(f.load));
        dw::setNumCell(it, 3, addr(f.exec));
        dw::setNumCell(it, 4, QString::number(f.length));
        dw::setNumCell(it, 5, QString::number(f.start));
        it->setIcon(0, style()->standardIcon(QStyle::SP_FileIcon));
        it->setData(0, RoleParent, side);           // a drag's DragRef::parent: the side
        it->setData(0, RoleName, f.fullName());
        it->setData(0, RoleIsDir, false);
        it->setData(0, RoleSector, f.start);
        it->setData(0, RoleIsRoot, false);
        it->setData(0, RoleSide, side);
    }
}

// A directory that can't be read: red, with the reason as its tooltip
void MainWindow::listFailed(QTreeWidgetItem *row, int, const dw::fs::Path &, const QString &err) const {
    row->setToolTip(0, err);
    row->setForeground(0, Qt::red);
}

// A DFS catalogue is shown by directory letter, then name (ignoring case); ADFS and FAT in their own order
void MainWindow::orderRows(int mount, const dw::fs::Path &, QVector<dw::fs::Entry> *entries) const {
    const int pane = paneOf(mount);
    if (pane != PaneDfs0 && pane != PaneDfs1) return;
    std::stable_sort(entries->begin(), entries->end(), [](const dw::fs::Entry &a, const dw::fs::Entry &b) {
        QChar da, db;
        QString na, nb;
        dw::dfs::splitName(a.name, &da, &na);
        dw::dfs::splitName(b.name, &db, &nb);
        if (da.toUpper() != db.toUpper()) return da.toUpper() < db.toUpper();
        return na.toUpper() < nb.toUpper();
    });
}

// As the panes have always been made: ADFS to 64 levels, DOS to 32, a directory already shown (a loop on a damaged
// disc) left empty
bool MainWindow::listChildren(int mount, const dw::fs::Path &dir, int depth) const {
    const int pane = paneOf(mount);
    const quint32 at = m_rowDir.value(rowKey(mount, dir), 0);
    if (pane == PaneAdfs) {
        if (depth > 64 || m_seenAdfs.contains(at)) return false;
        m_seenAdfs.insert(at);
    } else if (pane == PaneDos) {
        if (depth > 32 || (at && m_seenDos.contains(at))) return false;
        if (at) m_seenDos.insert(at);
    }
    return true;
}

QVector<MainWindow::Sel> MainWindow::selectedObjects() const {
    QVector<Sel> v;
    const auto items = m_tree->selectedItems();
    for (QTreeWidgetItem *it : items) {
        if (it->data(0, RoleIsRoot).toBool()) continue;
        v.append({it->data(0, RoleParent).toUInt(), it->data(0, RoleName).toString(),
                  it->data(0, RoleIsDir).toBool(), it->data(0, RoleSector).toUInt(), it});
    }
    return v;
}

quint32 MainWindow::targetDirForItem(QTreeWidgetItem *it) const {
    if (!it) return RootSector;
    if (it->data(0, RoleIsDir).toBool()) return it->data(0, RoleSector).toUInt();
    return it->data(0, RoleParent).toUInt();
}

QString MainWindow::title() const {                // as CP/M Disk Wrangler: "<file> * - <program>"
    QString n = m_doc.isOpen() ? QFileInfo(m_doc.path()).fileName() : QString("no disc");
    bool changed = m_doc.isOpen() && (m_doc.dirty() || m_img.needsPadding());
    return n + (changed ? " *" : "") + " - Acorn Disk Wrangler";
}

// The pane in use's reason (the document's words): the DOS or DFS volume shown, else the image and the ADFS side
QString MainWindow::readOnlyReason() const {
    if (m_doc.isTape()) return m_doc.readOnlyWhy(m_doc.tapeMount());
    if (!m_img.isOpen()) return "no disc";
    if (arcActive()) return m_doc.readOnlyWhy(m_doc.arcMount());
    int ds = dfsSide();
    if (dosActive()) return m_doc.readOnlyWhy(m_doc.dosMount());
    if (ds >= 0) return m_doc.readOnlyWhy(m_doc.dfsMount(ds));
    return m_doc.readOnlyWhy(-1);
}

void MainWindow::updateActions() {
    const bool tape = tapeActive(), arc = arcActive();
    bool has = m_doc.isOpen(), ed = has && (tape ? paneEditable(PaneTape) : arc ? paneEditable(PaneArc) : m_img.editable());
    int ds = dfsSide();
    bool dosPane = dosActive();
    bool canEdit = tape ? paneEditable(PaneTape) : arc ? paneEditable(PaneArc) : dosPane ? dosEditable() : (ds >= 0 ? dfsEditable(ds) : (ed && m_img.isAdfs() && !m_img.adfsLocked()));
    QTreeWidget *ct = currentTree();
    bool changed = m_doc.dirty() || m_img.needsPadding();
    m_actSave->setEnabled(ed && changed);
    m_actRevert->setEnabled(ed && m_doc.dirty());
    m_actAddFiles->setEnabled(canEdit);
    m_actAddFolder->setEnabled(canEdit && !tape);    // a tape has no folders
    m_actNewDir->setEnabled(canEdit && ds < 0 && !tape);      // DFS and tapes have no directories
    m_actCheck->setEnabled(has);
    m_actExtract->setEnabled(has);
    bool sel = tape ? !m_tapeTree->selectedItems().isEmpty() : arc ? !m_arcTree->selectedItems().isEmpty()
                    : dosPane ? !dosSelected().isEmpty() : (ds >= 0 ? !dfsSelected().isEmpty() : !selectedObjects().isEmpty());
    m_actCopy->setEnabled(has && sel);
    m_actPaste->setEnabled(canEdit && clipboardUsable());
    m_actDelete->setEnabled(canEdit && sel);
    m_actProps->setEnabled(canEdit && sel);
    m_actView->setEnabled(has && sel);
    bool live = false;                           // a row that isn't a deleted file's (Show deleted files)
    const auto items = ct->selectedItems();
    for (QTreeWidgetItem *it : items) live = live || !dw::ui::VolumePane::rowOf(it).isDeleted();
    m_actRename->setEnabled(canEdit && live);
    m_actRenameVol->setEnabled(canEdit && !tape);
    m_actBootOpt->setEnabled(canEdit && !dosPane && !tape && !(ds >= 0 && m_doc.dfs(ds).atom()));   // the Atom has none
    const bool dfsDisc = has && !tape && m_doc.dfs(0).attached();
    // a disc with a file in the Atom's default directory (a space) has no DFS reading to go back to
    bool marked = false;
    for (int k = 0; k < 2; ++k)
        if (atomDisc() && m_doc.dfs(k).attached())
            for (const dw::dfs::File &f : m_doc.dfs(k).files()) marked = marked || f.dir == ' ';
    m_actReadAtom->setEnabled(dfsDisc && (atomDisc() ? !marked : !m_doc.dfs(0).watford()));
    m_actReadAtom->setChecked(atomDisc());
    const dw::device::SideOrder &sl = m_img.sideLayout();
    // ImageDisk, DSK: each track says where it is; an Archimedes floppy's image is always interleaved
    bool twoSides = has && sl.doubleSided() && m_img.isRawFile() && !arcActive();
    m_actReadIl->setEnabled(twoSides);
    m_actReadSeq->setEnabled(twoSides);
    m_actReadIl->setChecked(twoSides && !sl.sequential);
    m_actReadSeq->setChecked(twoSides && sl.sequential);
    m_actConvertSides->setEnabled(twoSides && ed);
    m_actConvertSides->setText(m_img.convertPending() ? "&Cancel the pending side order change"
                                                       : (sl.sequential ? "&Convert to interleaved..." : "&Convert to sequential..."));
}

// The same shape as CP/M Disk Wrangler's: what the disc is and its space, then anything unusual, " - " between.
QStringList MainWindow::statusVariants() const {
    if (!m_doc.isOpen()) return {"Open a disc image (File > Open), or drop one here."};
    if (m_doc.isTape()) {
        const Acorn::Cfs::Tape &t = m_doc.cfs()->tapeRead();
        int unread = 0;
        for (const Acorn::Cfs::Item &i : t.items) if (i.type == Acorn::Cfs::Item::Unrecognised) ++unread;
        QString s = QString("%1 - %2 file%3, %4 blocks").arg(m_doc.tape().kind() == dw::tape::Kind::Uef ? m_doc.info().description : QString("Tape"))
                        .arg(t.files()).arg(t.files() == 1 ? "" : "s").arg(t.blocks.size());
        if (unread) s += QString("  -  %1 stretch%2 of unrecognised data").arg(unread).arg(unread == 1 ? "" : "es");
        if (!readOnlyReason().isEmpty()) s += "  -  read-only: " + readOnlyReason();
        return {s};
    }
    if (arcActive()) {
        const Arc::Disc &a = m_doc.arc();
        QString s = QString("%1 - %2 free of %3 (largest block %4), boot %5")
                        .arg(m_doc.info().description, dw::fmtBytes(a.freeBytes()), dw::fmtBytes(a.size()), dw::fmtBytes(a.largestFree()),
                             Adfs::bootOptionName(a.bootOption()).mid(4));
        if (!readOnlyReason().isEmpty()) s += "  -  read-only: " + readOnlyReason();
        return {s};
    }
    int ds = dfsSide();
    bool dosPane = dosActive();
    QString s;
    auto files = [](int n) { return QString("%1 file%2").arg(n).arg(n == 1 ? "" : "s"); };
    if (dosPane) {
        s = QString("%1 - %2 free of %3").arg(m_tabs->tabText(m_tabs->currentIndex()),
                                              dw::fmtBytes(quint64(m_dos.freeClusters()) * m_dos.clusterBytes()),
                                              dw::fmtBytes(quint64(m_dos.totalClusters()) * m_dos.clusterBytes()));
    } else if (ds >= 0) {
        int n = m_doc.dfs(1).attached() ? 2 : 1;
        const bool atom = atomDisc();
        const QString what = atom ? "Atom DOS" : "DFS";
        s = n > 1 ? what + " (a disc on each side)" : what;
        for (int k = 0; k < n; ++k)
            s += QString(" - %1%2, %3 free of %4%5").arg(n > 1 ? QString("drive %1: ").arg(k * 2) : QString(),
                          (m_doc.dfs(k).watford() ? QString("62-file catalogue, ") : QString()) + files(m_doc.dfs(k).files().size()),
                          fmtSectors(m_doc.dfs(k).freeSectors()), fmtSectors(m_doc.dfs(k).sectors()),
                          atom ? QString() : ", boot " + Adfs::bootOptionName(m_doc.dfs(k).bootOption()).mid(4));
    } else if (m_img.isAdfs()) {
        s = QString("%1 - %2 free of %3 (largest block %4), boot %5")
                .arg(m_doc.info().description.isEmpty() ? QString("ADFS") : m_doc.info().description,
                     fmtSectors(m_img.freeSectors()), fmtSectors(m_img.totalSectors()), fmtSectors(m_img.largestFreeRun()),
                     Adfs::bootOptionName(m_img.bootOption()).mid(4));
    }
    const dw::device::SideOrder &sl = m_img.sideLayout();
    if (sl.doubleSided() && m_img.isRawFile()) {
        s += QString("  -  sides %1").arg(sl.sequential ? "sequential" : "interleaved");
        if (m_img.convertPending()) s += QString(", %1 when saved").arg(sl.sequential ? "interleaved" : "sequential");
        else if (!m_sidesHow.isEmpty()) s += " (" + m_sidesHow + ")";
    }
    QString ro = readOnlyReason();
    if (!ro.isEmpty()) s += "  -  read-only: " + ro;
    if (m_img.needsPadding()) s += "  -  the image file is short; it will be padded to full size when saved";
    return {s};
}

void MainWindow::presentStatus(const QStringList &variants) { m_status->setText(variants.value(0)); }

QTreeWidget *MainWindow::currentTree() const {
    if (tapeActive()) return m_tapeTree;
    if (arcActive()) return m_arcTree;
    if (dosActive()) return m_dosTree;
    if (dfsSide() >= 0) return m_dfsTree;
    return m_tree;
}
