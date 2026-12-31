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
#pragma once

#include <QHash>
#include <QSet>
#include <QTreeWidget>

#include <diskwrangler/ui/discwindow.h>

#include "adfs.h"
#include "adfsvolume.h"
#include "diskformat.h"
#include "mainwindow_p.h"
#include "dragout.h"
#include <functional>
#include <memory>

class QAction;
class QLabel;
class QMenu;
class QTabWidget;
class QMimeData;

// A pane of the window (the window kit's VolumePane) that accepts files and folders dragged in from the desktop, and
// items dragged between discs and windows (the kit sorts the drops, step 6c: dropRules says what this pane takes). Its
// rows carry the program's own roles (RoleParent ...) beside the kit's. Its drag source names its pane number
// (PaneAdfs, PaneDos, PaneDfs0: setDragSource).
class DropTree : public dw::ui::VolumePane {
    Q_OBJECT
public:
    explicit DropTree(QWidget *parent = nullptr);
    int pane() const { return sourcePane(); }
    // The payload of a drag from this tree: the private formats (copying between this program's windows) plus the
    // files themselves, written only if a drop target asks for them (see dragout.h).
    QMimeData *makeMime(const QList<QTreeWidgetItem *> &items) const override;
    // The rows a drag or a copy of these items is made of: no root rows, nothing inside a selected directory.
    QVector<DragRef> refsFor(const QList<QTreeWidgetItem *> &items) const;
protected:
    DropRules dropRules() const override;
    void dragMoveEvent(QDragMoveEvent *e) override;      // the kit's, and the row under the drag made current
    QStringList mimeTypes() const override;
    // A picture of the row, then the kit's execDragOut (which says what came of it: dragOutFinished, dragOutNothing).
    void startDrag(Qt::DropActions supported) override;
};


// The main window, on DiskWranglerCore's window kit (step 5i): a dw::ui::DiscWindow showing an Adfs::OpenedDisc, with
// a pane per mount group as tabs that come and go with the disc ("ADFS", "DOS", "DFS": paneShown, paneTitle), the
// rows written by decorateRow from this program's own classes (Adfs::Image, the FAT volume, the DFS catalogue), and
// Delete, New directory and Extract on the kit's patterns; opening on the kit's open pipeline (step 5j: detectImage,
// openDocument, handOverMessage, afterOpen), the side order and Save As through the document; and (step 5k) View,
// Copy, the drags' files and Rename on the kit's copy-out and change patterns, Properties of ADFS and DOS files, the
// disc's name and boot option (volumeEditor) and Check disc (showCheck); and (step 5l) every import on the kit's import
// session (importItems, with this program's hooks: its names, attributes, DFS letter rules, questions and summary),
// host files read by the core's one host reader, and a DFS drive's Properties (and its letter mover) on the kit's
// Properties hooks. The tests reach the window through the kit (document(), pane(group), openFile), not through forwards.
class MainWindow : public dw::ui::DiscWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
    static MainWindow *byId(quint64 id);

    // The document, typed: the image, the DFS discs of the two sides (dfs(side)), the FAT volume (dos()), the reading (info()).
    Adfs::OpenedDisc *document() const override { return const_cast<Adfs::OpenedDisc *>(&m_doc); }
    dw::app::AppInfo appInfo() const override;

    QTreeWidgetItem *dfsRoot(int side) const;           // that side's root row ("Drive 0", "Drive 2"), or nullptr
    int dfsSide() const;            // the DFS tab is showing: the side of the selection (or current row), else -1
    int dfsTargetSide(QTreeWidgetItem *it) const;       // the side a DFS row belongs to (0 for none)
    // Edit > Properties with several DFS files and a directory letter: see mainwindow_dfs.cpp
    int dfsMoveSelected(QChar letter, bool moveOthers, QStringList *clashes, QStringList *errors);
    bool paneEditable(int pane) const;
    bool isHardDisc() const;                    // an ADFS disc bigger than any floppy (over 640K)
    static MainWindow *openInNewWindow(const QString &path);   // nullptr (and no window) if it can't be opened

    // (Opening is the kit's openFile(path, forceSequential): -1 = detect the side order (the format's usual order,
    // interleaved, when the contents can't tell), 0 / 1 = read an Acorn double-sided image as interleaved / sequential.)
    // Tools > Side order: re-read the image in the given order (nothing is written), or stage a rewrite of the file
    // in the other order (done on Save). confirm = false skips the explanation box (tests).
    bool readWithSideOrder(bool sequential);
    bool convertSideOrder(bool toSequential, bool confirm = true);
    // Tools > Read as Acorn Atom DOS (series atom): re-read a DFS disc as the Atom's DOS keeps it, or as DFS again
    // (nothing is written; the side order is kept). A disc with a file in the Atom's default directory opens as Atom
    // DOS by itself; a blank one can't be told from DFS. The choice holds for this window and file (Revert, side
    // order) until another file is opened in it.
    bool readAsAtom(bool atom);
    bool atomDisc() const;                               // the DFS disc open is read as Atom DOS
    // The next openFile of path in any window reads it as fsId ("atom", "dfs") when detection offers that reading
    // (a new Atom disc, Save As of one).
    static void openNextAs(const QString &path, const QString &fsId);
    // Boot option of the disc in the current pane (ADFS floppy or hard disc, or one DFS side): -1 if it has none.
    int bootOption() const;
    bool setBootOption(int opt);                     // staged like any edit; shows a message on failure
    bool save() override;
    bool dosEditable() const { return m_img.editable() && m_doc.dosOk(); }
    dw::DragSpec dragSpec(int pane) const;          // how files copied out of a pane are written, and what they are said to be
    RetroFiles::HostNames extractNames() const;     // Tools: .inf sidecars, HostFS names or neither
    bool dosActive() const;
    bool tapeActive() const;                             // a tape is open (its pane is the only one)
    bool arcActive() const;                              // an Archimedes floppy (ADFS D, E, F) is open (its pane is the only one)
    bool archiveActive() const { return m_doc.isArchive(); }     // a zip, Spark or ArcFS file is open (its pane is the only one)
    QString readOnlyReason() const;                      // empty if the pane in use can be changed
    using DiscWindow::readOnlyReason;

    // the kit's slots, as this program does them
    void refresh() override;
    void openDialog() override;
    void saveAsDialog() override;
    bool openElsewhere(const QString &path) const;
    void saveTapeAsDialog();
    QString askCopyFile(dw::device::Kind *kind);
    void openCopy(const QString &path);
    QString askNewFile(const QString &title, const QString &suffix, bool tape);
    void revert() override;
    void addFilesDialog() override;
    void addFolderDialog() override;
    void newDirectory() override;
    void extractSelected() override;
    void about() override;
    void newImageDialog() override;
    void viewSelected() override;
    void renameSelected() override;
    void copySelected() override;
    void paste() override;

protected:
    ActionSpec actionSpec(Act a) const override;
    QStringList paneGroups() const override { return {"ADFS", "DOS", "DFS", "Tape", "Arc", "Zip"}; }
    QString paneTitle(const QString &group) const override;
    void refreshChanged(const QVector<int> &mounts) override;
    bool paneShown(const QString &group) const override;
    dw::ui::PaneLayout paneLayout(const QString &group) const override;
    dw::ui::VolumePane *createPane(const QString &group) override;
    QList<QAction *> contextActions() const override;
    QString rootLabel(int mount) const override;
    void decorateRow(QTreeWidgetItem *row, int mount, const dw::fs::Path &path, const dw::fs::Entry *entry) const override;
    void decorateDeletedRow(QTreeWidgetItem *row, int mount, const dw::fs::Deleted &d) const override;
    void listFailed(QTreeWidgetItem *row, int mount, const dw::fs::Path &path, const QString &err) const override;
    void orderRows(int mount, const dw::fs::Path &dir, QVector<dw::fs::Entry> *entries) const override;
    bool listChildren(int mount, const dw::fs::Path &dir, int depth) const override;
    QString title() const override;
    QStringList statusVariants() const override;
    void presentStatus(const QStringList &variants) override;
    void updateActions() override;
    bool confirmDiscard() override;
    // opening (the kit's open pipeline, step 5j)
    bool detectImage(const QString &path, int force, dw::fs::Verdict *verdict) override;
    void askPassword();                                  // of an archive whose files don't all unpack
    bool openDocument(const QString &path, const dw::fs::Verdict &verdict, const dw::fs::Candidate *pick, int force) override;
    NotOpened handOverMessage(const QString &path, const dw::fs::Verdict &verdict, const dw::fs::Candidate &pick) const override;
    void afterOpen(const QString &path) override;
    dw::ui::DiscWindow *createWindow() override;
    // host files dropped (step 6c: the kit opens them in an empty window, .inf files left out; on a disc, this program's)
    bool dropSkipsFile(const QString &path) const override;
    void droppedOnDisc(dw::ui::VolumePane *pane, QTreeWidgetItem *target, const QStringList &paths) override;
    QVector<Item> deleteItems() const override;
    bool confirmDelete(const QVector<Item> &items) override;
    QString deleteTapeQuestion(const QVector<Item> &items) const;
    QString deleteDfsQuestion(const QVector<Item> &items) const;
    QString deleteArcQuestion(const QVector<Item> &items) const;
    QString deleteTreeQuestion(const QVector<Item> &items, bool dos) const;
    bool itemsToExtract(QVector<Item> *items, QString *err);
    QVector<dw::TransferItem> readToExtract(const QVector<Item> &items, QStringList *errors) const;
    bool deleteEachOnItsOwn() const override { return true; }
    QString deleteItemError(const Item &item, const QString &err) const override;
    QVector<Item> propertiesItems() const override;
    bool propertiesEditor(const QVector<Item> &items, PropertiesEdit *edit) override;
    QString propertiesItemError(const PropertyChange &c, const QString &err) const override;
    bool volumeEditor(int mount, const QString &key, VolumeEdit *edit) override;
    void showCheck(const dw::fs::Report &all, const QVector<dw::fs::Report> &perMount) override;
    std::shared_ptr<dw::xfer::HostPolicy> hostPolicy(const QVector<dw::TransferItem> &items) const override;
    // importing (step 5l): the session's hooks for a pane, its question and its summary
    dw::ui::ImportHooks importHooks(int mount) override;
    dw::xfer::Conflict askReplace(int mount, const dw::fs::Path &target, const dw::fs::Entry &existing,
                                  const dw::TransferItem &incoming) override;
    void importSummary(const dw::xfer::ImportResult &r) override;

private slots:
    void checkImage();
    void bootOptionDialog();
    void renameVolume();

private:
    friend class DropTree;
    // The constructor's parts
    void takePanes();
    QAction *newAction(const QString &text, const QKeySequence &key = QKeySequence());
    QAction *newCheckable(const QString &text);
    void makeActions();
    void takeStandardActions();
    void makeReadingActions();
    void makeOptions();
    QList<QAction *> options() const;            // Tools: the checkable options
    void loadOptions();
    void saveOptions() const;
    void makeMenus();
    void fillFileMenu(QMenu *m);
    void fillEditMenu(QMenu *m);
    void fillToolsMenu(QMenu *m);
    void fillHelpMenu(QMenu *m);
    void connectActions();
    void connectPane(DropTree *t);
    // What they connect
    void convertSidesOrCancel();                 // Tools > Side order > Convert, or Cancel while one is staged
    void itemsDropped(DropTree *t, const QByteArray &payload, QTreeWidgetItem *it);
    void reportDragOut(int files, int dirs, const QStringList &errors);

    bool exportRefs(int pane, const QVector<DragRef> &refs, QVector<dw::TransferItem> *out, QString *err);   // a drag's items, for the kit
    void importPaths(const QStringList &paths, quint32 dirSector);
    struct Sel {
        quint32 parent;
        QString name;
        bool isDir;
        quint32 sector;
        QTreeWidgetItem *item;
    };

    struct DSel {
        quint32 parent;
        QString name;
        bool isDir;
        quint32 cluster;
        QTreeWidgetItem *item;
    };
    // DOS partition (implemented in mainwindow_dos.cpp)
    QVector<DSel> dosSelected() const;
    int bootMount() const;                                   // the volume whose boot option the pane in use shows
    quint32 dosTargetDir(QTreeWidgetItem *it) const;
    void dosImportPaths(const QStringList &paths, quint32 dirCluster);
    bool dosProperties(const QVector<Item> &items, PropertiesEdit *edit);
    bool adfsProperties(const QVector<Item> &items, PropertiesEdit *edit);
    bool adfsEntries(const QVector<Item> &items, QVector<Adfs::Entry> *ents, QString *err) const;
    bool arcProperties(const QVector<Item> &items, PropertiesEdit *edit);     // ADFS D, E, F
    void dosCount(quint32 dirCluster, int &files, int &dirs, int &readOnly, int depth) const;

    struct FSel {
        int side;
        QChar dir;
        QString name;
        QTreeWidgetItem *item;
    };
    // DFS panes (mainwindow_dfs.cpp) and copying between discs (mainwindow_copy.cpp)
    QVector<FSel> dfsSelected() const;                  // from both sides
    bool dfsEditable(int side) const;
    void dfsImportPaths(int side, const QStringList &paths);
    bool dfsProperties(const QVector<Item> &items, PropertiesEdit *edit);
    // How a side's file, and a directory letter in a sentence, are shown: D.NAME and D; on an Atom disc a file of the
    // default directory by its name alone, and "the default directory"
    QString dfsShown(int side, QChar dir, const QString &name) const { return m_doc.dfs(side).shownName(dir, name); }
    QString dfsDirText(int side, QChar dir) const;
    QString pathShown(int mount, const dw::fs::Path &p) const;      // a file as messages name it, in any pane
    void moveIntoLetter(const QVector<FSel> &files, QChar letter, PropertiesEdit *edit);
    QVector<int> planDfsMove(const QVector<FSel> &sel, QChar letter, QStringList *clashes) const;
    void dfsRename();
    int dropPane(const DropTree *t, QTreeWidgetItem *it) const;   // the pane a drop onto that row lands in
    quint32 dropTarget(int pane, QTreeWidgetItem *it) const;
    void onInternalDrop(int pane, quint32 dir, const QByteArray &payload);
    void onRetroFilesDrop(int pane, quint32 dir, const QByteArray &json);
    // copying out (5k): the kit's exportItems with this program's dates; a drag's references as the kit's items
    bool exportForCopy(const QVector<Item> &items, QVector<dw::TransferItem> *out, QString *err) const;
    bool refItems(int pane, const QVector<DragRef> &refs, QVector<Item> *out, QString *err) const;
    bool renameRow(const dw::ui::PaneRow &row, const dw::fs::Path &to);
    void tapeImportPaths(const QStringList &paths);
    void arcImportPaths(const QStringList &paths, quint32 dir);      // ADFS D, E, F: dir is a directory's disc address
    quint32 arcTargetDir(QTreeWidgetItem *it) const;
    void moveTapeRows(const QStringList &names, const QString &before);
    bool tapeRowsFromHere(const QByteArray &payload) const;     // a drag payload of this window's tape rows
    bool tapeProperties(const QVector<Item> &items, PropertiesEdit *edit);
    // importing (mainwindow_import.cpp): every import ends in importAll, the kit's importItems with this program's hooks
    struct ImportRun {
        int pane = PaneAdfs;
        bool internal = false;          // the items were copied in this program (a drop from one of its windows, its clipboard)
        bool refreshAll = false;        // every pane made again before the summary
        int letterPolicy = 0;           // the single-letter directory question's "to all": 0 ask, 1 keep the letter, 2 use $
        QStringList problems;           // the summary's lines, in the order met
        QHash<QString, QString> src, letterSrc;    // an item's Importer "from" -> how messages name it
        QHash<QString, bool> isDir;
        int readErrors = 0, hooked = 0;
        int skipped = 0;                // files identical to one on the tape, not added (askTapeDuplicates)
    };
    ImportRun m_run;
    void hostImport(int pane, quint32 dir, const QStringList &paths, bool useInf);
    bool askTapeDuplicates(QVector<dw::TransferItem> *items);
    void importAll(int pane, quint32 dir, const QVector<dw::TransferItem> &items,
                   const QVector<dw::xfer::HostReadError> &readProblems, bool internal, bool refreshAll);
    QString importSrc(const dw::TransferItem &item) const;
    void mapImportItem(const QString &from, const dw::TransferItem &t);
    dw::fs::Path dirPath(int pane, quint32 dir) const;
    // A DFS file letter.NAME added under an ADFS directory: p's directory or name, by the "DFS directories become ADFS
    // directories" setting (a letter ADFS can't have: X_NAME, its warning among the summary's problems).
    dw::fs::Placement placeInAdfs(const dw::TransferItem &it, const dw::fs::Path &target);     // importHooks' parts
    dw::xfer::DirChoice dirOntoDfs(int side, const dw::TransferItem &d);
    void placeDfsLetter(QChar letter, dw::fs::Placement *p);
    QString incomingDfsName(int mount, const dw::TransferItem &item) const;    // the name an item takes on a DFS side
    bool askKeepLetter(int side, const QString &name, bool *keep);              // the single-letter directory question
    QString importErrorText(const dw::xfer::ImportError &e) const;

    QVector<Sel> selectedObjects() const;
    quint32 targetDirForItem(QTreeWidgetItem *it) const;
    QTreeWidget *currentTree() const;
    void onDosDropped(const QStringList &paths, QTreeWidgetItem *target);
    void showReport(const QString &title, const QString &headline, const Adfs::Report &r, bool warn);

    bool dropImages(int pane, const QStringList &paths, std::function<void(const QStringList &)> importRest);
    void countTree(quint32 dirSector, int &files, int &dirs, int &locked, int depth) const;

    // The pane a mount is shown in, and back: PaneAdfs, PaneDos, PaneDfs0 / PaneDfs1 (-1: no such mount).
    int paneOf(int mount) const;
    int mountOf(int pane) const;
    void refreshPane(DropTree *t);              // one pane's rows again (its mounts unchanged), then updateUi
    // What a row of a pane is, read from this program's own classes while the rows are made (decorateRow): the
    // directory a row's path names (its sector, or its cluster), each directory read once, and the next entry of each.
    static QString rowKey(int mount, const dw::fs::Path &p) { return QString::number(mount) + QChar(1) + p.parts.join(QChar(1)); }
    mutable QHash<QString, quint32> m_rowDir;   // a directory row's sector (ADFS) or cluster (DOS)
    mutable QHash<QString, int> m_rowNext;      // the position of the next row made under a directory
    mutable QHash<quint32, Adfs::Dir> m_adfsDirs;
    mutable QHash<QString, Arc::Dir> m_arcDirs;          // an Archimedes floppy's directories, by the row key of their row
    mutable QHash<quint32, QVector<dw::fat::DEntry>> m_dosDirs;
    mutable QSet<quint32> m_seenAdfs, m_seenDos;   // directories already shown (a loop on a damaged disc stops there)
    void clearRowCache() const;
    const Adfs::Dir &adfsRowDir(quint32 sector) const;
    const Arc::Dir &arcRowDir(int mount, const dw::fs::Path &dir) const;
    const QVector<dw::fat::DEntry> &dosRowDir(quint32 cluster) const;
    // decorateRow's parts: a root's row, and a row of each pane (pos: its place among the rows of its directory)
    void decorateRoot(QTreeWidgetItem *it, int mount, const dw::fs::Path &path) const;
    void decorateTapeRow(QTreeWidgetItem *it, const dw::fs::Entry &entry, int pos) const;
    void decorateArchiveRow(QTreeWidgetItem *it, const dw::fs::Path &path, const dw::fs::Entry &entry) const;
    void decorateArcRow(QTreeWidgetItem *it, int mount, const dw::fs::Path &path, int pos) const;
    void decorateAdfsRow(QTreeWidgetItem *it, int mount, const dw::fs::Path &path, int pos) const;
    void decorateDosRow(QTreeWidgetItem *it, int mount, const dw::fs::Path &path, int pos) const;
    void decorateDfsRow(QTreeWidgetItem *it, int side, const dw::fs::Entry &entry) const;

    Adfs::OpenedDisc m_doc;
    Adfs::Image &m_img = m_doc.image();
    dw::fat::Volume &m_dos = m_doc.dos();
    DropTree *m_tree = nullptr, *m_dosTree = nullptr, *m_dfsTree = nullptr, *m_tapeTree = nullptr, *m_arcTree = nullptr, *m_archiveTree = nullptr;
    QTabWidget *m_tabs = nullptr;
    QLabel *m_status;
    QAction *m_actOpen, *m_actSave, *m_actSaveAs, *m_actRevert, *m_actClose, *m_actQuit, *m_actCopy, *m_actPaste;
    QAction *m_actAddFiles, *m_actAddFolder, *m_actNewDir, *m_actDelete, *m_actProps, *m_actExtract;
    QAction *m_actCheck, *m_optReadInf, *m_optWriteInf, *m_optWriteHostFs, *m_optBackup, *m_optLetterDirs, *m_actView, *m_actRename, *m_actRenameVol;
    QAction *m_actNewWin = nullptr;
    QAction *m_actNewImage = nullptr;
    QAction *m_actBootOpt = nullptr;
    QAction *m_actReadIl = nullptr, *m_actReadSeq = nullptr, *m_actConvertSides = nullptr;
    QAction *m_actReadAtom = nullptr;      // Tools > Read as Acorn Atom DOS (checkable)
    QAction *m_optAtomInPc = nullptr;      // Tools > Read AtomInPC headers when adding to an Atom disc
    QString m_readAs, m_readAsPath;        // the reading asked for ("atom", "dfs"; "" = detection's) and its file
    QString m_sidesHow;            // how the side order was settled: "" (detected), "assumed", "set by hand"
    DiskInfo m_unknown;            // what detection says of a disc nothing recognised (opened as ADFS)
    DiskInfo m_opened;             // the reading just opened, for afterOpen's notices
};
