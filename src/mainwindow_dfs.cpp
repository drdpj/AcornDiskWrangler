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
// mainwindow_dfs.cpp - DFS panes, tab management, window registry and copying between discs.
#include "mainwindow.h"
#include <diskwrangler/app/appsettings.h>
#include "mainwindow_p.h"
#include "viewer.h"
#include "dragout.h"
#include <diskwrangler/fs/dfs/dfsvolume.h>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCoreApplication>
#include <QMimeData>
#include <QUrl>
#include <QDataStream>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QPair>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>
#include <algorithm>

using namespace Adfs;

// ---------------------------------------------------------------------- panes

// The DFS tab shows both sides of a .dsd in one tree, a root row per side ("Drive 0", "Drive 2"), as CP/M Disk
// Wrangler shows a disc with a filesystem on each side; every row carries its side (RoleSide, and RoleParent for drags).
int MainWindow::dfsSide() const {
    if (m_tabs->currentWidget() != m_dfsTree || !(m_doc.dfs(0).attached() || m_doc.dfs(1).attached())) return -1;
    QList<QTreeWidgetItem *> sel = m_dfsTree->selectedItems();
    return dfsTargetSide(!sel.isEmpty() ? sel.first() : m_dfsTree->currentItem());
}

int MainWindow::dfsTargetSide(QTreeWidgetItem *it) const {
    int s = it ? it->data(0, RoleSide).toInt() : 0;
    if (s == 1 && m_doc.dfs(1).attached()) return 1;
    return m_doc.dfs(0).attached() ? 0 : (m_doc.dfs(1).attached() ? 1 : 0);
}

QTreeWidgetItem *MainWindow::dfsRoot(int side) const {
    for (int i = 0; i < m_dfsTree->topLevelItemCount(); ++i)
        if (m_dfsTree->topLevelItem(i)->data(0, RoleSide).toInt() == side) return m_dfsTree->topLevelItem(i);
    return nullptr;
}

bool MainWindow::dfsEditable(int s) const { return m_img.editable() && m_doc.dfs(s).attached() && m_doc.dfsOk(s); }

int MainWindow::dropPane(const DropTree *t, QTreeWidgetItem *it) const {
    if (t == m_dfsTree) return dfsTargetSide(it) ? PaneDfs1 : PaneDfs0;
    return t->pane();
}

bool MainWindow::paneEditable(int pane) const {
    switch (pane) {
    case PaneTape: return m_doc.isTape() && m_doc.readOnlyWhy(m_doc.tapeMount()).isEmpty();
    case PaneArc: return m_doc.arcMount() >= 0 && m_doc.readOnlyWhy(m_doc.arcMount()).isEmpty();
    case PaneAdfs: return m_img.editable() && m_img.isAdfs() && !m_img.adfsLocked();
    case PaneDos: return m_dos.attached() && dosEditable();
    default: return dfsEditable(pane == PaneDfs1 ? 1 : 0);
    }
}

quint32 MainWindow::dropTarget(int pane, QTreeWidgetItem *it) const {
    if (pane == PaneAdfs) return targetDirForItem(it);
    if (pane == PaneDos) return dosTargetDir(it);
    if (pane == PaneArc) return arcTargetDir(it);
    return 0;
}

// ADFS D, E, F: the directory a row is (or is in), by its indirect disc address; no row: $
quint32 MainWindow::arcTargetDir(QTreeWidgetItem *it) const {
    if (!it) return m_doc.arc().rootInd();
    if (it->data(0, RoleIsDir).toBool()) return it->data(0, RoleSector).toUInt();
    return it->data(0, RoleParent).toUInt();
}

// ----------------------------------------------------------------- DFS tree

QVector<MainWindow::FSel> MainWindow::dfsSelected() const {
    QVector<FSel> v;
    const auto items = m_dfsTree->selectedItems();
    for (QTreeWidgetItem *it : items) {
        if (it->data(0, RoleIsRoot).toBool()) continue;
        QString full = it->data(0, RoleName).toString();
        if (full.size() < 3) continue;
        v.append({dfsTargetSide(it), full[0], full.mid(2), it});
    }
    return v;
}

// ----------------------------------------------------------------- importing

void MainWindow::dfsImportPaths(int side, const QStringList &paths) {
    if (!dfsEditable(side)) {
        QMessageBox::warning(this, "Read-only", QString("This %1 drive is read-only (image read-only, or its catalogue has errors).").arg(atomDisc() ? "Atom" : "DFS"));
        return;
    }
    hostImport(side ? PaneDfs1 : PaneDfs0, 0, paths, m_optReadInf->isChecked());
}

// ------------------------------------------------- delete / props / rename / extract

QString MainWindow::dfsDirText(int side, QChar dir) const {
    return m_doc.dfs(side).atom() && dir == ' ' ? QString("the default directory") : QString(dir);
}

QString MainWindow::pathShown(int mount, const dw::fs::Path &p) const {
    const int pane = paneOf(mount);
    const dw::fs::Volume *v = m_doc.disc().volume(mount);
    return v && (pane == PaneDfs0 || pane == PaneDfs1) ? v->displayPath(p) : p.name();
}

// The files of the selection a move into directory letter would rename (indexes into sel), the rest that would clash
// listed in *clashes ("$.NAME: D.NAME is taken"): a name taken there by a file not being moved, or by another selected
// file going to the same place. Files already in that directory stay.
QVector<int> MainWindow::planDfsMove(const QVector<FSel> &sel, QChar letter, QStringList *clashes) const {
    auto key = [](int side, QChar dir, const QString &name) {
        return QString("F%1:%2.%3").arg(side).arg(QString(dir.toUpper()), name.toUpper());
    };
    clashes->clear();
    QSet<QString> mine, taken;
    for (const FSel &s : sel) {
        mine << key(s.side, s.dir, s.name);
        if (s.dir == letter) taken << key(s.side, s.dir, s.name);       // stays where it is
    }
    QVector<int> todo;
    for (int k = 0; k < sel.size(); ++k) {
        const FSel &s = sel[k];
        if (s.dir == letter) continue;
        QString to = key(s.side, letter, s.name);
        const dw::dfs::Disc &d = m_doc.dfs(s.side);
        int i = d.indexOf(letter, s.name);
        bool occupied = i >= 0 && !mine.contains(key(s.side, d.files()[i].dir, d.files()[i].name));
        if (occupied || taken.contains(to)) {
            *clashes << QString("%1: %2 is taken%3").arg(dfsShown(s.side, s.dir, s.name), dfsShown(s.side, letter, s.name),
                                 m_doc.dfs(1).attached() ? QString(" (drive %1)").arg(s.side * 2) : QString());
            continue;
        }
        taken << to;
        todo << k;
    }
    return todo;
}

// The Properties dialog's directory letter, called Qualifier on an Atom disc (the Atom's word). A space can't be seen in a
// field, so the Atom's default directory is an empty one there with a grey "space". Several files: empty leaves each
// where it is, and a space typed is the default directory.
static QLineEdit *addLetterField(QFormLayout *form, bool atom, bool single, QChar dir) {
    auto *ed = new QLineEdit(single && dir != ' ' ? QString(dir) : QString());
    ed->setMaxLength(1);
    if (!single) {
        ed->setPlaceholderText("unchanged");
        ed->setToolTip(atom ? "Puts every selected file under this qualifier, keeping its name"
                            : "Puts every selected file into this DFS directory, keeping its name");
    }
    if (!atom) {
        form->addRow("Directory letter:", ed);
        return ed;
    }
    if (single) {
        ed->setPlaceholderText("space");
        ed->setToolTip("Empty or a space: the default directory. $ is a qualifier of its own");
    }
    auto *row = new QHBoxLayout;
    row->addWidget(ed);
    row->addWidget(new QLabel("space = default directory"));
    form->addRow("Qualifier:", row);
    return ed;
}

// The letter chosen there; null: leave each file where it is.
static QChar letterChosen(const QLineEdit *ed, bool atom, bool single) {
    if (!ed->text().isEmpty()) return ed->text().at(0);
    return atom && single ? QChar(' ') : QChar();
}

namespace {
// A DFS drive's Properties dialog. One file: its name, letter, lock and addresses. Several: the lock and a letter.
struct DfsPropertiesDialog : QDialog {
    DfsPropertiesDialog(QWidget *parent, const QVector<dw::dfs::File> &files, bool atomDisc);
    void addAddresses(const dw::dfs::File &f);
    bool addresses(quint32 *newLoad, quint32 *newExec);
    bool letterGiven(const dw::dfs::Disc &disc, QChar *letter);

    const bool single, atom;                     // atom: an Atom disc, 16-bit addresses
    QFormLayout *form;
    QLineEdit *name = nullptr, *letter = nullptr, *loadAddr = nullptr, *execAddr = nullptr;    // null: not asked for
    QCheckBox *locked;
};

DfsPropertiesDialog::DfsPropertiesDialog(QWidget *parent, const QVector<dw::dfs::File> &files, bool atomDisc)
    : QDialog(parent), single(files.size() == 1), atom(atomDisc), form(new QFormLayout(this)) {
    if (single) {
        name = new QLineEdit(files[0].name);
        name->setMaxLength(dw::dfs::MaxName);
        form->addRow("Name (max 7 characters):", name);
    }
    letter = addLetterField(form, atom, single, files[0].dir);     // several files: move them all into one (a rename)
    locked = new QCheckBox("L  - locked");
    int on = 0;
    for (const dw::dfs::File &f : files) on += f.locked ? 1 : 0;
    if (on == 0) {
        locked->setCheckState(Qt::Unchecked);
    } else if (on == files.size()) {
        locked->setCheckState(Qt::Checked);
    } else {
        locked->setTristate(true);
        locked->setCheckState(Qt::PartiallyChecked);
    }
    form->addRow("Attributes:", locked);
}

void DfsPropertiesDialog::addAddresses(const dw::dfs::File &f) {
    const auto shown = [this](quint32 v) {
        return atom ? QString("%1").arg(v, 4, 16, QChar('0')).toUpper() : dw::dfs::addrText(v);
    };
    auto *v = new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,8}"), this);
    loadAddr = new QLineEdit(shown(f.load));
    execAddr = new QLineEdit(shown(f.exec));
    loadAddr->setValidator(v);
    execAddr->setValidator(v);
    loadAddr->setToolTip(atom ? "16-bit Atom address: up to FFFF"
                              : "18-bit DFS address: up to 3FFFF; FFxxxx (or FFFFxxxx) is the I/O processor, "
                                "the same as 3xxxx");
    execAddr->setToolTip(loadAddr->toolTip());
    form->addRow("Load address (hex):", loadAddr);
    form->addRow("Exec address (hex):", execAddr);
    form->addRow("Length:", new QLabel(QString("%1 bytes").arg(f.length)));
    form->addRow("Start sector:", new QLabel(QString::number(f.start)));
}

// The addresses typed. DFS keeps 18 bits: up to 3FFFF, or FFxxxx / FFFFxxxx for 3xxxx; the Atom 16: up to FFFF. Nothing
// else: said, and false.
bool DfsPropertiesDialog::addresses(quint32 *newLoad, quint32 *newExec) {
    for (QLineEdit *ed : {loadAddr, execAddr}) {
        if (!ed) continue;
        quint32 *to = ed == loadAddr ? newLoad : newExec;
        QString why;
        if (atom) {
            bool ok = false;
            *to = ed->text().toUInt(&ok, 16);
            if (!ok || *to > 0xFFFF) why = "%1 is not an Atom address: use up to FFFF.";
        } else if (!dw::dfs::parseAddr(ed->text(), to)) {
            why = "%1 is not a DFS address: use up to 3FFFF, or FFxxxx (the same as 3xxxx).";
        }
        if (why.isEmpty()) continue;
        QMessageBox::warning(parentWidget(), "Properties", why.arg(ed->text().toUpper()));
        return false;
    }
    return true;
}

// The letter chosen (null: none). False: the disc can't have it, which has been said.
bool DfsPropertiesDialog::letterGiven(const dw::dfs::Disc &disc, QChar *chosen) {
    *chosen = letterChosen(letter, atom, single);
    if (chosen->isNull() || disc.dirAllowed(*chosen)) return true;
    const QString why = atom ? "'%1' is not a valid Atom qualifier." : "'%1' is not a valid DFS directory character.";
    QMessageBox::warning(parentWidget(), "Properties", why.arg(*chosen));
    return false;
}
}

// Several files moved into one letter: those whose name is free there, asking first when some are taken.
void MainWindow::moveIntoLetter(const QVector<FSel> &files, QChar letter, PropertiesEdit *edit) {
    QStringList clashes;
    const QVector<int> todo = planDfsMove(files, letter, &clashes);
    const QString into = dfsDirText(files[0].side, letter);
    if (clashes.size() >= files.size()) {
        const QString why = QString("No file was moved into %1: the names are taken.\n\n").arg(into);
        QMessageBox::warning(this, "Properties", why + clashes.join("\n"));
        return;
    }
    if (!clashes.isEmpty()) {
        QMessageBox box(QMessageBox::Question, "Properties",
                        QString("%1 of the %2 files can't go into %3, as the name is taken there:\n\n%4\n\n"
                                "Move the others?")
                            .arg(clashes.size()).arg(files.size()).arg(into, clashes.join("\n")),
                        QMessageBox::Yes | QMessageBox::Cancel, this);
        box.button(QMessageBox::Yes)->setText("Move the others");
        if (box.exec() != QMessageBox::Yes) return;
    }
    for (int k : todo) edit->changes[k].to = dw::fs::Path({QString(letter) + "." + files[k].name});
}

// A DFS drive's Properties (step 5l, on the kit's pattern: this dialog says what changes, the kit applies each file's
// change on its own and lists what failed). One file: its name, letter, lock and addresses. Several: the lock, and a
// letter to move them all into (asking first when some names are taken there).
bool MainWindow::dfsProperties(const QVector<Item> &items, PropertiesEdit *edit) {
    QVector<dw::dfs::File> files;
    QVector<FSel> sel;
    for (const Item &it : items) {
        const int side = paneOf(it.mount) == PaneDfs1 ? 1 : 0;
        QChar dir;
        QString name;
        dw::dfs::splitName(it.path.name(), &dir, &name);
        int i = m_doc.dfs(side).indexOf(dir, name);
        if (i < 0) { QMessageBox::warning(this, "Properties", "Entry not found"); return false; }
        const dw::dfs::File &f = m_doc.dfs(side).files()[i];
        files.append(f);
        sel.append({side, f.dir, f.name, nullptr});
    }
    if (files.isEmpty()) return false;
    const int side = sel[0].side;
    DfsPropertiesDialog dlg(this, files, m_doc.dfs(side).atom());
    dlg.setWindowTitle(dlg.single ? "Properties - " + dfsShown(side, files[0].dir, files[0].name)
                                  : QString("Properties - %1 files").arg(files.size()));
    if (dlg.single) {
        dlg.addAddresses(files[0]);
        if (m_doc.dfs(1).attached()) dlg.form->addRow("Drive:", new QLabel(QString::number(side * 2)));
    }
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    dlg.form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return false;

    quint32 newLoad = 0, newExec = 0;
    QChar letter;
    if (!dlg.addresses(&newLoad, &newExec) || !dlg.letterGiven(m_doc.dfs(side), &letter)) return false;
    const Qt::CheckState lock = dlg.locked->checkState();
    edit->eachOnItsOwn = true;
    for (int i = 0; i < files.size(); ++i) {
        const dw::dfs::File &f = files[i];
        const QString name = dlg.single ? dlg.name->text().trimmed() : f.name;
        const QChar dir = dlg.single && !letter.isNull() ? letter : f.dir;     // several files: moved below
        const bool locked = lock == Qt::PartiallyChecked ? f.locked : lock == Qt::Checked;
        const quint32 load = (dlg.single ? newLoad : f.load) & 0x3FFFF;
        const quint32 exec = (dlg.single ? newExec : f.exec) & 0x3FFFF;
        PropertyChange c;
        c.item = items[i];
        const bool moves = dir != f.dir || name != f.name;
        // every file is written, as the dialog always did; a rename alone is one write (the attributes go with it)
        if (!moves || locked != f.locked || load != f.load || exec != f.exec)
            c.attrs = {{"locked", locked}, {"load", load}, {"exec", exec}};
        if (moves) c.to = dw::fs::Path({QString(dir) + "." + name});
        edit->changes << c;
    }
    if (!dlg.single && !letter.isNull()) moveIntoLetter(sel, letter, edit);
    return true;
}

// A DFS file's change that failed: "D.NAME: <why>", as the dialog always said it (a side that can't be changed, and an
// empty new name, in its words).
QString MainWindow::propertiesItemError(const PropertyChange &c, const QString &err) const {
    const int pane = paneOf(c.item.mount);
    if (pane == PaneDfs0 || pane == PaneDfs1) {
        const QString shown = pathShown(c.item.mount, c.item.path);
        if (err.startsWith("read-only: ")) return shown + ": this side is read-only";
        if (c.moves() && c.to.name().size() == 2 && c.to.name().at(1) == '.') {
            QString why;
            dw::dfs::validName(QString(), &why);
            return shown + ": '': " + why;
        }
    }
    return DiscWindow::propertiesItemError(c, err);
}

// Moves the selected DFS files (either side) into directory `letter`, keeping their names: on DFS that is only a
// rename. A name taken there - by a file not being moved, or by another selected file going to the same place - is
// a clash, listed in *clashes ("$.NAME: D.NAME is taken"); with any clash nothing is moved unless moveOthers is set,
// when the rest are. Files already in that directory stay (a change of the letter's case only is made). Returns the
// number moved. Each move is the kit's change (applyProperties), on its own.
int MainWindow::dfsMoveSelected(QChar letter, bool moveOthers, QStringList *clashes, QStringList *errors) {
    const QVector<FSel> sel = dfsSelected();
    const QVector<int> todo = planDfsMove(sel, letter, clashes);
    if (!clashes->isEmpty() && !moveOthers) return 0;
    int moved = 0;
    for (int k : todo) {
        const FSel &s = sel[k];
        int i = m_doc.dfs(s.side).indexOf(s.dir, s.name);
        QString err = "not found";
        if (!dfsEditable(s.side)) err = "this side is read-only";
        else if (i >= 0) {
            PropertyChange c;
            c.item = Item(m_doc.dfsMount(s.side), dw::fs::Path({QString(s.dir) + "." + s.name}));
            c.to = dw::fs::Path({QString(letter) + "." + s.name});
            if (applyProperties({c}, &err)) { ++moved; continue; }
        }
        *errors << QString("%1: %2").arg(dfsShown(s.side, s.dir, s.name), err);
    }
    return moved;
}

// What a new name typed for a file means: NAME or D.NAME. A NAME alone keeps a DFS file's letter; on an Atom disc it is in
// the default directory, as wherever a name is typed there.
static void readNewName(const QString &typed, const dw::dfs::Disc &disc, QChar *dir, QString *name) {
    QString n = typed.trimmed();
    if (disc.atom() && n.startsWith('.') && typed.startsWith(' ')) n.prepend(' ');       // " .NAME", spelled out
    dw::dfs::splitName(n, dir, name, disc.atom() ? QChar(' ') : *dir);
}

void MainWindow::dfsRename() {
    QList<QTreeWidgetItem *> items = m_dfsTree->selectedItems();
    if (items.size() == 1 && items[0]->data(0, RoleIsRoot).toBool()) { editVolume(m_doc.dfsMount(dfsTargetSide(items[0])), "title"); return; }
    QVector<FSel> sel = dfsSelected();
    if (sel.size() != 1) { statusBar()->showMessage("Select a single file to rename.", 4000); return; }
    int side = sel[0].side;
    const dw::dfs::Disc &disc = m_doc.dfs(side);
    bool ok = false;
    const QString n = QInputDialog::getText(this, "Rename",
                                            disc.atom() ? "New name (NAME for the default directory, or Q.NAME for qualifier Q):"
                                                        : "New name (NAME, or D.NAME to change the directory letter too):",
                                            QLineEdit::Normal, disc.atom() ? disc.shownName(sel[0].dir, sel[0].name) : sel[0].name, &ok);
    if (!ok || n.trimmed().isEmpty()) return;
    QChar nd = sel[0].dir;
    QString nn;
    readNewName(n, disc, &nd, &nn);
    if (m_doc.dfs(side).indexOf(sel[0].dir, sel[0].name) < 0) return;
    renameRow(dw::ui::VolumePane::rowOf(sel[0].item), dw::fs::Path({QString(nd) + "." + nn}));
    updateUi();
}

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

// ================================================ importing, on the kit's import session (step 5l)
//
// Every import ends in importAll, which runs the kit's DiscWindow::importItems (an ImportSession: the core's Importer,
// one transaction per file, nothing undone) with this program's hooks. The rules are the ones this window has always
// had, per pane: names, attributes and the DFS letter rules (placeDfsLetter for ADFS, the single-letter directory
// question for DFS), the "File already exists" questions and the summary with its "Some items could not be added" box,
// every text as before. Host files are read by the core's one host reader (hostImport). What an item is, the hooks ask
// of the item: hostPath set = a host file (its .inf, if any, read again for the numbers, as Add files always did),
// otherwise a file of a disc, read from the item itself (fromAdfs, dfsLetter, acornAddr, itemLocked, adfsFlags). m_run holds what one import needs besides.

// A file or directory of a disc as the import hooks read it, straight from the core's item: the kind of disc it came
// from (sourceFs), its name (a DFS file's without its letter), and the attributes of whichever family it has ("acorn"
// for ADFS and DFS, "fat", any family's "readonly").
static bool fromAdfs(const dw::TransferItem &t) { return t.sourceFs == "adfs"; }
static bool fromDfs(const dw::TransferItem &t) { return t.sourceFs == "dfs"; }
// A tape file (cassette filing system): load and exec as ADFS keeps them; its protected flag (access "E") is dropped
// on a disc, as the owner settled (plan tape.md, question 5): the file arrives readable and writable.
static bool fromCfs(const dw::TransferItem &t) { return t.sourceFs == "cfs"; }

// A DFS file's directory letter and name ("D.NAME": the letter is part of a DFS name). internal (copied in this
// program: a drop from one of its windows, its clipboard): the letter is taken off whenever it isn't $, even one the
// disc shouldn't have. Any other item: $ and its name.
static QChar dfsLetter(const dw::TransferItem &t, bool internal, QString *name) {
    *name = t.name;
    if (!fromDfs(t) || t.name.size() < 3 || t.name[1] != '.') return '$';
    if (!dw::dfs::validDir(t.name[0]) && !(internal && t.name[0] != '$')) return '$';
    *name = t.name.mid(2);
    return t.name[0];
}
static QString itemName(const dw::TransferItem &t, bool internal) {
    QString n;
    dfsLetter(t, internal, &n);
    return n;
}

// Load and exec of an ADFS, DFS or tape file (false: a folder, or not both given).
static bool acornAddr(const dw::TransferItem &t, quint32 *load, quint32 *exec) {
    *load = *exec = 0;
    if (t.isDir || !(fromAdfs(t) || fromDfs(t) || fromCfs(t))) return false;
    const QJsonObject acorn = t.attrs.value("acorn");
    return RetroFiles::parseHex(acorn["load"], load) && RetroFiles::parseHex(acorn["exec"], exec);
}

// ADFS L / DFS locked (the access letters are case-sensitive: lower case is public access); from anything else,
// FAT read-only, an L, or any family's "readonly" (CP/M's).
static bool itemLocked(const dw::TransferItem &t) {
    const QString access = t.attrs.value("acorn").value("access").toString();
    if (fromAdfs(t) || fromDfs(t)) return access.contains('L');
    if (t.attrs.value("fat").value("readonly").toBool() || access.contains('L')) return true;
    for (auto ns = t.attrs.begin(); ns != t.attrs.end(); ++ns)
        if (ns.value()["readonly"].toBool()) return true;
    return false;
}

// An ADFS file's access as Adfs::FlagR.. bits.
static quint8 adfsFlags(const dw::TransferItem &t) {
    const QString access = t.attrs.value("acorn").value("access").toString();
    return quint8((access.contains('R') ? FlagR : 0) | (access.contains('W') ? FlagW : 0) | (access.contains('L') ? FlagL : 0) |
                  (access.contains('E') ? FlagE : 0));
}

// A file of an ADFS directory the single-letter question put into a DFS letter carries the letter in front of its name,
// after a mark that no name has (DirChoice::Into's prefix): the letter (null if none) and the item without it.
static const QChar LetterMark(1);
static QChar takeLetter(dw::TransferItem *t) {
    if (t->name.size() < 2 || t->name[0] != LetterMark) return QChar();
    const QChar l = t->name[1];
    t->name = t->name.mid(2);
    return l;
}

// How messages name an item: a host file by its path, a disc's file by its name there (a DFS file without its letter).
QString MainWindow::importSrc(const dw::TransferItem &item) const {
    if (!item.hostPath.isEmpty()) return item.hostPath;
    dw::TransferItem t = item;
    takeLetter(&t);
    return itemName(t, m_run.internal);
}

// The Importer's "from" of each item (froms[i], then "/kid" for a folder's contents) -> how this program names it.
void MainWindow::mapImportItem(const QString &from, const dw::TransferItem &t) {
    m_run.src[from] = importSrc(t);
    m_run.isDir[from] = t.isDir;
    if (t.hostPath.isEmpty() && !t.isDir) {               // placeDfsLetter named a DFS file "D.NAME"
        QString name;
        const QChar letter = dfsLetter(t, m_run.internal, &name);
        if (fromDfs(t)) m_run.letterSrc[from] = !t.listed.isEmpty() ? t.listed : QString("%1.%2").arg(QString(letter), name);
    }
    for (const dw::TransferItem &k : t.kids) mapImportItem(from + "/" + k.name, k);
}

// A sector (ADFS) or cluster (DOS) the window's rows give, as the kit's path: found by walking the disc's directories.
dw::fs::Path MainWindow::dirPath(int pane, quint32 dir) const {
    if (pane == PaneArc) {                           // ADFS D, E, F: found from $ by its disc address
        const quint32 root = m_doc.arc().rootInd();
        QVector<QPair<quint32, dw::fs::Path>> todo{{root, dw::fs::Path()}};
        while (!todo.isEmpty() && dir != root) {
            const QPair<quint32, dw::fs::Path> at = todo.takeFirst();
            if (at.second.parts.size() > 64) continue;
            Arc::Dir d;
            QString err;
            if (!m_doc.arc().readDir(at.first, &d, &err)) continue;
            for (const Arc::Entry &e : std::as_const(d.entries)) {
                if (!e.isDir()) continue;
                if (e.ind == dir) return at.second.child(e.name());
                todo.append({e.ind, at.second.child(e.name())});
            }
        }
        return dw::fs::Path();
    }
    if (pane == PaneAdfs ? dir == RootSector : (pane != PaneDos || dir == 0)) return dw::fs::Path();
    QVector<QPair<quint32, dw::fs::Path>> todo{{pane == PaneAdfs ? quint32(RootSector) : 0u, dw::fs::Path()}};
    QSet<quint32> seen;
    while (!todo.isEmpty()) {
        const QPair<quint32, dw::fs::Path> at = todo.takeFirst();
        if (seen.contains(at.first) || at.second.parts.size() > 64) continue;
        seen.insert(at.first);
        QString err;
        if (pane == PaneAdfs) {
            Dir d;
            if (!m_img.readDir(at.first, &d, &err)) continue;
            for (const Entry &e : std::as_const(d.entries)) {
                if (!e.isDir()) continue;
                if (e.sin == dir) return at.second.child(e.name());
                todo.append({e.sin, at.second.child(e.name())});
            }
        } else {
            QVector<dw::fat::DEntry> l;
            if (!m_dos.listDir(at.first, &l, &err)) continue;
            for (const dw::fat::DEntry &e : std::as_const(l)) {
                if (!e.isDir() || e.name == "." || e.name == "..") continue;
                if (e.cluster == dir) return at.second.child(e.name);
                todo.append({e.cluster, at.second.child(e.name)});
            }
        }
    }
    return dw::fs::Path();
}

// Host files: .atm files are read by their header onto every pane but DOS (a PC disc takes the file as it is), and
// AtomInPC files by theirs onto an Atom disc when Tools > Read AtomInPC headers is on (series atom).
void MainWindow::hostImport(int pane, quint32 dir, const QStringList &paths, bool useInf) {
    QVector<dw::xfer::HostReadError> problems;
    const bool dfs = pane == PaneDfs0 || pane == PaneDfs1;
    const bool atomInPc = dfs && m_doc.dfs(pane == PaneDfs1 ? 1 : 0).atom() && m_optAtomInPc->isChecked();
    QVector<dw::TransferItem> items = dw::xfer::readHost(paths, acornHostRead(useInf, pane != PaneDos, atomInPc), &problems);
    takeAtomHeaderErrors(&items, &problems);
    applyHostFsText(&items);
    applyAtomHeaders(&items, true);
    importAll(pane, dir, items, problems, false, false);
}

// One import into a pane: what couldn't be read first ("<path>: cannot read (<reason>)"), then the items through the
// kit's session. internal: the items were copied in this program; refreshAll: every pane is made again before the
// summary (the drops between discs, retro-files drops and pastes always did that).
void MainWindow::importAll(int pane, quint32 dir, const QVector<dw::TransferItem> &itemsIn,
                           const QVector<dw::xfer::HostReadError> &readProblems, bool internal, bool refreshAll) {
    m_run = ImportRun();
    m_run.pane = pane;
    m_run.internal = internal;
    m_run.refreshAll = refreshAll;
    QVector<dw::TransferItem> items = itemsIn;
    if (pane == PaneTape && m_doc.cfs() && paneEditable(PaneTape) && !askTapeDuplicates(&items)) return;
    QVector<dw::xfer::ImportError> readErrors;
    for (const dw::xfer::HostReadError &p : readProblems) {
        dw::xfer::ImportError e;
        e.kind = dw::xfer::ImportError::Failed;
        e.message = e.why = QString("%1: cannot read (%2)").arg(p.path, p.reason);
        e.from = p.path;
        readErrors << e;
        m_run.problems << e.message;
    }
    m_run.readErrors = readErrors.size();
    QStringList froms;
    for (int i = 0; i < items.size(); ++i) {
        froms << QString::number(i);
        mapImportItem(froms[i], items[i]);
    }
    importItems(mountOf(pane), dirPath(pane, dir), items, froms, readErrors);
}

// A tape holds any number of files of one name, so a file dropped on it is added at its end (CfsVolume::SameName::Add)
// and only one identical to a file there (the same name, addresses and bytes) is asked about: "Add another copy?".
// The ones answered No are taken out of items (counted in m_run.skipped). false: Cancel, nothing is added.
bool MainWindow::askTapeDuplicates(QVector<dw::TransferItem> *items) {
    Acorn::CfsVolume *v = m_doc.cfs();
    v->setSameName(Acorn::CfsVolume::SameName::Add);
    int all = 0;                                         // 0 ask, 1 add all, 2 skip all
    bool cancelled = false;
    std::function<void(QVector<dw::TransferItem> *)> walk = [&](QVector<dw::TransferItem> *list) {
        for (int k = 0; k < list->size() && !cancelled; ++k) {
            dw::TransferItem &it = (*list)[k];
            if (it.isDir) { walk(&it.kids); continue; }
            const int i = v->identicalTo(it);
            if (i < 0) continue;
            bool add = all == 1 || autoAnswer;
            if (!add && all == 0) {
                const QString text = QString("'%1' is already on the tape, the same file (name, load and exec addresses "
                                             "and contents).\nAdd another copy of\n%2 ?")
                                         .arg(Acorn::Cfs::nameText(v->tapeRead().items[i].file.name), importSrc(it));
                const auto b = QMessageBox::question(this, "File already on the tape", text,
                                                     QMessageBox::Yes | QMessageBox::YesToAll | QMessageBox::No |
                                                         QMessageBox::NoToAll | QMessageBox::Cancel,
                                                     QMessageBox::No);
                if (b == QMessageBox::Cancel) { cancelled = true; return; }
                if (b == QMessageBox::YesToAll) all = 1;
                if (b == QMessageBox::NoToAll) all = 2;
                add = b == QMessageBox::Yes || b == QMessageBox::YesToAll;
            }
            if (!add) { list->removeAt(k--); ++m_run.skipped; }
        }
    };
    walk(items);
    return !cancelled;
}

// A DFS file letter.NAME added under an ADFS directory: in a subdirectory named after the letter (its case kept, one
// already there in either case reused), or (letters ADFS can't have) as X_NAME with a warning, or with Tools > "DFS
// directories become ADFS directories" off, as NAME (DiskWranglerCore's dw::dfs::placeLetter).
void MainWindow::placeDfsLetter(QChar letter, dw::fs::Placement *p) {
    const dw::dfs::LetterPlace place = dw::dfs::placeLetter(letter, p->name, !m_optLetterDirs->isChecked(),
                                                            [](QChar ch) { return isValidNameChar(ch); });
    if (place.how == dw::dfs::LetterPlace::Flat) {
        p->name = sanitizeName(place.name);
        m_run.problems << place.warning;
    }
    if (place.how == dw::dfs::LetterPlace::Subdir) p->dir = p->dir.child(place.subdir);
}

// The words of the summary for an error the Importer met (the old code's texts).
QString MainWindow::importErrorText(const dw::xfer::ImportError &e) const {
    const QString src = m_run.src.value(e.from, e.from), letterSrc = m_run.letterSrc.value(e.from, src);
    const bool dir = m_run.isDir.value(e.from);
    const QString reason = e.message.startsWith(e.path + ": ") ? e.message.mid(e.path.size() + 2) : e.why;
    switch (e.cause) {
    case dw::xfer::ImportError::DirInTheWay:
        return QString("%1: a directory called '%2' already exists there").arg(src, e.name);
    case dw::xfer::ImportError::FileInTheWay:
        return dir ? QString("%1: a file called '%2' already exists there").arg(src, e.name)
                   : QString("%1: a file called '%2' is in the way of directory %2").arg(letterSrc, e.name);
    case dw::xfer::ImportError::MakeDir:
        return QString("%1: %2").arg(dir ? src : letterSrc, reason);
    case dw::xfer::ImportError::Write:
        return QString("%1: %2").arg(src, e.why);
    default:
        return e.message;
    }
}

// A disc's file keeps its letter ($ for one from a disc without letters, or the one the single-letter question gave), a
// host file its .inf's. Which directory $ is on this disc is the volume's to say (an Atom disc: the space).
QString MainWindow::incomingDfsName(int mount, const dw::TransferItem &item) const {
    dw::TransferItem it = item;
    const QChar into = takeLetter(&it);
    QChar dir = '$';
    QString n;
    if (!it.hostPath.isEmpty()) {
        n = it.name;
        if (it.sourceFs == "dfs") { dir = n[0]; n = n.mid(2); }
    } else {
        const QChar letter = dfsLetter(it, m_run.internal, &n);
        dir = fromDfs(it) ? letter : into.isNull() ? QChar('$') : into;
    }
    return static_cast<const dw::dfs::Volume *>(m_doc.disc().volume(mount))->incomingName(it, dir, n);
}

// "Put its files in DFS directory F?" for an ADFS directory called F. False: Cancel.
bool MainWindow::askKeepLetter(int side, const QString &name, bool *keep) {
    const bool atom = m_doc.dfs(side).atom();
    QMessageBox mb(QMessageBox::Question, atom ? "Atom qualifier" : "DFS directory letter",
                   QString(atom ? "'%1' is a single-letter directory.\n\n"
                                  "Put its files under qualifier %1 (%1.NAME)? If not, they go into the default directory."
                                : "'%1' is a single-letter directory.\n\n"
                                  "Put its files in DFS directory %1 (%1.NAME)? If not, they go into $.")
                       .arg(name),
                   QMessageBox::Yes | QMessageBox::YesToAll | QMessageBox::No | QMessageBox::NoToAll | QMessageBox::Cancel, this);
    mb.setDefaultButton(QMessageBox::Yes);
    const int b = mb.exec();
    if (b == QMessageBox::Cancel) return false;
    *keep = b == QMessageBox::Yes || b == QMessageBox::YesToAll;
    if (b == QMessageBox::YesToAll) m_run.letterPolicy = 1;
    if (b == QMessageBox::NoToAll) m_run.letterPolicy = 2;
    return true;
}

dw::ui::ImportHooks MainWindow::importHooks(int mount) {
    dw::ui::ImportHooks h;
    h.options.unlockBeforeReplace = false;           // ADFS, DFS and FAT replace a locked / read-only file themselves
    h.errorHook = [this](const dw::xfer::ImportError &e) {
        m_run.problems << importErrorText(e);
        ++m_run.hooked;
    };
    const int pane = paneOf(mount);
    if (pane == PaneTape) return h;                  // the tape volume's own rules: placeIncoming, fromRetro (cfsvolume.h)
    if (pane == PaneAdfs) {
        h.place = [this](const dw::TransferItem &it, const dw::fs::Path &target) {
            dw::fs::Placement p;
            p.dir = target;
            if (!it.hostPath.isEmpty()) {             // a host file: its name, or its .inf's (which may name a letter)
                QString n = it.name;
                QChar letter;
                if (it.sourceFs == "dfs") { letter = n[0]; n = n.mid(2); }
                p.name = sanitizeName(n);
                if (!letter.isNull() && !it.isDir) placeDfsLetter(letter, &p);
                return p;
            }
            QString name;
            const QChar letter = dfsLetter(it, m_run.internal, &name);
            p.name = fromAdfs(it) ? name : sanitizeName(name);
            if (!it.isDir && fromDfs(it)) placeDfsLetter(letter, &p);
            return p;
        };
        h.attrs = [this](const dw::TransferItem &it, const dw::fs::Entry *replacing) {
            quint32 load = 0, exec = 0;
            quint8 flags = FlagR | FlagW;
            bool given = true;
            if (!it.hostPath.isEmpty()) {             // a host file: its .inf's numbers as they are, else none
                InfData inf;
                given = m_optReadInf->isChecked() && readInf(it.hostPath, &inf);
                if (given) { load = inf.load; exec = inf.exec; flags = inf.flags; }
                else if (it.attrs.contains("acorn")) {   // no .inf: an Atom file's header (applyAtomHeaders) or a HostFS name
                    const QJsonObject a = it.attrs.value("acorn");
                    RetroFiles::parseHex(a["load"], &load);
                    RetroFiles::parseHex(a["exec"], &exec);
                    given = true;
                }
            } else {
                quint32 l = 0, e = 0;
                acornAddr(it, &l, &e);                // (an address not given reads as 0, as it always did)
                if (fromAdfs(it)) {
                    load = l; exec = e; flags = adfsFlags(it);
                } else {
                    if (itemLocked(it)) flags |= FlagL;
                    if (fromDfs(it)) { load = dw::dfs::extendAddr(l); exec = dw::dfs::extendAddr(e); }
                    else if (fromCfs(it)) { load = l; exec = e; }
                }
            }
            if (!given && replacing) {                // a plain file over a file keeps its attributes, L too
                const dw::fs::AttrValues &a = replacing->attrs;
                load = a.value("load").toUInt(); exec = a.value("exec").toUInt();
                flags = quint8((a.value("read").toBool() ? FlagR : 0) | (a.value("write").toBool() ? FlagW : 0) |
                               (a.value("locked").toBool() ? FlagL : 0) | (a.value("execute").toBool() ? FlagE : 0));
            }
            return dw::fs::AttrValues{{"load", load}, {"exec", exec}, {"read", bool(flags & FlagR)}, {"write", bool(flags & FlagW)},
                                      {"locked", bool(flags & FlagL)}, {"execute", bool(flags & FlagE)}};
        };
    } else if (pane == PaneDos) {
        h.place = [this](const dw::TransferItem &it, const dw::fs::Path &target) {
            dw::fs::Placement p;
            p.dir = target;
            p.name = dw::fat::Volume::fromHost(it.hostPath.isEmpty() ? itemName(it, m_run.internal) : it.name, it.isDir);
            return p;
        };
        h.attrs = [](const dw::TransferItem &it, const dw::fs::Entry *) {       // a new entry, read-only if it was
            const bool ro = it.hostPath.isEmpty() && itemLocked(it);
            return dw::fs::AttrValues{{"readonly", ro}, {"hidden", false}, {"system", false}, {"archive", true}};
        };
    } else {
        h.place = [this, mount](const dw::TransferItem &in, const dw::fs::Path &) {
            dw::fs::Placement p;
            p.name = incomingDfsName(mount, in);
            return p;
        };
        h.attrs = [](const dw::TransferItem &in, const dw::fs::Entry *replacing) {
            dw::TransferItem it = in;
            takeLetter(&it);
            quint32 load = 0, exec = 0;
            bool locked = false;
            if (!it.hostPath.isEmpty()) {
                if (!it.sourceFs.isEmpty()) {         // its .inf
                    const QJsonObject a = it.attrs.value("acorn");
                    RetroFiles::parseHex(a["load"], &load);
                    RetroFiles::parseHex(a["exec"], &exec);
                    load &= 0x3FFFF; exec &= 0x3FFFF;
                    locked = a["access"].toString().contains('L');
                } else if (replacing) {               // a plain file over a file keeps its addresses and lock
                    load = replacing->attrs.value("load").toUInt();
                    exec = replacing->attrs.value("exec").toUInt();
                    locked = replacing->attrs.value("locked").toBool();
                }
            } else {
                // DFS keeps 18 bits. Narrowed the same way for every file: a RISC OS stamp can't be told from an address
                // for sure (docs/retro-files-format.md), so never zero one on a guess.
                quint32 l = 0, e = 0;
                if (acornAddr(it, &l, &e)) { load = l & 0x3FFFF; exec = e & 0x3FFFF; }
                locked = itemLocked(it);
            }
            return dw::fs::AttrValues{{"load", load}, {"exec", exec}, {"locked", locked}};
        };
        // An ADFS directory with a one-character name (e.g. $.F) may stand for a DFS directory letter: ask whether its
        // files should go into DFS directory F (F.NAME) rather than $. Other folders: their files go where theirs would.
        h.dirHook = [this, pane](const dw::TransferItem &d, const dw::fs::Path &) {
            dw::xfer::DirChoice ch;
            if (!d.hostPath.isEmpty()) return ch;
            const QString name = d.name;
            if (!(fromAdfs(d) && name.size() == 1 && name[0] != '$' && dw::dfs::validDir(name[0]))) return ch;
            bool keep = m_run.letterPolicy == 1;
            if (m_run.letterPolicy == 0 && !askKeepLetter(pane == PaneDfs1 ? 1 : 0, name, &keep)) {
                ch.action = dw::xfer::DirChoice::Cancel;
                return ch;
            }
            ch.action = dw::xfer::DirChoice::Into;
            ch.prefix = QString(LetterMark) + (keep ? name[0] : QChar('$'));
            return ch;
        };
    }
    return h;
}

// "File already exists": Yes, Yes to all, No, No to all, Cancel, No the default, in each pane's words.
dw::xfer::Conflict MainWindow::askReplace(int mount, const dw::fs::Path &target, const dw::fs::Entry &existing,
                                          const dw::TransferItem &incoming) {
    const int pane = paneOf(mount);
    const QString src = importSrc(incoming);
    QString text;
    if (pane == PaneDfs0 || pane == PaneDfs1) {
        text = QString("'%1' already exists on this disc%2.\nReplace it with\n%3 ?")
                   .arg(pathShown(mount, target), existing.attrs.value("locked").toBool() ? " and is LOCKED" : "", src);
    } else if (pane == PaneDos) {
        text = QString("'%1' already exists in the target directory%2.\nReplace it with\n%3 ?")
                   .arg(target.name(), existing.attrs.value("readonly").toBool() ? " and is READ-ONLY" : "", src);
    } else {
        text = QString("'%1' already exists in the target directory%2.\nReplace it with\n%3 ?")
                   .arg(target.name(), existing.attrs.value("locked").toBool() ? " and is LOCKED" : "", src);
    }
    auto b = QMessageBox::question(this, "File already exists", text,
                                   QMessageBox::Yes | QMessageBox::YesToAll | QMessageBox::No | QMessageBox::NoToAll | QMessageBox::Cancel,
                                   QMessageBox::No);
    if (b == QMessageBox::Cancel) return dw::xfer::Conflict::Cancel;
    if (b == QMessageBox::YesToAll) return dw::xfer::Conflict::ReplaceAll;
    if (b == QMessageBox::NoToAll) return dw::xfer::Conflict::SkipAll;
    return b == QMessageBox::Yes ? dw::xfer::Conflict::Replace : dw::xfer::Conflict::Skip;
}

// After an import (the kit has made the pane's rows again): the status line, and the problems in a box.
void MainWindow::importSummary(const dw::xfer::ImportResult &r) {
    if (m_run.refreshAll && m_run.pane != PaneAdfs) refresh();
    QStringList problems = m_run.problems;
    for (int i = m_run.readErrors; i < r.errors.size() - m_run.hooked; ++i) problems << r.errors[i].message;   // the session's own
    QString msg = QString("Added %1 file(s) and %2 folder(s)").arg(r.added).arg(r.dirs);
    if (r.replaced) msg += QString(", replaced %1").arg(r.replaced);
    if (r.skipped + m_run.skipped) msg += QString(", skipped %1").arg(r.skipped + m_run.skipped);
    msg += problems.isEmpty() ? ". Not saved yet - press Ctrl+S to write to the image."
                              : QString(". %1 problem(s).").arg(problems.size());
    statusBar()->showMessage(msg, 10000);
    if (!problems.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, "Some items could not be added", msg, QMessageBox::Ok, this);
        box.setDetailedText(problems.join("\n"));
        box.exec();
    }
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
    const int n = publishCopy(copied, RetroFiles::dragSpec(extractNames(), QFileInfo(m_doc.path()).fileName(), pane));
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

