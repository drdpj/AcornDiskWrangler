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
#include "mainwindow.h"
#include <diskwrangler/app/appsettings.h>
#include <diskwrangler/ui/buttonbar.h>
#include <diskwrangler/ui/licences.h>
#include "mainwindow_p.h"
#include "dragout.h"
#include <QPointer>

#include <QAction>
#include <QApplication>
#include <QActionGroup>
#include <QCheckBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDataStream>
#include <QTabBar>
#include <QTimer>
#include <QDialogButtonBox>
#include <QCursor>
#include <QDrag>
#include <QDragMoveEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <diskwrangler/xfer/retrofiles.h>

using namespace Adfs;


// ===================================================================== DropTree

DropTree::DropTree(QWidget *parent) : dw::ui::VolumePane(parent) {
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);
    setDropIndicatorShown(false);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::CopyAction);
}

QStringList DropTree::mimeTypes() const { return QStringList() << DW_MIME_ITEMS; }

// Our own drag, rather than QAbstractItemView's, so that we know whether the drop was accepted: on Windows the files
// may already have been written while the drag passed over another program, and a drag that then comes back and is
// let go of here (or anywhere it isn't accepted) must not report "dragged out".
void DropTree::startDrag(Qt::DropActions) {
    QList<QTreeWidgetItem *> items = selectedItems();
    QMimeData *data = makeMime(items);
    if (!data) return;
    auto *drag = new QDrag(this);
    drag->setMimeData(data);
    if (QTreeWidgetItem *first = currentItem() && currentItem()->isSelected() ? currentItem() : items.value(0)) {
        QRect r = visualItemRect(first).intersected(viewport()->rect());
        if (r.isValid()) {                       // a picture of the row being dragged, as Qt's own drag shows
            r.setWidth(qMin(r.width(), columnWidth(0)));
            drag->setPixmap(viewport()->grab(r));
            drag->setHotSpot(viewport()->mapFromGlobal(QCursor::pos()) - r.topLeft());
        }
    }
    // Copy only; reports dragOutFinished or dragOutNothing. Don't delete the drag: on X11 the drop target fetches the
    // files after exec() returns, and Qt deletes the drag itself when that is over (QAbstractItemView doesn't delete
    // its drags either). It is a child of this tree, so it goes at the latest when the window closes.
    execDragOut(drag);
}

QVector<DragRef> DropTree::refsFor(const QList<QTreeWidgetItem *> &items) const {
    QVector<DragRef> refs;
    for (QTreeWidgetItem *it : items) {
        if (it->data(0, RoleIsRoot).toBool() || rowOf(it).isDeleted()) continue;     // a deleted file: nothing to copy
        bool covered = false;                     // a child of a selected directory is copied with it
        for (QTreeWidgetItem *p = it->parent(); p; p = p->parent())
            if (!p->data(0, RoleIsRoot).toBool() && items.contains(p)) { covered = true; break; }
        if (covered) continue;
        DragRef r;
        r.parent = it->data(0, RoleParent).toUInt();      // a DFS row: its side
        r.name = it->data(0, RoleName).toString();
        r.isDir = it->data(0, RoleIsDir).toBool();
        const dw::ui::PaneRow row = rowOf(it);          // where the kit knows the row
        r.mount = row.mount;
        r.path = row.path;
        refs << r;
    }
    return refs;
}

QMimeData *DropTree::makeMime(const QList<QTreeWidgetItem *> &items) const {
    QVector<DragRef> refs = refsFor(items);
    if (refs.isEmpty()) return nullptr;
    QByteArray payload;
    QDataStream ds(&payload, QIODevice::WriteOnly);
    ds << quint64(sourceWindow()) << qint32(sourcePane()) << qint32(refs.size());
    for (const DragRef &r : std::as_const(refs)) ds << quint32(r.parent) << r.name << r.isDir;
    // the files themselves, for the host or another program: exported from the window when (if) they're asked for
    QPointer<MainWindow> win = MainWindow::byId(sourceWindow());
    int pane = sourcePane();
    dw::DragOutMime::Exporter exporter = [win, pane, refs](QVector<dw::TransferItem> *out, QString *err) {
        if (!win) { *err = "the disc's window was closed during the drag"; return false; }
        return win->exportRefs(pane, refs, out, err);
    };
    auto *m = new dw::DragOutMime(exporter, RetroFiles::dragSpec(win ? win->extractNames() : RetroFiles::HostNames::Plain,
                                  win ? QFileInfo(win->document()->path()).fileName() : QString(), pane));
    m->setData(DW_MIME_ITEMS, payload);
    m->setData(DW_MIME_SOURCE, sourceTag());
    return m;
}

// What a tree takes (the kit sorts the drop): items from another tree, or within the DFS tree from one side to the
// other; retro-files JSON and files, but an empty window wants a drop's files (it opens them: an image dragged out of
// another window).
dw::ui::VolumePane::DropRules DropTree::dropRules() const {
    DropRules r;
    MainWindow *w = MainWindow::byId(sourceWindow());
    r.fromItself = w && (((sourcePane() == PaneDfs0 || sourcePane() == PaneDfs1) && w->document()->dfs(0).attached() &&
                          w->document()->dfs(1).attached()) ||
                         (sourcePane() == PaneTape && w->paneEditable(PaneTape)));    // rows moved within a tape
    r.filesNotJson = w && !w->document()->isOpen();
    return r;
}

void DropTree::dragMoveEvent(QDragMoveEvent *e) {
    if (!acceptable(e->mimeData())) return;
    e->acceptProposedAction();
    QTreeWidgetItem *it = itemAt(dropPos(e));     // highlight where the drop will land
    if (it && it != currentItem()) setCurrentItem(it);
}


// ================================================================== MainWindow

MainWindow *MainWindow::byId(quint64 id) { return qobject_cast<MainWindow *>(DiscWindow::byId(id)); }

MainWindow::~MainWindow() = default;

dw::app::AppInfo MainWindow::appInfo() const {
    dw::app::AppInfo a;
    a.name = "Acorn Disk Wrangler";
    a.id = "acorndiskwrangler";
    a.version = QApplication::applicationVersion();
    a.organisation = "acorndiskwrangler";
    a.releases = dw::fs::acornDiskWrangler().releases;
    a.handsTo = {dw::fs::cpmDiskWrangler()};
    return a;
}

// The standard actions' texts, keys and button-bar texts, exactly as this window has always had them.
dw::ui::DiscWindow::ActionSpec MainWindow::actionSpec(Act a) const {
    auto key = [](QKeySequence::StandardKey k) { return QList<QKeySequence>{QKeySequence(k)}; };
    switch (a) {
    case Act::NewWindow: return {"New &window", {QKeySequence("Ctrl+Shift+N")}, QString(), QString()};
    case Act::NewImage: return {"&New disc image...", key(QKeySequence::New), QString(), QString()};
    case Act::Open: return {"&Open...", key(QKeySequence::Open), QString(), QString()};
    case Act::Save: return {"&Save", key(QKeySequence::Save), QString(), QString()};
    case Act::SaveAs: return {"Save &as...", {QKeySequence("Ctrl+Shift+S")}, QString(), QString()};
    case Act::Revert: return {"&Revert", {}, QString(), QString()};
    case Act::Close: return {"&Close", key(QKeySequence::Close), QString(), QString()};
    case Act::Quit: return {"&Quit", key(QKeySequence::Quit), QString(), QString()};
    case Act::View: return {"&View (text / hex / BASIC)", {QKeySequence("F3")}, "View", QString()};
    case Act::Extract: return {"E&xtract to folder...", {QKeySequence("Ctrl+E")}, "Extract", QString()};
    case Act::AddFiles: return {"&Add files...", {QKeySequence("Ctrl+Shift+F")}, "Add files", QString()};
    case Act::AddFolder: return {"Add f&older...", {QKeySequence("Ctrl+Shift+D")}, "Add folder", QString()};
    case Act::Copy: return {"&Copy", QKeySequence::keyBindings(QKeySequence::Copy), QString(), QString()};     // the platform's own keys
    case Act::Paste: return {"&Paste", QKeySequence::keyBindings(QKeySequence::Paste), QString(), QString()};
    case Act::Rename: return {"Re&name...", {QKeySequence("F2")}, "Rename", QString()};
    case Act::Properties: return {"P&roperties / attributes...", {QKeySequence("Alt+Return")}, "Properties", QString()};
    case Act::Delete: return {"&Delete", dw::deleteKeys(), "Delete", QString()};
    case Act::Undelete: return {"&Undelete...", {}, QString(), "Restore the deleted file chosen (View > Show deleted files; DOS discs)"};
    case Act::ShowDeleted: return {"Show &deleted files", {}, QString(),
                                   "List the deleted files a DOS (FAT) disc's directories still hold, greyed, and whether each can be undeleted"};
    // where it works, said wherever the action shows (button, menu, status bar): DFS discs have no directories
    case Act::NewDirectory: return {"New &directory...", {QKeySequence("F7")}, "New dir",
                                    "New directory - on ADFS and DOS (FAT) discs; DFS discs have no directories"};
    case Act::DiscMap: return {"Disc &map...", {}, QString(), "What every sector of the disc holds"};
    case Act::ClearUnused: return {"Clear &unused space...", {}, QString(),
                                   "Fill the sectors no file uses, and erase what deleted files left in the directories"};
    }
    return {};
}

// The ADFS pane is made inside the window and the others on their own, as they always were: the order of the window's
// keyboard focus (which pane has it when the window opens) follows it.
dw::ui::VolumePane *MainWindow::createPane(const QString &group) {
    auto *t = new DropTree(group == "ADFS" ? this : nullptr);
    t->setDragSource(id(), group == "ADFS" ? PaneAdfs : group == "DOS" ? PaneDos : group == "Tape" ? PaneTape : group == "Arc" ? PaneArc : PaneDfs0);
    return t;
}

// Column layouts. Shared columns use the same sample text in every pane so ADFS, DFS and DOS windows line up; DOS
// keeps the ADFS order: numbers, then the date. ADFS and DOS are rebuilt from nothing at every refresh, as they always
// have been (the root open, nothing selected); the DFS pane keeps its selection, current row and closed sides.
dw::ui::PaneLayout MainWindow::paneLayout(const QString &group) const {
    const dw::ui::PaneColumn name{"Name", "", false}, attr{"Attr", "DLWRE", false},
        load{"Load", "FFFFFFFF", true}, exec{"Exec", "FFFFFFFF", true}, length{"Length", "999999999", true},
        sector{"Sector", "9999999", true}, typeDate{"Type / date", "FFF   2026-12-31 23:59", false},
        size{"Size", "999999999", true}, cluster{"Cluster", "9999999", true},
        modified{"Modified", "FFF   2026-12-31 23:59", false},
        blocks{"Blocks", "9999", true}, problem{"Problem", "block 99 header CRC", false},
        address{"Address", "FFFFFF", true};
    dw::ui::PaneLayout l;
    l.expand = dw::ui::PaneLayout::ExpandRoots;
    if (group == "ADFS") l.columns = {name, attr, load, exec, length, sector, typeDate};
    else if (group == "DOS") l.columns = {name, attr, size, cluster, modified};
    else if (group == "Tape") l.columns = {name, attr, load, exec, length, blocks, problem};   // in tape order, never sorted
    else if (group == "Arc") l.columns = {name, attr, load, exec, length, address, typeDate};  // address: the disc address
    else l.columns = {name, attr, load, exec, length, sector};       // both sides of a DFS disc, one root row each
    if (group == "DFS") {
        l.keepCurrent = true;
    } else {
        l.keepSelection = false;
        l.rootsAlwaysOpen = true;
    }
    return l;
}

QString MainWindow::paneTitle(const QString &group) const {
    if (group == "ADFS") return m_img.adfsLocked() ? "ADFS (read-only)" : "ADFS";
    if (group == "DFS") return atomDisc() ? "Atom DOS" : "DFS";
    if (group == "Tape") return "Tape";
    if (group == "Arc") {
        const QString n = Arc::formatName(m_doc.arc().format());
        return paneEditable(PaneArc) ? n : n + " (read-only)";
    }
    switch (m_doc.info().kind) {
    case DiskInfo::AdfsDosHybrid: return "DOS Plus (640K hybrid)";
    case DiskInfo::DosAcorn800: return "DOS Plus (800K)";
    case DiskInfo::DosPc: return "PC FAT";
    default: return "DOS Plus (DRIVE_C)";
    }
}

bool MainWindow::paneShown(const QString &group) const {
    if (group == "ADFS") return !m_doc.isOpen() || (m_img.isOpen() && m_img.isAdfs());   // (never beside a tape)
    if (group == "DOS") return m_doc.dosMount() >= 0;
    if (group == "Tape") return m_doc.tapeMount() >= 0;
    if (group == "Arc") return m_doc.arcMount() >= 0;
    return m_doc.dfsMount(0) >= 0 || m_doc.dfsMount(1) >= 0;
}

QList<QAction *> MainWindow::contextActions() const {      // the Edit menu's order, as CP/M Disk Wrangler's
    return {m_actView, m_actExtract, nullptr, m_actAddFiles, m_actAddFolder, m_actNewDir, nullptr, m_actCopy, m_actPaste,
            nullptr, m_actRename, m_actProps, m_actDelete, action(Act::Undelete)};
}

MainWindow::MainWindow(QWidget *parent) : DiscWindow(parent) {
    resize(980, 640);
    setWindowTitle("Acorn Disk Wrangler");
    m_doc.setWindowRules(true);
    setupKit();                                 // the panes (ADFS, DOS, DFS as tabs) and the standard actions
    m_tree = static_cast<DropTree *>(pane("ADFS"));
    m_dosTree = static_cast<DropTree *>(pane("DOS"));
    m_dfsTree = static_cast<DropTree *>(pane("DFS"));
    m_tapeTree = static_cast<DropTree *>(pane("Tape"));
    m_arcTree = static_cast<DropTree *>(pane("Arc"));
    m_tabs = tabWidget();
    m_tabs->tabBar()->hide();                   // no tab until a disc is open (the ADFS pane stays, to take drops)

    m_status = new QLabel(this);                 // as CP/M Disk Wrangler: the disc's state, left-aligned, all the width
    statusBar()->addWidget(m_status, 1);

    // Actions. The menus, the context menu and the button bar keep the same order as CP/M Disk Wrangler's, with this
    // program's extra items (Add folder, New directory, Boot option, Side order) in the same places.
    auto mk = [this](const QString &text, const QKeySequence &key = QKeySequence()) {
        QAction *a = new QAction(text, this);
        if (!key.isEmpty()) a->setShortcut(key);
        return a;
    };
    m_actNewWin = action(Act::NewWindow);
    m_actNewImage = action(Act::NewImage);
    m_actOpen = action(Act::Open);
    m_actSave = action(Act::Save);
    m_actSaveAs = action(Act::SaveAs);
    m_actRevert = action(Act::Revert);
    m_actClose = action(Act::Close);
    m_actQuit = action(Act::Quit);
    m_actView = action(Act::View);
    m_actExtract = action(Act::Extract);
    m_actAddFiles = action(Act::AddFiles);
    m_actAddFolder = action(Act::AddFolder);
    m_actNewDir = action(Act::NewDirectory);
    m_actCopy = action(Act::Copy);
    m_actPaste = action(Act::Paste);
    m_actRename = action(Act::Rename);
    m_actProps = action(Act::Properties);
    m_actDelete = action(Act::Delete);
    m_actNewDir->setStatusTip(m_actNewDir->toolTip());
    m_actRenameVol = mk("Rename disc / &volume...");
    m_actBootOpt = mk("&Boot option...");
    m_actCheck = mk("&Check disc", QKeySequence("Ctrl+K"));
    m_actReadIl = mk("Read as &interleaved (sides alternate track by track)");
    m_actReadSeq = mk("Read as &sequential (all of side 0, then side 1)");
    m_actConvertSides = mk("&Convert to sequential...");
    for (QAction *a : {m_actReadIl, m_actReadSeq}) a->setCheckable(true);
    auto *sideGroup = new QActionGroup(this);
    sideGroup->addAction(m_actReadIl);
    sideGroup->addAction(m_actReadSeq);
    m_optReadInf = mk("Read .inf sidecar files when adding");
    m_optWriteInf = mk("Write .inf sidecar files when extracting");
    m_optWriteHostFs = mk("Write RISC OS HostFS names when extracting");
    m_optWriteHostFs->setStatusTip("On: files copied out are named as RPCEmu's and Arculator's HostFS keeps them (Name,ttt "
                                   "or Name,load-exec), with no .inf files");
    m_optWriteHostFs->setToolTip(m_optWriteHostFs->statusTip());
    m_optBackup = mk("Keep a .bak copy when saving");
    m_actReadAtom = mk("Read as Acorn &Atom DOS (DFS discs)");
    m_actReadAtom->setCheckable(true);
    m_actReadAtom->setStatusTip("Read this DFS disc as the Acorn Atom's DOS keeps it (default directory a space, 16-bit "
                                "addresses, no boot option); nothing is written");
    m_actReadAtom->setToolTip(m_actReadAtom->statusTip());
    m_optAtomInPc = mk("Read AtomInPC headers when adding to an Atom disc");
    m_optAtomInPc->setStatusTip("On: a file added to an Atom disc starts with AtomInPC's 16-byte header (load, exec, "
                                "length), which is taken off; .atm files are always read by their header");
    m_optLetterDirs = mk("DFS directories become ADFS directories");
    m_optLetterDirs->setStatusTip("On: a DFS file A.NAME copied to ADFS goes into subdirectory A; off: flattened to NAME");
    for (QAction *a : {m_optReadInf, m_optAtomInPc, m_optWriteInf, m_optWriteHostFs, m_optBackup, m_optLetterDirs}) a->setCheckable(true);
    auto *namesGroup = new QActionGroup(this);          // .inf files or HostFS names, or neither
    namesGroup->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    namesGroup->addAction(m_optWriteInf);
    namesGroup->addAction(m_optWriteHostFs);
    AppSettings st;
    m_optReadInf->setChecked(st.value("readInf", true).toBool());
    m_optAtomInPc->setChecked(st.value("atomInPc", false).toBool());
    m_optWriteHostFs->setChecked(st.value("writeHostFs", false).toBool());
    if (!m_optWriteHostFs->isChecked()) m_optWriteInf->setChecked(st.value("writeInf", true).toBool());
    m_optBackup->setChecked(st.value("backup", true).toBool());
    m_optLetterDirs->setChecked(st.value("dfsLetterDirs", true).toBool());

    QMenu *mf = menuBar()->addMenu("&File");
    mf->addActions({m_actNewWin, m_actNewImage, m_actOpen});
    mf->addSeparator();
    mf->addActions({m_actSave, m_actSaveAs, m_actRevert});
    mf->addSeparator();
    AppSettings::addMenuItem(mf, this);           // where portable settings exist (not a Linux install)
    if (AppSettings::offered()) mf->addSeparator();
    mf->addActions({m_actClose, m_actQuit});
    QMenu *me = menuBar()->addMenu("&Edit");
    me->addActions({m_actView, m_actExtract});
    me->addSeparator();
    me->addActions({m_actAddFiles, m_actAddFolder, m_actNewDir});
    me->addSeparator();
    me->addActions({m_actCopy, m_actPaste});
    me->addSeparator();
    me->addActions({m_actRename, m_actProps, m_actDelete, action(Act::Undelete)});
    me->addSeparator();
    me->addActions({m_actRenameVol, m_actBootOpt});
    QMenu *mv = menuBar()->addMenu("&View");          // (core v1.8.0: the three programs' View menus are the same)
    mv->addAction(action(Act::ShowDeleted));
    QMenu *mt = menuBar()->addMenu("&Tools");
    mt->addAction(m_actCheck);
    mt->addActions({action(Act::DiscMap), action(Act::ClearUnused)});
    QMenu *ms = mt->addMenu("&Side order (double-sided images)");
    ms->addActions({m_actReadIl, m_actReadSeq});
    ms->addSeparator();
    ms->addAction(m_actConvertSides);
    mt->addAction(m_actReadAtom);
    mt->addSeparator();
    mt->addActions({m_optReadInf, m_optAtomInPc, m_optWriteInf, m_optWriteHostFs, m_optBackup, m_optLetterDirs});
    QMenu *mh = menuBar()->addMenu("&Help");
    mh->addAction("&About Acorn Disk Wrangler...", this, &MainWindow::about);
    mh->addAction("About &Qt...", qApp, &QApplication::aboutQt);
    mh->addAction("&Licences...", this, [this] { showLicences(this); });

    // Open / Save live in the File menu only; the button bar is for working on the disc contents.
    ButtonBar::makeButtonBar(addToolBar("Main"), {m_actView, m_actExtract, m_actAddFiles, m_actAddFolder, m_actNewDir,
                                                  m_actRename, m_actProps, m_actDelete});

    connect(m_actCheck, &QAction::triggered, this, &MainWindow::checkImage);
    connect(m_actBootOpt, &QAction::triggered, this, &MainWindow::bootOptionDialog);
    connect(m_actReadIl, &QAction::triggered, this, [this] { readWithSideOrder(false); });
    connect(m_actReadSeq, &QAction::triggered, this, [this] { readWithSideOrder(true); });
    connect(m_actReadAtom, &QAction::triggered, this, [this](bool on) { readAsAtom(on); });
    connect(m_actConvertSides, &QAction::triggered, this, [this] {
        if (m_doc.convertPending()) {                     // the action reads "Cancel ..." while one is staged
            QString e;
            m_doc.setConvertSides(m_img.sideLayout().sequential, &e);
            updateUi();
        } else {
            convertSideOrder(!m_img.sideLayout().sequential);
        }
    });
    connect(m_actRenameVol, &QAction::triggered, this, &MainWindow::renameVolume);
    for (DropTree *t : {m_tree, m_dosTree, m_dfsTree, m_tapeTree, m_arcTree}) {
        connect(t, &QTreeWidget::currentItemChanged, this, &MainWindow::updateUi);   // which DFS side is in use
        // items dragged in from another disc/window (resolved now, handled after the drop returns)
        connect(t, &DropTree::internalDrop, this, [this, t](const QByteArray &payload, QTreeWidgetItem *it) {
            if (t == m_tapeTree && tapeRowsFromHere(payload)) {     // rows moved within the tape: before the row dropped on
                QStringList names;
                QDataStream ds(payload);
                quint64 win = 0;
                qint32 srcPane = 0, n = 0;
                ds >> win >> srcPane >> n;
                for (int i = 0; i < n && ds.status() == QDataStream::Ok; ++i) {
                    quint32 par = 0;
                    QString nm;
                    bool isDir = false;
                    ds >> par >> nm >> isDir;
                    names << nm;
                }
                const QString before = it && !it->data(0, RoleIsRoot).toBool() ? it->data(0, RoleName).toString() : QString();
                QTimer::singleShot(0, this, [this, names, before] { moveTapeRows(names, before); });
                return;
            }
            int pane = dropPane(t, it);
            quint32 dir = dropTarget(pane, it);
            QTimer::singleShot(0, this, [this, pane, dir, payload] { onInternalDrop(pane, dir, payload); });
        });
        connect(t, &DropTree::retroFilesDropped, this, [this, t](const QByteArray &json, QTreeWidgetItem *it) {
            int pane = dropPane(t, it);
            quint32 dir = dropTarget(pane, it);
            QTimer::singleShot(0, this, [this, pane, dir, json] { onRetroFilesDrop(pane, dir, json); });
        });
        connect(t, &DropTree::dragOutFinished, this, [this](int files, int dirs, const QStringList &errors) {
            if (!errors.isEmpty())
                QMessageBox::warning(this, "Drag", "Some items could not be written for the drag:\n\n" + errors.join("\n"));
            else
                statusBar()->showMessage(QString("Dragged out %1 file(s)%2.").arg(files)
                                             .arg(dirs ? QString(" in %1 folder(s)").arg(dirs) : QString()), 6000);
        });
        connect(t, &DropTree::dragOutNothing, this, [this] {
            statusBar()->showMessage("Nothing was dragged out: the drop wasn't taken, or no file was asked for.", 6000);
        });
    }
    for (QAction *a : {m_optReadInf, m_optAtomInPc, m_optWriteInf, m_optWriteHostFs, m_optBackup, m_optLetterDirs})
        connect(a, &QAction::toggled, this, [this] {
            AppSettings s;
            s.setValue("readInf", m_optReadInf->isChecked());
            s.setValue("atomInPc", m_optAtomInPc->isChecked());
            s.setValue("writeInf", m_optWriteInf->isChecked());
            s.setValue("writeHostFs", m_optWriteHostFs->isChecked());
            s.setValue("backup", m_optBackup->isChecked());
            s.setValue("dfsLetterDirs", m_optLetterDirs->isChecked());
        });
    updateUi();
}


RetroFiles::HostNames MainWindow::extractNames() const {
    using RetroFiles::HostNames;
    return m_optWriteHostFs->isChecked() ? HostNames::HostFs : m_optWriteInf->isChecked() ? HostNames::Inf : HostNames::Plain;
}

// ---------------------------------------------------------------- boot option

int MainWindow::bootOption() const {
    if (!m_img.isOpen() || dosActive()) return -1;
    if (arcActive()) return m_doc.arc().bootOption();
    int ds = dfsSide();
    if (ds >= 0) return m_doc.dfs(ds).attached() ? m_doc.dfs(ds).bootOption() : -1;
    return m_img.isAdfs() ? m_img.bootOption() : -1;
}

// The disc's boot option on the kit's pattern for a disc's own attributes (5f): the program's dialog says the value
// (volumeEditor), the kit checks the mount is writable, changes it in one transaction and refreshes.
bool MainWindow::setBootOption(int opt) {
    QString err;
    const int ds = dfsSide();
    if (dosActive() || !m_img.isOpen()) err = "DOS discs have no boot option";
    else if (ds >= 0 && !dfsEditable(ds)) err = QString("this %1 drive is read-only").arg(atomDisc() ? "Atom" : "DFS");
    const int mount = ds >= 0 ? m_doc.dfsMount(ds) : m_doc.adfsMount();
    bool ok = err.isEmpty() && applyVolumeAttrs(mount, {{"boot", opt}}, &err);
    if (!ok) message("Boot option", err);
    refreshChanged({mount});
    return ok;
}

void MainWindow::bootOptionDialog() {
    if (bootOption() < 0) return;
    const int ds = dfsSide();
    editVolume(ds >= 0 ? m_doc.dfsMount(ds) : arcActive() ? m_doc.arcMount() : m_doc.adfsMount(), "boot");
}

// The dialogs of the disc's own attributes: Rename disc / volume (title, label) and the boot option. They give only
// the value; applyVolumeAttrs does the change.
bool MainWindow::volumeEditor(int mount, const QString &key, VolumeEdit *edit) {
    const int pane = paneOf(mount);
    const bool dfs = pane == PaneDfs0 || pane == PaneDfs1;
    const int side = pane == PaneDfs1 ? 1 : 0;
    QString err;
    bool ok = false;
    if (key == "boot") {
        const int cur = dfs ? (m_doc.dfs(side).attached() ? m_doc.dfs(side).bootOption() : -1)
                      : pane == PaneArc ? m_doc.arc().bootOption() : (m_img.isAdfs() ? m_img.bootOption() : -1);
        if (cur < 0) return false;
        QStringList items;
        for (int i = 0; i < 4; ++i) items << Adfs::bootOptionName(i);
        if (cur > 3) items << Adfs::bootOptionName(cur);           // keep an odd value visible rather than hide it
        QString which = dfs ? m_doc.dfsDriveName(side) : QString("this disc");
        QString pick = QInputDialog::getItem(this, "Boot option",
                                             "What SHIFT+BREAK does with " + which + " (*OPT 4):",
                                             items, cur > 3 ? 4 : cur, false, &ok);
        if (!ok) return false;
        const int opt = items.indexOf(pick);
        if (opt == cur || opt > 3) return false;
        edit->values["boot"] = opt;
        edit->title = "Boot option";
        return true;
    }
    if (pane == PaneDos) {
        QString n = QInputDialog::getText(this, "Rename volume", "DOS volume label (max 11 characters, blank to remove):",
                                          QLineEdit::Normal, m_dos.label(), &ok);
        if (!ok) return false;
        edit->values["label"] = n;
        edit->title = "Rename volume";
    } else if (pane == PaneArc) {                  // ADFS D, E, F: the map's disc name
        QString n = QInputDialog::getText(this, "Rename disc", "Disc name (max 10 characters):", QLineEdit::Normal,
                                          m_doc.arc().discName(), &ok);
        if (!ok) return false;
        edit->values["title"] = n.trimmed();
        edit->title = "Rename disc";
    } else if (dfs) {
        QString n = QInputDialog::getText(this, m_doc.dfs(side).atom() ? "Rename Atom disc" : "Rename DFS disc",
                                          "Disc title (max 12 characters):", QLineEdit::Normal,
                                          m_doc.dfs(side).title(), &ok);
        if (!ok) return false;
        edit->values["title"] = n.trimmed();
        edit->title = "Rename disc";
    } else {
        Dir root;
        if (!m_img.readDir(RootSector, &root, &err)) { QMessageBox::warning(this, "Rename volume", err); return false; }
        QString n = QInputDialog::getText(this, "Rename disc", "Disc name (root directory title, max 10 characters):",
                                          QLineEdit::Normal, root.title(), &ok);
        if (!ok) return false;
        edit->values["title"] = n.trimmed();
        edit->title = "Rename disc";
    }
    return true;
}

// Rename disc (ADFS, DFS) or Rename volume (DOS): the pane in use's root.
void MainWindow::renameVolume() {
    const int ds = dfsSide();
    editVolume(ds >= 0 ? m_doc.dfsMount(ds) : dosActive() ? m_doc.dosMount() : arcActive() ? m_doc.arcMount() : m_doc.adfsMount(),
               dosActive() && ds < 0 ? "label" : "title");
}

void MainWindow::showReport(const QString &title, const QString &headline, const Report &r, bool warn) {
    QMessageBox box(warn ? QMessageBox::Warning : QMessageBox::Information, title, headline, QMessageBox::Ok, this);
    QStringList lines;
    for (const QString &s : r.errors) lines << "ERROR:   " + s;
    for (const QString &s : r.warnings) lines << "WARNING: " + s;
    for (const QString &s : r.info) lines << s;
    box.setDetailedText(lines.join("\n"));
    box.exec();
}

void MainWindow::about() {
    QMessageBox box(this);
    box.setWindowTitle("About Acorn Disk Wrangler");
    box.setIconPixmap(windowIcon().pixmap(64, 64));
    box.setTextFormat(Qt::RichText);
    box.setText("<h3>Acorn Disk Wrangler</h3>"
                "<p>Version " + QApplication::applicationVersion().toHtmlEscaped() + "</p>"
                "<p>View and edit Acorn disc images: ADFS, DFS, DOS Plus and PC FAT.</p>"
                "<p>Copyright &copy; 2026 Daniel Jameson</p>");
    box.setInformativeText("This program is free software: you can redistribute it and/or modify it under the "
                           "terms of the GNU General Public License as published by the Free Software "
                           "Foundation, either version 3 of the License, or (at your option) any later version."
                           "<p>This program is distributed in the hope that it will be useful, but WITHOUT ANY "
                           "WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A "
                           "PARTICULAR PURPOSE. See the "
                           "<a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">GNU General Public License</a> "
                           "for more details.</p>"
                           "<p>Uses Qt under the LGPL v3. Shares its drag-and-drop format (retro-files) with CP/M Disk "
                           "Wrangler. Help &gt; Licences shows this program's licence, its third-party notices and the licences of "
                           "the libraries distributed with it.</p><p>" + AppSettings::where().toHtmlEscaped() + "</p>");
    box.exec();
}

// Check disc: the kit's (Disc::validateAll, each mount's own report beside it); the words are this program's, as they
// always were: the ADFS report as it is, the DOS lines headed "DOS: ", each DFS drive's "DFS drive 0: " (or 2), and
// the warning for an image that is shorter than a full disc.
void MainWindow::checkImage() {
    if (!m_doc.isOpen()) return;
    checkDisc();
}

void MainWindow::showCheck(const dw::fs::Report &, const QVector<dw::fs::Report> &perMount) {
    Report r;
    auto of = [&](int pane) { const int m = mountOf(pane); return m >= 0 && m < perMount.size() ? perMount[m] : Report(); };
    if (m_doc.isTape()) {
        r = of(PaneTape);
        showReport("Tape check", r.warnings.isEmpty() ? "Every file on the tape was read with good CRCs."
                                                      : "Some files on the tape have problems - see details. They can't be copied whole.",
                   r, !r.warnings.isEmpty());
        return;
    }
    if (m_doc.adfsMount() >= 0) r = of(PaneAdfs);
    if (m_doc.arcMount() >= 0) r = of(PaneArc);
    if (m_dos.attached()) {
        const Report dr = of(PaneDos);
        for (const QString &s : dr.errors) r.errors << "DOS: " + s;
        for (const QString &s : dr.warnings) r.warnings << "DOS: " + s;
        r.info += dr.info;
    }
    for (int s = 0; s < 2; ++s)
        if (m_doc.dfs(s).attached()) {
            const Report dr = of(s ? PaneDfs1 : PaneDfs0);
            for (const QString &e : dr.errors) r.errors << m_doc.dfsDriveName(s) + ": " + e;
            for (const QString &e : dr.warnings) r.warnings << m_doc.dfsDriveName(s) + ": " + e;
            r.info += dr.info;
        }
    if (m_img.needsPadding())
        r.warnings << QString("the image file is %1 bytes shorter than a full disc; it will be padded with zeros when saved")
                          .arg(m_img.fullSize() - m_img.fileSize());
    showReport("Disc check",
               r.ok() ? (r.warnings.isEmpty() ? "The free space map and directory tree are consistent."
                                              : "No errors, but there are warnings.")
                      : "PROBLEMS FOUND - see details.",
               r, !r.ok() || !r.warnings.isEmpty());
}

// (the ADFS one here, the DOS one in mainwindow_dos.cpp) and say what changes; each entry is changed in its own
// transaction and the ones that fail are listed. A DFS drive keeps its own code (dfsProps).
QVector<dw::ui::DiscWindow::Item> MainWindow::propertiesItems() const {
    QVector<Item> v;
    const auto items = currentTree()->selectedItems();
    for (QTreeWidgetItem *it : items) {
        const dw::ui::PaneRow r = dw::ui::VolumePane::rowOf(it);
        if (r.valid() && !r.root && !r.isDeleted()) v << Item(r.mount, r.path);
    }
    return v;
}

bool MainWindow::propertiesEditor(const QVector<Item> &items, PropertiesEdit *edit) {
    edit->eachOnItsOwn = true;
    const int pane = paneOf(items[0].mount);
    if (pane == PaneTape) return tapeProperties(items, edit);
    if (pane == PaneDfs0 || pane == PaneDfs1) return dfsProperties(items, edit);
    if (pane == PaneArc) return arcProperties(items, edit);
    return pane == PaneDos ? dosProperties(items, edit) : adfsProperties(items, edit);
}

bool MainWindow::adfsProperties(const QVector<Item> &items, PropertiesEdit *edit) {
    QVector<Entry> ents;
    QString err;
    for (const Item &i : items) {
        const QTreeWidgetItem *row = m_tree->findRow(i.mount, i.path);
        const quint32 parent = row ? row->data(0, RoleParent).toUInt() : 0;
        const QString name = row ? row->data(0, RoleName).toString() : i.path.name();
        Dir d;
        if (!m_img.readDir(parent, &d, &err) || d.indexOf(name) < 0) {
            QMessageBox::warning(this, "Properties", err.isEmpty() ? "Entry not found" : err);
            return false;
        }
        ents.append(d.entries[d.indexOf(name)]);
    }
    bool single = ents.size() == 1;
    bool allDirs = true;
    for (const Entry &e : ents) allDirs = allDirs && e.isDir();

    QDialog dlg(this);
    dlg.setWindowTitle(single ? "Properties - " + ents[0].name() : QString("Properties - %1 items").arg(ents.size()));
    QFormLayout *form = new QFormLayout(&dlg);
    QLineEdit *nameEd = nullptr, *loadEd = nullptr, *execEd = nullptr;
    if (single) {
        nameEd = new QLineEdit(ents[0].name());
        nameEd->setMaxLength(MaxNameLen);
        form->addRow("Name:", nameEd);
    }
    auto mkBox = [&](const QString &label, int idx) {
        auto *cb = new QCheckBox(label);
        int on = 0;
        for (const Entry &e : std::as_const(ents)) on += e.flag(idx) ? 1 : 0;
        if (on == 0) cb->setCheckState(Qt::Unchecked);
        else if (on == ents.size()) cb->setCheckState(Qt::Checked);
        else { cb->setTristate(true); cb->setCheckState(Qt::PartiallyChecked); }
        return cb;
    };
    QCheckBox *cbR = mkBox("R  - readable", Entry::R);
    QCheckBox *cbW = mkBox("W  - writable", Entry::W);
    QCheckBox *cbL = mkBox("L  - locked (cannot be deleted/overwritten)", Entry::L);
    QCheckBox *cbE = mkBox("E  - execute only", Entry::E);
    cbE->setEnabled(!allDirs);
    form->addRow("Attributes:", cbR);
    form->addRow("", cbW);
    form->addRow("", cbL);
    form->addRow("", cbE);
    if (single && !ents[0].isDir()) {
        QRegularExpressionValidator *v = new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,8}"), &dlg);
        loadEd = new QLineEdit(hex8(ents[0].load)); loadEd->setValidator(v);
        execEd = new QLineEdit(hex8(ents[0].exec)); execEd->setValidator(v);
        form->addRow("Load address (hex):", loadEd);
        form->addRow("Exec address (hex):", execEd);
        form->addRow("Length:", new QLabel(QString("%1 bytes (&%2)").arg(ents[0].length).arg(ents[0].length, 0, 16)));
    }
    if (single) form->addRow("Start sector:", new QLabel(QString::number(ents[0].sin)));
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return false;

    for (int i = 0; i < ents.size(); ++i) {
        const Entry &e = ents[i];
        PropertyChange c;
        c.item = items[i];
        // every attribute is given (a box left partly ticked keeps the entry's own), so the entry is written as it always was
        auto flag = [&](QCheckBox *cb, int idx) { return cb->checkState() == Qt::PartiallyChecked ? e.flag(idx) : cb->checkState() == Qt::Checked; };
        c.attrs["read"] = flag(cbR, Entry::R);
        c.attrs["write"] = flag(cbW, Entry::W);
        c.attrs["locked"] = flag(cbL, Entry::L);
        c.attrs["execute"] = e.isDir() ? e.flag(Entry::E) : flag(cbE, Entry::E);
        if (loadEd) c.attrs["load"] = loadEd->text().toUInt(nullptr, 16);
        if (execEd) c.attrs["exec"] = execEd->text().toUInt(nullptr, 16);
        if (nameEd && nameEd->text().trimmed() != e.name()) c.to = items[i].path.parent().child(nameEd->text().trimmed());
        edit->changes << c;
    }
    return true;
}

// An Archimedes floppy's entries (ADFS D, E, F): the name (one entry), RISC OS's access (L W R, public w r; a box
// left partly ticked keeps each entry's own), and for one file its load and exec addresses, or for a typed file its
// type and date as well. Only what the user changed is given, so the volume keeps the rest (bits 6 and 7 too).
bool MainWindow::arcProperties(const QVector<Item> &items, PropertiesEdit *edit) {
    const dw::fs::Volume *v = m_doc.disc().volume(items[0].mount);
    QVector<dw::fs::Entry> ents;
    QString err;
    for (const Item &i : items) {
        dw::fs::Entry e;
        if (!v || !v->stat(i.path, &e, &err)) { QMessageBox::warning(this, "Properties", err.isEmpty() ? "Entry not found" : err); return false; }
        ents << e;
    }
    const bool single = ents.size() == 1, file = single && !ents[0].isDir();
    QDialog dlg(this);
    dlg.setWindowTitle(single ? "Properties - " + ents[0].name : QString("Properties - %1 items").arg(ents.size()));
    QFormLayout *form = new QFormLayout(&dlg);
    QLineEdit *nameEd = nullptr, *loadEd = nullptr, *execEd = nullptr, *typeEd = nullptr;
    QDateTimeEdit *dateEd = nullptr;
    if (single) {
        nameEd = new QLineEdit(ents[0].name);
        nameEd->setMaxLength(Arc::NameLen);
        form->addRow("Name:", nameEd);
    }
    struct Box { const char *key; QCheckBox *cb; };
    QVector<Box> boxes;
    for (const auto &b : {std::make_pair("locked", "L  - locked (cannot be deleted or overwritten)"),
                          std::make_pair("write", "W  - writable by its owner"), std::make_pair("read", "R  - readable by its owner"),
                          std::make_pair("pubwrite", "w  - writable by others"), std::make_pair("pubread", "r  - readable by others")}) {
        auto *cb = new QCheckBox(b.second);
        int on = 0;
        for (const dw::fs::Entry &e : std::as_const(ents)) on += e.attrs.value(b.first).toBool() ? 1 : 0;
        if (on == 0) cb->setCheckState(Qt::Unchecked);
        else if (on == ents.size()) cb->setCheckState(Qt::Checked);
        else { cb->setTristate(true); cb->setCheckState(Qt::PartiallyChecked); }
        form->addRow(boxes.isEmpty() ? "Access:" : "", cb);
        boxes << Box{b.first, cb};
    }
    const QString load0 = file ? hex8(ents[0].attrs.value("load").toUInt()) : QString(),
                  exec0 = file ? hex8(ents[0].attrs.value("exec").toUInt()) : QString();
    const bool typed = file && ents[0].attrs.contains("type");
    const QString type0 = typed ? QString("%1").arg(ents[0].attrs.value("type").toUInt(), 3, 16, QChar('0')).toUpper() : QString();
    QDateTime date0 = typed ? ents[0].attrs.value("date").toDateTime() : QDateTime();
    if (date0.isValid()) date0 = date0.addMSecs(-date0.time().msec());   // shown to the second: unchanged means unchanged
    if (file) {
        auto *hex = new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,8}"), &dlg);
        loadEd = new QLineEdit(load0); loadEd->setValidator(hex);
        execEd = new QLineEdit(exec0); execEd->setValidator(hex);
        form->addRow("Load address (hex):", loadEd);
        form->addRow("Exec address (hex):", execEd);
        if (typed) {
            typeEd = new QLineEdit(type0);
            typeEd->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,3}"), &dlg));
            typeEd->setMaxLength(3);
            form->addRow("File type (hex):", typeEd);
            dateEd = new QDateTimeEdit(date0);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
            dateEd->setTimeZone(QTimeZone(QTimeZone::UTC));
#else
            dateEd->setTimeSpec(Qt::UTC);
#endif
            dateEd->setDisplayFormat("yyyy-MM-dd hh:mm:ss");
            form->addRow("Date stamp:", dateEd);
        }
        const qint64 len = ents[0].size;
        form->addRow("Length:", new QLabel(QString("%1 bytes (&%2)").arg(len).arg(len, 0, 16)));
    }
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return false;
    for (int i = 0; i < ents.size(); ++i) {
        PropertyChange c;
        c.item = items[i];
        for (const Box &b : std::as_const(boxes))
            c.attrs[b.key] = b.cb->checkState() == Qt::PartiallyChecked ? ents[i].attrs.value(b.key).toBool() : b.cb->checkState() == Qt::Checked;
        if (loadEd && loadEd->text().toUInt(nullptr, 16) != load0.toUInt(nullptr, 16)) c.attrs["load"] = loadEd->text().toUInt(nullptr, 16);
        if (execEd && execEd->text().toUInt(nullptr, 16) != exec0.toUInt(nullptr, 16)) c.attrs["exec"] = execEd->text().toUInt(nullptr, 16);
        if (typeEd && typeEd->text().toUInt(nullptr, 16) != type0.toUInt(nullptr, 16)) c.attrs["type"] = typeEd->text().toUInt(nullptr, 16);
        if (dateEd && dateEd->dateTime() != date0) c.attrs["date"] = dateEd->dateTime();
        if (nameEd && nameEd->text().trimmed() != ents[i].name) c.to = items[i].path.parent().child(nameEd->text().trimmed());
        edit->changes << c;
    }
    return true;
}

// A tape file's properties: its name (one file), the protected flag (*RUN only), load and exec (one file). A file the
// cassette filing system reads with problems, and unrecognised data, are kept as they are (the volume refuses them).
bool MainWindow::tapeProperties(const QVector<Item> &items, PropertiesEdit *edit) {
    QVector<dw::fs::Entry> ents;
    QString err;
    for (const Item &i : items) {
        dw::fs::Entry e;
        if (!m_doc.cfs()->stat(i.path, &e, &err)) { QMessageBox::warning(this, "Properties", err); return false; }
        if (!e.problem.isEmpty()) {
            QMessageBox::warning(this, "Properties", e.shown() + ": " + e.problem + ", so it is kept as it is.");
            return false;
        }
        ents << e;
    }
    const bool single = ents.size() == 1;
    QDialog dlg(this);
    dlg.setWindowTitle(single ? "Properties - " + ents[0].shown() : QString("Properties - %1 files").arg(ents.size()));
    QFormLayout *form = new QFormLayout(&dlg);
    QLineEdit *nameEd = nullptr, *loadEd = nullptr, *execEd = nullptr;
    if (single) {
        nameEd = new QLineEdit(ents[0].shown());
        nameEd->setMaxLength(10);
        form->addRow("Name:", nameEd);
    }
    auto *cbP = new QCheckBox("P  - protected (*RUN only: *LOAD and CHAIN say \"Locked\")");
    int on = 0;
    for (const dw::fs::Entry &e : std::as_const(ents)) on += e.attrs.value("protected").toBool() ? 1 : 0;
    if (on == 0) cbP->setCheckState(Qt::Unchecked);
    else if (on == ents.size()) cbP->setCheckState(Qt::Checked);
    else { cbP->setTristate(true); cbP->setCheckState(Qt::PartiallyChecked); }
    form->addRow("Attributes:", cbP);
    if (single) {
        auto *v = new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,8}"), &dlg);
        loadEd = new QLineEdit(hex8(ents[0].attrs.value("load").toUInt())); loadEd->setValidator(v);
        execEd = new QLineEdit(hex8(ents[0].attrs.value("exec").toUInt())); execEd->setValidator(v);
        form->addRow("Load address (hex):", loadEd);
        form->addRow("Exec address (hex):", execEd);
        form->addRow("Length:", new QLabel(QString("%1 bytes (&%2), %3 block%4").arg(ents[0].size).arg(ents[0].size, 0, 16)
                                               .arg(ents[0].attrs.value("blocks").toInt()).arg(ents[0].attrs.value("blocks").toInt() == 1 ? "" : "s")));
        form->addRow("Position:", new QLabel(QString("file %1 on the tape").arg(ents[0].attrs.value("position").toInt())));
    }
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return false;
    for (int i = 0; i < ents.size(); ++i) {
        const dw::fs::Entry &e = ents[i];
        PropertyChange c;
        c.item = items[i];
        c.attrs["protected"] = cbP->checkState() == Qt::PartiallyChecked ? e.attrs.value("protected").toBool() : cbP->checkState() == Qt::Checked;
        if (loadEd) c.attrs["load"] = loadEd->text().toUInt(nullptr, 16);
        if (execEd) c.attrs["exec"] = execEd->text().toUInt(nullptr, 16);
        if (nameEd && nameEd->text() != e.shown()) c.to = dw::fs::Path({nameEd->text()});
        edit->changes << c;
    }
    return true;
}
