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
// mainwindow_props.cpp - Properties of ADFS, Archimedes and tape files, the boot option and the disc's name.
#include "mainwindow.h"
#include "mainwindow_p.h"

#include <QCheckBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QRegularExpression>
#include <QRegularExpressionValidator>

using namespace Adfs;

// ---------------------------------------------------------------- boot option

int MainWindow::bootOption() const {
    if (!m_img.isOpen() || dosActive()) return -1;
    if (arcActive()) return m_doc.arc().bootOption();
    int ds = dfsSide();
    if (ds >= 0) return m_doc.dfs(ds).attached() ? m_doc.dfs(ds).bootOption() : -1;
    return m_img.isAdfs() ? m_img.bootOption() : -1;
}

// The volume whose boot option the pane in use shows.
int MainWindow::bootMount() const {
    const int ds = dfsSide();
    return ds >= 0 ? m_doc.dfsMount(ds) : arcActive() ? m_doc.arcMount() : m_doc.adfsMount();
}

// The disc's boot option on the kit's pattern for a disc's own attributes (5f): the program's dialog says the value
// (volumeEditor), the kit checks the mount is writable, changes it in one transaction and refreshes.
bool MainWindow::setBootOption(int opt) {
    QString err;
    const int ds = dfsSide();
    if (dosActive() || !m_img.isOpen()) err = "DOS discs have no boot option";
    else if (ds >= 0 && !dfsEditable(ds)) err = QString("this %1 drive is read-only").arg(atomDisc() ? "Atom" : "DFS");
    const int mount = bootMount();
    bool ok = err.isEmpty() && applyVolumeAttrs(mount, {{"boot", opt}}, &err);
    if (!ok) message("Boot option", err);
    refreshChanged({mount});
    return ok;
}

void MainWindow::bootOptionDialog() {
    if (bootOption() < 0) return;
    editVolume(bootMount(), "boot");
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
