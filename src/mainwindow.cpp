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
#include <QDataStream>
#include <QTabBar>
#include <QTimer>
#include <QCursor>
#include <QDrag>
#include <QDragMoveEvent>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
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
    auto *m = new dw::DragOutMime(exporter, win ? win->dragSpec(pane) : RetroFiles::dragSpec(RetroFiles::HostNames::Plain, QString(), pane));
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
    t->setDragSource(id(), group == "ADFS" ? PaneAdfs : group == "DOS" ? PaneDos : group == "Tape" ? PaneTape : group == "Arc" ? PaneArc : group == "Zip" ? PaneZip : PaneDfs0);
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
    else if (group == "Zip") l.columns = {name, attr, load, exec, length, typeDate, problem};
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
    if (group == "Zip") return archiveActive() ? m_doc.archive()->shortName() : QString("Zip");      // any archive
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
    if (group == "Zip") return m_doc.isArchive();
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
    takePanes();
    m_status = new QLabel(this);                 // as CP/M Disk Wrangler: the disc's state, left-aligned, all the width
    statusBar()->addWidget(m_status, 1);
    makeActions();
    makeMenus();
    // Open / Save live in the File menu only; the button bar is for working on the disc contents.
    ButtonBar::makeButtonBar(addToolBar("Main"), {m_actView, m_actExtract, m_actAddFiles, m_actAddFolder, m_actNewDir,
                                                  m_actRename, m_actProps, m_actDelete});
    connectActions();
    for (DropTree *t : {m_tree, m_dosTree, m_dfsTree, m_tapeTree, m_arcTree, m_archiveTree}) connectPane(t);
    updateUi();
}

void MainWindow::takePanes() {
    m_tree = static_cast<DropTree *>(pane("ADFS"));
    m_dosTree = static_cast<DropTree *>(pane("DOS"));
    m_dfsTree = static_cast<DropTree *>(pane("DFS"));
    m_tapeTree = static_cast<DropTree *>(pane("Tape"));
    m_arcTree = static_cast<DropTree *>(pane("Arc"));
    m_archiveTree = static_cast<DropTree *>(pane("Zip"));
    m_tabs = tabWidget();
    m_tabs->tabBar()->hide();                   // no tab until a disc is open (the ADFS pane stays, to take drops)
}

// ---------------------------------------------------------------- the actions
// The menus, the context menu and the button bar keep the same order as CP/M Disk Wrangler's, with this program's
// extra items (Add folder, New directory, Boot option, Side order) in the same places.

QAction *MainWindow::newAction(const QString &text, const QKeySequence &key) {
    auto *a = new QAction(text, this);
    if (!key.isEmpty()) a->setShortcut(key);
    return a;
}

QAction *MainWindow::newCheckable(const QString &text) {
    QAction *a = newAction(text);
    a->setCheckable(true);
    return a;
}

void MainWindow::makeActions() {
    takeStandardActions();
    m_actRenameVol = newAction("Rename disc / &volume...");
    m_actBootOpt = newAction("&Boot option...");
    m_actCheck = newAction("&Check disc", QKeySequence("Ctrl+K"));
    makeReadingActions();
    makeOptions();
    loadOptions();
}

void MainWindow::takeStandardActions() {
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
}

// Tools > Side order and Read as Acorn Atom DOS: how the image is read
void MainWindow::makeReadingActions() {
    m_actReadIl = newCheckable("Read as &interleaved (sides alternate track by track)");
    m_actReadSeq = newCheckable("Read as &sequential (all of side 0, then side 1)");
    m_actConvertSides = newAction("&Convert to sequential...");
    auto *sideGroup = new QActionGroup(this);
    sideGroup->addAction(m_actReadIl);
    sideGroup->addAction(m_actReadSeq);
    m_actReadAtom = newCheckable("Read as Acorn &Atom DOS (DFS discs)");
    m_actReadAtom->setStatusTip("Read this DFS disc as the Acorn Atom's DOS keeps it (default directory a space, 16-bit "
                                "addresses, no boot option); nothing is written");
    m_actReadAtom->setToolTip(m_actReadAtom->statusTip());
}

// The Tools menu's options, which are kept in the settings (loadOptions, saveOptions)
void MainWindow::makeOptions() {
    m_optReadInf = newCheckable("Read .inf sidecar files when adding");
    m_optWriteInf = newCheckable("Write .inf sidecar files when extracting");
    m_optWriteHostFs = newCheckable("Write RISC OS HostFS names when extracting");
    m_optWriteHostFs->setStatusTip("On: files copied out are named as RPCEmu's and Arculator's HostFS keeps them "
                                   "(Name,ttt or Name,load-exec), with no .inf files");
    m_optWriteHostFs->setToolTip(m_optWriteHostFs->statusTip());
    m_optBackup = newCheckable("Keep a .bak copy when saving");
    m_optAtomInPc = newCheckable("Read AtomInPC headers when adding to an Atom disc");
    m_optAtomInPc->setStatusTip("On: a file added to an Atom disc starts with AtomInPC's 16-byte header (load, exec, "
                                "length), which is taken off; .atm files are always read by their header");
    m_optLetterDirs = newCheckable("DFS directories become ADFS directories");
    m_optLetterDirs->setStatusTip("On: a DFS file A.NAME copied to ADFS goes into subdirectory A; off: flattened to NAME");
    auto *namesGroup = new QActionGroup(this);          // .inf files or HostFS names, or neither
    namesGroup->setExclusionPolicy(QActionGroup::ExclusionPolicy::ExclusiveOptional);
    namesGroup->addAction(m_optWriteInf);
    namesGroup->addAction(m_optWriteHostFs);
}

QList<QAction *> MainWindow::options() const {          // in the menu's order
    return {m_optReadInf, m_optAtomInPc, m_optWriteInf, m_optWriteHostFs, m_optBackup, m_optLetterDirs};
}

void MainWindow::loadOptions() {
    AppSettings st;
    m_optReadInf->setChecked(st.value("readInf", true).toBool());
    m_optAtomInPc->setChecked(st.value("atomInPc", false).toBool());
    m_optWriteHostFs->setChecked(st.value("writeHostFs", false).toBool());
    if (!m_optWriteHostFs->isChecked()) m_optWriteInf->setChecked(st.value("writeInf", true).toBool());
    m_optBackup->setChecked(st.value("backup", true).toBool());
    m_optLetterDirs->setChecked(st.value("dfsLetterDirs", true).toBool());
}

void MainWindow::saveOptions() const {
    AppSettings s;
    s.setValue("readInf", m_optReadInf->isChecked());
    s.setValue("atomInPc", m_optAtomInPc->isChecked());
    s.setValue("writeInf", m_optWriteInf->isChecked());
    s.setValue("writeHostFs", m_optWriteHostFs->isChecked());
    s.setValue("backup", m_optBackup->isChecked());
    s.setValue("dfsLetterDirs", m_optLetterDirs->isChecked());
}

// ---------------------------------------------------------------- the menus

void MainWindow::makeMenus() {
    fillFileMenu(menuBar()->addMenu("&File"));
    fillEditMenu(menuBar()->addMenu("&Edit"));
    menuBar()->addMenu("&View")->addAction(action(Act::ShowDeleted));   // (the three programs' View menus are the same)
    fillToolsMenu(menuBar()->addMenu("&Tools"));
    fillHelpMenu(menuBar()->addMenu("&Help"));
}

void MainWindow::fillFileMenu(QMenu *m) {
    m->addActions({m_actNewWin, m_actNewImage, m_actOpen});
    m->addSeparator();
    m->addActions({m_actSave, m_actSaveAs, m_actRevert});
    m->addSeparator();
    AppSettings::addMenuItem(m, this);           // where portable settings exist (not a Linux install)
    if (AppSettings::offered()) m->addSeparator();
    m->addActions({m_actClose, m_actQuit});
}

void MainWindow::fillEditMenu(QMenu *m) {
    m->addActions({m_actView, m_actExtract});
    m->addSeparator();
    m->addActions({m_actAddFiles, m_actAddFolder, m_actNewDir});
    m->addSeparator();
    m->addActions({m_actCopy, m_actPaste});
    m->addSeparator();
    m->addActions({m_actRename, m_actProps, m_actDelete, action(Act::Undelete)});
    m->addSeparator();
    m->addActions({m_actRenameVol, m_actBootOpt});
}

void MainWindow::fillToolsMenu(QMenu *m) {
    m->addAction(m_actCheck);
    m->addActions({action(Act::DiscMap), action(Act::ClearUnused)});
    QMenu *sides = m->addMenu("&Side order (double-sided images)");
    sides->addActions({m_actReadIl, m_actReadSeq});
    sides->addSeparator();
    sides->addAction(m_actConvertSides);
    m->addAction(m_actReadAtom);
    m->addSeparator();
    m->addActions(options());
}

void MainWindow::fillHelpMenu(QMenu *m) {
    m->addAction("&About Acorn Disk Wrangler...", this, &MainWindow::about);
    m->addAction("About &Qt...", qApp, &QApplication::aboutQt);
    m->addAction("&Licences...", this, [this] { showLicences(this); });
}

// ---------------------------------------------------------------- what the actions and the panes do

void MainWindow::connectActions() {                      // (the standard actions are connected by the kit)
    connect(m_actCheck, &QAction::triggered, this, &MainWindow::checkImage);
    connect(m_actBootOpt, &QAction::triggered, this, &MainWindow::bootOptionDialog);
    connect(m_actRenameVol, &QAction::triggered, this, &MainWindow::renameVolume);
    connect(m_actReadIl, &QAction::triggered, this, [this] { readWithSideOrder(false); });
    connect(m_actReadSeq, &QAction::triggered, this, [this] { readWithSideOrder(true); });
    connect(m_actReadAtom, &QAction::triggered, this, [this](bool on) { readAsAtom(on); });
    connect(m_actConvertSides, &QAction::triggered, this, &MainWindow::convertSidesOrCancel);
    const auto all = options();
    for (QAction *a : all) connect(a, &QAction::toggled, this, &MainWindow::saveOptions);
}

// The action reads "Cancel ..." while a change of side order is staged
void MainWindow::convertSidesOrCancel() {
    if (!m_doc.convertPending()) { convertSideOrder(!m_img.sideLayout().sequential); return; }
    QString e;
    m_doc.setConvertSides(m_img.sideLayout().sequential, &e);
    updateUi();
}

void MainWindow::connectPane(DropTree *t) {
    connect(t, &QTreeWidget::currentItemChanged, this, &MainWindow::updateUi);   // which DFS side is in use
    connect(t, &DropTree::internalDrop, this,
            [this, t](const QByteArray &payload, QTreeWidgetItem *it) { itemsDropped(t, payload, it); });
    connect(t, &DropTree::retroFilesDropped, this, [this, t](const QByteArray &json, QTreeWidgetItem *it) {
        const int pane = dropPane(t, it);
        const quint32 dir = dropTarget(pane, it);
        QTimer::singleShot(0, this, [this, pane, dir, json] { onRetroFilesDrop(pane, dir, json); });
    });
    connect(t, &DropTree::dragOutFinished, this, &MainWindow::reportDragOut);
    connect(t, &DropTree::dragOutNothing, this, [this] {
        statusBar()->showMessage("Nothing was dragged out: the drop wasn't taken, or no file was asked for.", 6000);
    });
}

// The names of the rows a drag from one of this program's panes carries (DropTree::makeMime wrote them)
static QStringList draggedNames(const QByteArray &payload) {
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
    return names;
}

// Items dragged in from another disc or window (resolved now, handled after the drop returns), or rows moved within
// the tape: before the row dropped on
void MainWindow::itemsDropped(DropTree *t, const QByteArray &payload, QTreeWidgetItem *it) {
    if (t == m_tapeTree && tapeRowsFromHere(payload)) {
        const QStringList names = draggedNames(payload);
        const bool onFile = it && !it->data(0, RoleIsRoot).toBool();
        const QString before = onFile ? it->data(0, RoleName).toString() : QString();
        QTimer::singleShot(0, this, [this, names, before] { moveTapeRows(names, before); });
        return;
    }
    const int pane = dropPane(t, it);
    const quint32 dir = dropTarget(pane, it);
    QTimer::singleShot(0, this, [this, pane, dir, payload] { onInternalDrop(pane, dir, payload); });
}

void MainWindow::reportDragOut(int files, int dirs, const QStringList &errors) {
    if (!errors.isEmpty()) {
        QMessageBox::warning(this, "Drag", "Some items could not be written for the drag:\n\n" + errors.join("\n"));
        return;
    }
    const QString folders = dirs ? QString(" in %1 folder(s)").arg(dirs) : QString();
    statusBar()->showMessage(QString("Dragged out %1 file(s)%2.").arg(files).arg(folders), 6000);
}

RetroFiles::HostNames MainWindow::extractNames() const {
    using RetroFiles::HostNames;
    return m_optWriteHostFs->isChecked() ? HostNames::HostFs : m_optWriteInf->isChecked() ? HostNames::Inf : HostNames::Plain;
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
    if (m_doc.isArchive()) {
        r = of(PaneZip);
        const bool fine = r.ok() && r.warnings.isEmpty();
        const QString in = m_doc.isZip() ? QString("zip") : QString("archive");
        showReport(m_doc.archive()->shortName() + " check", fine ? QString("Every file in the %1 unpacks, with the right checksum.").arg(in)
                                                                 : QString("Some files in the %1 can't be read - see details.").arg(in), r, !fine);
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
    if (const QString sides = m_doc.disc().sameSidesWarning(); !sides.isEmpty()) r.info << sides;
    if (m_img.needsPadding())
        r.warnings << QString("the image file is %1 bytes shorter than a full disc; it will be padded with zeros when saved")
                          .arg(m_img.fullSize() - m_img.fileSize());
    showReport("Disc check",
               r.ok() ? (r.warnings.isEmpty() ? "The free space map and directory tree are consistent."
                                              : "No errors, but there are warnings.")
                      : "PROBLEMS FOUND - see details.",
               r, !r.ok() || !r.warnings.isEmpty());
}
