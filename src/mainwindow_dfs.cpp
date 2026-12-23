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
#include "mainwindow_p.h"
#include "dragout.h"
#include <diskwrangler/fs/dfs/dfsvolume.h>

#include <QApplication>
#include <QCheckBox>
#include <QDataStream>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QStatusBar>
#include <QSet>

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
