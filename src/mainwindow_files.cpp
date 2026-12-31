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
// mainwindow_files.cpp - adding and dropping files, New directory, Delete and Extract.
#include "mainwindow.h"
#include <diskwrangler/app/appsettings.h>
#include "mainwindow_p.h"
#include "dragout.h"

#include <QAction>
#include <QApplication>
#include <QPushButton>
#include <QDataStream>
#include <QTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QStatusBar>
#include <QJsonArray>
#include <algorithm>
#include <functional>
#include <diskwrangler/fs/dfs/dfsvolume.h>
#include <diskwrangler/xfer/retrofiles.h>

using namespace Adfs;

// ------------------------------------------------------------------ importing

// Host files dropped on a pane of an open disc (an empty window opens them: the kit's openDropped, with .inf files
// left out, dropSkipsFile): disc images go to dropImages, the rest is imported where they were dropped.
void MainWindow::droppedOnDisc(dw::ui::VolumePane *pane, QTreeWidgetItem *target, const QStringList &paths) {
    if (pane == m_dosTree) { onDosDropped(paths, target); return; }
    if (pane == m_tapeTree) {                    // disc images open in their own windows; other files go on the end of the tape
        if (!dropImages(PaneTape, paths, [this](const QStringList &r) { tapeImportPaths(r); })) tapeImportPaths(paths);
        return;
    }
    if (pane == m_archiveTree) {                     // nothing can be added to an archive; disc images open as they do on a disc
        if (!dropImages(PaneZip, paths, [](const QStringList &) {}))
            QMessageBox::warning(this, "Read-only", "Nothing was added: " + readOnlyReason() + ".\n\nTo open a file, drop it "
                                                    "on the menu bar or the button bar.");
        return;
    }
    if (pane == m_arcTree) {                     // disc images open in their own windows; other files go in the directory
        const quint32 dir = arcTargetDir(target);
        if (!dropImages(PaneArc, paths, [this, dir](const QStringList &r) { arcImportPaths(r, dir); })) arcImportPaths(paths, dir);
        return;
    }
    if (pane == m_dfsTree) {
        int s = dfsTargetSide(target);
        if (!dropImages(s ? PaneDfs1 : PaneDfs0, paths, [this, s](const QStringList &r) { dfsImportPaths(s, r); }))
            dfsImportPaths(s, paths);
        return;
    }
    quint32 dir = targetDirForItem(target);
    if (!dropImages(PaneAdfs, paths, [this, dir](const QStringList &r) { importPaths(r, dir); })) importPaths(paths, dir);
}

bool MainWindow::dropSkipsFile(const QString &path) const {
    return QFileInfo(path).isDir() || path.endsWith(".inf", Qt::CaseInsensitive);
}

bool MainWindow::isHardDisc() const {
    return m_img.isOpen() && m_doc.info().kind == DiskInfo::Adfs && m_img.fullSize() > 655360;   // (never a tape)
}

MainWindow *MainWindow::openInNewWindow(const QString &path) {
    MainWindow *w = makeWindow<MainWindow>();
    if (w->openFile(path)) return w;
    w->close();
    return nullptr;
}

// Files dropped from the host on an open disc that are disc images (an empty window opens whatever is dropped on it:
// the kit's openDropped, as in CP/M Disk Wrangler). A window holding a floppy opens disc images in new windows and adds
// the other files as usual (CP/M Disk Wrangler adds them all). A hard disc may be where an image is meant to be kept,
// so it asks whether to open the images or copy them onto the disc as files. Returns true if it took the drop over; the
// work is queued, so no dialog or new window appears inside the drop handler. (Add files never opens images.)
bool MainWindow::dropImages(int pane, const QStringList &paths, std::function<void(const QStringList &)> importRest) {
    QStringList images, kinds;
    for (const QString &p : paths) {
        if (QFileInfo(p).isDir()) continue;
        DiskInfo i = detectDisk(p);
        // an archive dropped here goes on the disc as a file (owner, 30 Dec 2026); on the menu or button bar it opens
        if (i.kind != DiskInfo::Unknown && !i.isArchive()) { images << p; kinds << i.description; }
    }
    if (images.isEmpty()) return false;
    QTimer::singleShot(0, this, [this, pane, paths, images, kinds, importRest] {
        bool copy = false;
        if (isHardDisc() && paneEditable(pane)) {
            QString text = images.size() == 1
                ? QString("'%1' is a disc image (%2).\n\nOpen it in its own window, or copy it onto this hard disc "
                          "as a file?").arg(QFileInfo(images[0]).fileName(), kinds[0])
                : QString("%1 of the dropped files are disc images.\n\nOpen them in their own windows, or copy them "
                          "onto this hard disc as files?").arg(images.size());
            QMessageBox box(QMessageBox::Question, "Disc image dropped", text, QMessageBox::NoButton, this);
            QPushButton *open = box.addButton(images.size() == 1 ? "Open it" : "Open them", QMessageBox::AcceptRole);
            QPushButton *onto = box.addButton("Copy onto this disc", QMessageBox::ActionRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(open);
            box.exec();
            if (box.clickedButton() == onto) copy = true;
            else if (box.clickedButton() != open) return;
        }
        QStringList rest;
        for (const QString &p : paths)
            if (copy || !images.contains(p)) rest << p;
        if (!rest.isEmpty()) importRest(rest);
        if (copy) return;
        int opened = 0;
        for (const QString &p : images)
            if (openInNewWindow(p)) ++opened;
        if (rest.isEmpty()) statusBar()->showMessage(QString("Opened %1 disc image(s) in new windows.").arg(opened), 10000);
    });
    return true;
}

void MainWindow::addFilesDialog() {
    AppSettings s;
    QStringList f = QFileDialog::getOpenFileNames(this, "Add files to the image", s.value("addDir").toString());
    if (f.isEmpty()) return;
    s.setValue("addDir", QFileInfo(f.first()).absolutePath());
    if (tapeActive()) tapeImportPaths(f);
    else if (arcActive()) arcImportPaths(f, arcTargetDir(m_arcTree->currentItem()));
    else if (dfsSide() >= 0) dfsImportPaths(dfsSide(), f);
    else if (dosActive()) dosImportPaths(f, dosTargetDir(m_dosTree->currentItem()));
    else importPaths(f, targetDirForItem(m_tree->currentItem()));
}

void MainWindow::addFolderDialog() {
    AppSettings s;
    QString d = QFileDialog::getExistingDirectory(this, "Add folder to the image", s.value("addDir").toString());
    if (d.isEmpty()) return;
    s.setValue("addDir", d);
    if (dfsSide() >= 0) dfsImportPaths(dfsSide(), {d});
    else if (arcActive()) arcImportPaths({d}, arcTargetDir(m_arcTree->currentItem()));
    else if (dosActive()) dosImportPaths({d}, dosTargetDir(m_dosTree->currentItem()));
    else importPaths({d}, targetDirForItem(m_tree->currentItem()));
}

// Add files, Add folder, host files dropped or pasted on the ADFS pane: read by the core's one host reader with this
// program's .inf rule (acornHostRead, as acorndw put reads them), then the kit's import session (importAll).
void MainWindow::importPaths(const QStringList &paths, quint32 dir) {
    if (!m_doc.isOpen()) {
        if (!paths.isEmpty()) openFile(paths.first());
        return;
    }
    if (!m_img.editable()) {
        QMessageBox::warning(this, "Read-only", "This image is read-only, so nothing can be added.");
        return;
    }
    hostImport(PaneAdfs, dir, paths, m_optReadInf->isChecked());
}

// Files from the computer onto a tape: added at its end, saved as the MOS saves them (the volume's placeIncoming and
// fromRetro: a .inf's name and addresses, its access 04 as the protected flag).
void MainWindow::tapeImportPaths(const QStringList &paths) {
    if (!paneEditable(PaneTape)) {
        QMessageBox::warning(this, "Read-only", "This tape is read-only, so nothing can be added: " + readOnlyReason() + ".");
        return;
    }
    hostImport(PaneTape, 0, paths, m_optReadInf->isChecked());
}

// Files from the computer onto an Archimedes floppy (ADFS D, E, F), into the directory dir (its disc address)
void MainWindow::arcImportPaths(const QStringList &paths, quint32 dir) {
    if (!paneEditable(PaneArc)) {
        QMessageBox::warning(this, "Read-only", "This disc is read-only, so nothing can be added: " + readOnlyReason() + ".");
        return;
    }
    hostImport(PaneArc, dir, paths, m_optReadInf->isChecked());
}

// Rows of the tape dragged within it: moved, in their tape order, to just before the row dropped on (after the last
// row: to the end), in one transaction. The tape's other files keep their own chunks.
void MainWindow::moveTapeRows(const QStringList &names, const QString &before) {
    if (!paneEditable(PaneTape)) { message("Move", "This tape is read-only: " + readOnlyReason() + "."); return; }
    const int mount = m_doc.tapeMount();
    QVector<dw::fs::Path> nodes;
    for (const QString &n : names) nodes << dw::fs::Path({n});
    QString err;
    const bool ok = m_doc.disc().transact([&](QString *e) {
        return m_doc.cfs()->move(nodes, before.isEmpty() ? dw::fs::Path() : dw::fs::Path({before}), e);
    }, &err);
    if (!ok) { message("Move", err); return; }
    refreshChanged({mount});
    updateUi();
}

bool MainWindow::tapeRowsFromHere(const QByteArray &payload) const {
    QDataStream ds(payload);
    quint64 win = 0;
    qint32 srcPane = 0;
    ds >> win >> srcPane;
    return ds.status() == QDataStream::Ok && win == id() && srcPane == PaneTape;
}

// ----------------------------------------------------------- new / delete / props

// The path a row stands for as a target (the window kit's row): a directory or root itself, a file's directory
static dw::fs::Path targetPath(QTreeWidgetItem *it) {
    const dw::ui::PaneRow r = dw::ui::VolumePane::rowOf(it);
    if (!r.valid() || r.root) return dw::fs::Path();
    return r.isFile() ? r.path.parent() : r.path;
}

// New directory, on the window kit's pattern for a change: Volume::mkdir inside one Disc::transact, then refresh
void MainWindow::newDirectory() {
    if (dfsSide() >= 0) { statusBar()->showMessage(atomDisc() ? "Atom discs have no directories." : "DFS discs have no directories.", 4000); return; }
    bool ok = false;
    QString n = QInputDialog::getText(this, "New directory", "Name (max 10 characters):", QLineEdit::Normal, "", &ok);
    if (!ok || n.isEmpty()) return;
    const bool dos = dosActive(), arc = arcActive();
    const int mount = dos ? m_doc.dosMount() : arc ? m_doc.arcMount() : m_doc.adfsMount();
    const dw::fs::Path dir = targetPath((dos ? m_dosTree : arc ? m_arcTree : m_tree)->currentItem());
    QString err;
    if (!m_doc.disc().transact([&](QString *e) {
            dw::fs::Volume *v = m_doc.disc().volume(mount);
            if (!v) { *e = "no such volume"; return false; }
            return v->mkdir(dir, n.trimmed(), e);
        }, &err)) {
        QMessageBox::warning(this, "Cannot create directory", err);
        return;
    }
    if (dos) refreshPane(m_dosTree); else refresh();
    updateUi();
}

void MainWindow::countTree(quint32 dirSector, int &files, int &dirs, int &locked, int depth) const {
    if (depth > 64) return;
    Dir d;
    QString err;
    if (!m_img.readDir(dirSector, &d, &err)) return;
    for (const Entry &e : std::as_const(d.entries)) {
        if (e.flag(Entry::L)) ++locked;
        if (e.isDir()) { ++dirs; countTree(e.sin, files, dirs, locked, depth + 1); }
        else ++files;
    }
}

// Delete, on the window kit's pattern (deleteSelected): what the pane in use has selected - rows inside a selected
// directory go with it - each removed in its own transaction (a directory with what is in it), the failures listed.
QVector<dw::ui::DiscWindow::Item> MainWindow::deleteItems() const {
    QVector<Item> v;
    const int ds = dfsSide();
    QList<QTreeWidgetItem *> rows;
    if (tapeActive()) {
        const auto items = m_tapeTree->selectedItems();
        // last on the tape first: removing a file never renames one before it (the second GAME is "GAME (2)" only
        // while the first is there)
        for (QTreeWidgetItem *it : items) if (!it->data(0, RoleIsRoot).toBool()) rows << it;
        std::sort(rows.begin(), rows.end(), [](QTreeWidgetItem *a, QTreeWidgetItem *b) {
            const QTreeWidgetItem *pa = a->parent(), *pb = b->parent();
            const int ia = pa ? pa->indexOfChild(a) : a->treeWidget()->indexOfTopLevelItem(a);
            const int ib = pb ? pb->indexOfChild(b) : b->treeWidget()->indexOfTopLevelItem(b);
            return ia > ib;
        });
    } else if (ds >= 0) {
        const auto files = dfsSelected();
        for (const FSel &s : files) rows << s.item;
    } else {
        const bool dos = dosActive();
        QList<QTreeWidgetItem *> sel;
        if (arcActive()) {
            const auto items = m_arcTree->selectedItems();
            for (QTreeWidgetItem *it : items) if (!it->data(0, RoleIsRoot).toBool()) sel << it;
        } else if (dos) {
            const auto files = dosSelected();
            for (const DSel &s : files) sel << s.item;
        } else {
            const auto objects = selectedObjects();
            for (const Sel &s : objects) sel << s.item;
        }
        for (QTreeWidgetItem *it : std::as_const(sel)) {           // skip items whose ancestor is also being deleted
            bool covered = false;
            for (QTreeWidgetItem *p = it->parent(); p; p = p->parent())
                if (p->isSelected()) { covered = true; break; }
            if (!covered) rows << it;
        }
    }
    for (QTreeWidgetItem *it : std::as_const(rows)) {
        const dw::ui::PaneRow r = dw::ui::VolumePane::rowOf(it);
        if (r.valid() && !r.root && !r.isDeleted()) v << Item(r.mount, r.path);
    }
    return v;
}

// ----- the question before Delete, for each kind of pane

QString MainWindow::deleteTapeQuestion(const QVector<Item> &items) const {
    int prot = 0;
    for (const Item &i : items) {
        dw::fs::Entry e;
        QString err;
        if (m_doc.cfs()->stat(i.path, &e, &err) && e.attrs.value("protected").toBool()) ++prot;
    }
    QString msg = QString("Delete %1 file(s) from the tape?").arg(items.size());
    if (prot) msg += QString("\n\n%1 of these are protected.").arg(prot);
    return msg;
}

QString MainWindow::deleteDfsQuestion(const QVector<Item> &items) const {
    int locked = 0;
    QSet<int> sides;
    for (const Item &i : items) {
        const int side = paneOf(i.mount) == PaneDfs1 ? 1 : 0;
        sides << side;
        QChar d;
        QString n;
        dw::dfs::splitName(i.path.name(), &d, &n);
        const int x = m_doc.dfs(side).indexOf(d, n);
        if (x >= 0 && m_doc.dfs(side).files()[x].locked) ++locked;
    }
    const int first = items.isEmpty() || paneOf(items[0].mount) != PaneDfs1 ? 0 : 1;
    const QString from = sides.size() > 1 ? QString("both sides") : m_doc.dfsDriveName(first);
    QString msg = QString("Delete %1 file(s) from %2?").arg(items.size()).arg(from);
    if (locked) msg += QString("\n\n%1 of these are LOCKED.").arg(locked);
    return msg;
}

// ADFS D, E, F: counted through the volume.
QString MainWindow::deleteArcQuestion(const QVector<Item> &items) const {
    int files = 0, dirs = 0, locked = 0;
    const dw::fs::Volume *v = m_doc.disc().volume(m_doc.arcMount());
    using Counter = std::function<void(const dw::fs::Path &, const dw::fs::Entry &, int)>;
    const Counter count = [&](const dw::fs::Path &p, const dw::fs::Entry &e, int depth) {
        if (e.attrs.value("locked").toBool()) ++locked;
        if (!e.isDir()) { ++files; return; }
        ++dirs;
        QVector<dw::fs::Entry> kids;
        QString err;
        if (depth < 64 && v && v->list(p, &kids, &err))
            for (const dw::fs::Entry &k : std::as_const(kids)) count(p.child(k.name), k, depth + 1);
    };
    for (const Item &i : items) {
        dw::fs::Entry e;
        QString err;
        if (v && v->stat(i.path, &e, &err)) count(i.path, e, 0);
    }
    QString msg = QString("Delete %1 file(s) and %2 director%3?").arg(files).arg(dirs).arg(dirs == 1 ? "y" : "ies");
    if (locked) msg += QString("\n\n%1 of these are LOCKED.").arg(locked);
    return msg;
}

// ADFS and DOS: counted from the rows and the directories they stand for.
QString MainWindow::deleteTreeQuestion(const QVector<Item> &items, bool dos) const {
    const DropTree *t = dos ? m_dosTree : m_tree;
    int files = 0, dirs = 0, flagged = 0;
    for (const Item &i : items) {
        const QTreeWidgetItem *it = t->findRow(i.mount, i.path);
        if (!it) continue;
        if (it->data(0, RoleIsDir).toBool()) {
            const quint32 at = it->data(0, RoleSector).toUInt();
            ++dirs;
            if (dos) dosCount(at, files, dirs, flagged, 0);
            else countTree(at, files, dirs, flagged, 0);
        } else {
            ++files;
        }
        if (it->text(1).contains(dos ? 'R' : 'L')) ++flagged;
    }
    QString msg = QString(dos ? "Delete %1 file(s) and %2 director%3 from the DOS partition?"
                              : "Delete %1 file(s) and %2 director%3?")
                      .arg(files).arg(dirs).arg(dirs == 1 ? "y" : "ies");
    if (flagged)
        msg += QString(dos ? "\n\n%1 of these are marked read-only." : "\n\n%1 of these are LOCKED.").arg(flagged);
    return msg;
}

bool MainWindow::confirmDelete(const QVector<Item> &items) {
    const QString msg = tapeActive()     ? deleteTapeQuestion(items)
                        : dfsSide() >= 0 ? deleteDfsQuestion(items)
                        : arcActive()    ? deleteArcQuestion(items)
                                         : deleteTreeQuestion(items, dosActive());
    if (autoAnswer) return true;
    return QMessageBox::question(this, "Delete", msg, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) ==
           QMessageBox::Yes;
}

QString MainWindow::deleteItemError(const Item &item, const QString &err) const {
    const int pane = paneOf(item.mount);
    if ((pane == PaneDfs0 || pane == PaneDfs1) && !writable(item.mount))
        return pathShown(item.mount, item.path) + ": this side is read-only";
    return pathShown(item.mount, item.path) + ": " + err;
}

// Properties, on the kit's pattern (5f): the selection is the rows of the pane in use, the dialogs are this program's
// ------------------------------------------------------------------ extracting

std::shared_ptr<dw::xfer::HostPolicy> MainWindow::hostPolicy(const QVector<dw::TransferItem> &) const {
    return std::make_shared<RetroFiles::AcornPolicy>(extractNames());
}

static void noDates(QVector<dw::TransferItem> *items) {   // Extract has never set the files' dates (a drag does)
    for (dw::TransferItem &t : *items) {
        t.when = QDateTime();
        noDates(&t.kids);
    }
}

// What Extract takes: the selection of the pane in use, or with nothing selected, all of it: the root of ADFS or DOS,
// the side in use of DFS. False (err): the root can't be listed.
bool MainWindow::itemsToExtract(QVector<Item> *items, QString *err) {
    const int ds = dfsSide();
    if (ds >= 0) {
        const QVector<FSel> sel = dfsSelected();
        if (sel.isEmpty())
            for (const dw::dfs::File &f : m_doc.dfs(ds).files())
                *items << Item(m_doc.dfsMount(ds), dw::fs::Path({f.fullName()}));
        for (const FSel &x : sel)
            if (m_doc.dfs(x.side).indexOf(x.dir, x.name) >= 0)
                *items << Item(m_doc.dfsMount(x.side), dw::fs::Path({x.item->data(0, RoleName).toString()}));
        return true;
    }
    const bool dos = dosActive(), tape = tapeActive(), arc = arcActive(), archive = archiveActive();
    QList<QTreeWidgetItem *> rows;
    if (tape || arc || archive) {
        const auto chosen = currentTree()->selectedItems();
        for (QTreeWidgetItem *it : chosen) if (!it->data(0, RoleIsRoot).toBool()) rows << it;
    } else if (dos) {
        const auto files = dosSelected();
        for (const DSel &x : files) rows << x.item;
    } else {
        const auto objects = selectedObjects();
        for (const Sel &x : objects) rows << x.item;
    }
    if (rows.isEmpty()) {
        const int mount = archive ? m_doc.archiveMount() : tape ? m_doc.tapeMount() : arc ? m_doc.arcMount() : dos ? m_doc.dosMount() : m_doc.adfsMount();
        QVector<dw::fs::Entry> root;
        const dw::fs::Volume *v = m_doc.disc().volume(mount);
        if (!v || !v->list(dw::fs::Path(), &root, err)) return false;
        for (const dw::fs::Entry &e : std::as_const(root)) *items << Item(mount, dw::fs::Path({e.name}));
    }
    for (QTreeWidgetItem *it : std::as_const(rows)) {
        const dw::ui::PaneRow r = dw::ui::VolumePane::rowOf(it);
        if (r.valid() && !r.root && !r.isDeleted()) *items << Item(r.mount, r.path);
    }
    return true;
}

// The folder of that name at the top of items, made if it isn't there.
static dw::TransferItem &folderIn(QVector<dw::TransferItem> *items, const QString &name) {
    for (dw::TransferItem &t : *items) if (t.isDir && t.name == name) return t;
    dw::TransferItem d;
    d.name = name;
    d.isDir = true;
    items->append(d);
    return items->last();
}

// The items read, a directory with what is in it. DFS files from both sides go into a folder per side ("Drive 0",
// "Drive 2").
QVector<dw::TransferItem> MainWindow::readToExtract(const QVector<Item> &items, QStringList *errors) const {
    QVector<dw::TransferItem> out;
    bool both = false;
    for (const Item &i : items) both = both || i.mount != items[0].mount;
    for (const Item &i : items) {
        QVector<dw::TransferItem> one;
        QString err;
        if (!exportItems({i}, &one, &err, errors)) {
            *errors << QString("%1: %2").arg(pathShown(i.mount, i.path), err);
            continue;
        }
        noDates(&one);
        if (both) folderIn(&out, QString("Drive %1").arg(paneOf(i.mount) == PaneDfs1 ? 2 : 0)).kids << one;
        else out << one;
    }
    return out;
}

// Extract, on the window kit's pattern for copying out: the items (itemsToExtract) are written by this program's host
// policy (RetroFiles::AcornPolicy: host-safe names, DFS NAME or D.NAME, a .inf beside every ADFS and DFS file when
// Write .inf is on). A deleted file is extracted when it is all that is selected (the kit's extractOneDeleted).
void MainWindow::extractSelected() {
    if (!m_doc.isOpen() || extractOneDeleted(false)) return;
    const bool dfs = dfsSide() >= 0;
    AppSettings s;
    const QString what = dfs ? (atomDisc() ? " Atom files" : " DFS files") : dosActive() ? " DOS files" : "";
    const QString title = "Extract" + what + " to folder";
    const QString dest = QFileDialog::getExistingDirectory(this, title, s.value("extractDir").toString());
    if (dest.isEmpty()) return;
    s.setValue("extractDir", dest);

    QVector<Item> items;
    QString err;
    if (!itemsToExtract(&items, &err)) { QMessageBox::warning(this, "Extract", err); return; }
    QStringList errors;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QVector<dw::TransferItem> out = readToExtract(items, &errors);
    QApplication::restoreOverrideCursor();
    const std::shared_ptr<dw::xfer::HostPolicy> policy = hostPolicy(out);
    dw::xfer::HostPlan plan(out, dest, *policy);
    if (!confirmOverwrite(plan)) return;
    QJsonArray json;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    plan.write(nullptr, &json, &errors);
    QApplication::restoreOverrideCursor();
    if (!errors.isEmpty()) { QMessageBox::warning(this, "Extract", errors.join("\n")); return; }
    const QString done = dfs ? "Extracted %1 file(s) to %2" : "Extracted %1 item(s) to %2";
    statusBar()->showMessage(done.arg(items.size()).arg(dest), 6000);
}
