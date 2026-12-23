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
#include <algorithm>
#include <memory>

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

// A tick box for an attribute that `on` of `of` items have: half ticked where they differ.
static QCheckBox *attrBox(const QString &label, int on, int of) {
    auto *box = new QCheckBox(label);
    if (on == 0) box->setCheckState(Qt::Unchecked);
    else if (on == of) box->setCheckState(Qt::Checked);
    else { box->setTristate(true); box->setCheckState(Qt::PartiallyChecked); }
    return box;
}

// What a box says of an item that has the attribute or not: a box left half ticked keeps the item's own.
static bool boxSays(const QCheckBox *box, bool has) {
    return box->checkState() == Qt::PartiallyChecked ? has : box->checkState() == Qt::Checked;
}

static QLineEdit *hexEdit(const QString &text, int digits, QWidget *parent) {
    auto *ed = new QLineEdit(text);
    const QRegularExpression hex(QString("[0-9A-Fa-f]{1,%1}").arg(digits));
    ed->setValidator(new QRegularExpressionValidator(hex, parent));
    return ed;
}

// OK and Cancel at the foot of a Properties form, and the dialog run.
static bool runForm(QDialog *dlg, QFormLayout *form) {
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    return dlg->exec() == QDialog::Accepted;
}

// The entries of these rows, read from their directories.
bool MainWindow::adfsEntries(const QVector<Item> &items, QVector<Entry> *ents, QString *err) const {
    for (const Item &i : items) {
        const QTreeWidgetItem *row = m_tree->findRow(i.mount, i.path);
        const quint32 parent = row ? row->data(0, RoleParent).toUInt() : 0;
        const QString name = row ? row->data(0, RoleName).toString() : i.path.name();
        Dir d;
        const bool read = m_img.readDir(parent, &d, err);
        const int k = read ? d.indexOf(name) : -1;
        if (k < 0) return false;
        ents->append(d.entries[k]);
    }
    return true;
}

bool MainWindow::adfsProperties(const QVector<Item> &items, PropertiesEdit *edit) {
    QVector<Entry> ents;
    QString err;
    if (!adfsEntries(items, &ents, &err)) {
        QMessageBox::warning(this, "Properties", err.isEmpty() ? "Entry not found" : err);
        return false;
    }
    const bool single = ents.size() == 1;
    const bool allDirs = std::all_of(ents.cbegin(), ents.cend(), [](const Entry &e) { return e.isDir(); });
    QDialog dlg(this);
    dlg.setWindowTitle(single ? "Properties - " + ents[0].name() : QString("Properties - %1 items").arg(ents.size()));
    auto *form = new QFormLayout(&dlg);
    QLineEdit *nameEd = nullptr, *loadEd = nullptr, *execEd = nullptr;
    if (single) {
        nameEd = new QLineEdit(ents[0].name());
        nameEd->setMaxLength(MaxNameLen);
        form->addRow("Name:", nameEd);
    }
    struct Attr { int flag; const char *key, *label; };
    const Attr attrs[] = {{Entry::R, "read", "R  - readable"}, {Entry::W, "write", "W  - writable"},
                          {Entry::L, "locked", "L  - locked (cannot be deleted/overwritten)"},
                          {Entry::E, "execute", "E  - execute only"}};
    QVector<QCheckBox *> boxes;
    for (const Attr &a : attrs) {
        const auto on = std::count_if(ents.cbegin(), ents.cend(), [&](const Entry &e) { return e.flag(a.flag); });
        boxes << attrBox(a.label, int(on), ents.size());
        form->addRow(boxes.size() == 1 ? "Attributes:" : "", boxes.last());
    }
    boxes.last()->setEnabled(!allDirs);
    if (single && !ents[0].isDir()) {
        loadEd = hexEdit(hex8(ents[0].load), 8, &dlg);
        execEd = hexEdit(hex8(ents[0].exec), 8, &dlg);
        form->addRow("Load address (hex):", loadEd);
        form->addRow("Exec address (hex):", execEd);
        form->addRow("Length:", new QLabel(QString("%1 bytes (&%2)").arg(ents[0].length).arg(ents[0].length, 0, 16)));
    }
    if (single) form->addRow("Start sector:", new QLabel(QString::number(ents[0].sin)));
    if (!runForm(&dlg, form)) return false;

    for (int i = 0; i < ents.size(); ++i) {
        const Entry &e = ents[i];
        PropertyChange c;
        c.item = items[i];
        // every attribute is given, so the entry is written as it always was; a directory keeps its E
        for (int k = 0; k < boxes.size(); ++k) {
            const Attr &a = attrs[k];
            c.attrs[a.key] = a.flag == Entry::E && e.isDir() ? e.flag(a.flag) : boxSays(boxes[k], e.flag(a.flag));
        }
        if (loadEd) c.attrs["load"] = loadEd->text().toUInt(nullptr, 16);
        if (execEd) c.attrs["exec"] = execEd->text().toUInt(nullptr, 16);
        if (nameEd && nameEd->text().trimmed() != e.name())
            c.to = items[i].path.parent().child(nameEd->text().trimmed());
        edit->changes << c;
    }
    return true;
}

namespace {
// An Archimedes file's load and exec addresses, and for a typed file its type and date as well: the fields of
// Properties for one file.
class ArcFileFields {
public:
    ArcFileFields(const dw::fs::Entry &e, QDialog *dlg, QFormLayout *form);
    void changes(dw::fs::AttrValues *out) const;           // only what the user changed

private:
    struct Hex { const char *key; quint32 was; QLineEdit *edit; };
    void addHex(const char *key, const QString &label, quint32 value, int digits, QDialog *dlg, QFormLayout *form);

    QVector<Hex> m_hex;
    QDateTime m_date;
    QDateTimeEdit *m_dateEdit = nullptr;
};
} // namespace

void ArcFileFields::addHex(const char *key, const QString &label, quint32 value, int digits, QDialog *dlg,
                           QFormLayout *form) {
    auto *ed = hexEdit(QString("%1").arg(value, digits, 16, QChar('0')).toUpper(), digits, dlg);
    form->addRow(label, ed);
    m_hex << Hex{key, value, ed};
}

ArcFileFields::ArcFileFields(const dw::fs::Entry &e, QDialog *dlg, QFormLayout *form) {
    addHex("load", "Load address (hex):", e.attrs.value("load").toUInt(), 8, dlg, form);
    addHex("exec", "Exec address (hex):", e.attrs.value("exec").toUInt(), 8, dlg, form);
    if (e.attrs.contains("type")) {
        addHex("type", "File type (hex):", e.attrs.value("type").toUInt(), 3, dlg, form);
        m_hex.last().edit->setMaxLength(3);
        m_date = e.attrs.value("date").toDateTime();
        // shown to the second: unchanged means unchanged
        if (m_date.isValid()) m_date = m_date.addMSecs(-m_date.time().msec());
        m_dateEdit = new QDateTimeEdit(m_date);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        m_dateEdit->setTimeZone(QTimeZone(QTimeZone::UTC));
#else
        m_dateEdit->setTimeSpec(Qt::UTC);
#endif
        m_dateEdit->setDisplayFormat("yyyy-MM-dd hh:mm:ss");
        form->addRow("Date stamp:", m_dateEdit);
    }
    form->addRow("Length:", new QLabel(QString("%1 bytes (&%2)").arg(e.size).arg(e.size, 0, 16)));
}

void ArcFileFields::changes(dw::fs::AttrValues *out) const {
    for (const Hex &h : m_hex) {
        const quint32 now = h.edit->text().toUInt(nullptr, 16);
        if (now != h.was) (*out)[h.key] = now;
    }
    if (m_dateEdit && m_dateEdit->dateTime() != m_date) (*out)["date"] = m_dateEdit->dateTime();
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
        if (!v || !v->stat(i.path, &e, &err)) {
            QMessageBox::warning(this, "Properties", err.isEmpty() ? "Entry not found" : err);
            return false;
        }
        ents << e;
    }
    const bool single = ents.size() == 1;
    QDialog dlg(this);
    dlg.setWindowTitle(single ? "Properties - " + ents[0].name : QString("Properties - %1 items").arg(ents.size()));
    auto *form = new QFormLayout(&dlg);
    QLineEdit *nameEd = nullptr;
    if (single) {
        nameEd = new QLineEdit(ents[0].name);
        nameEd->setMaxLength(Arc::NameLen);
        form->addRow("Name:", nameEd);
    }
    struct Attr { const char *key, *label; };
    const Attr attrs[] = {{"locked", "L  - locked (cannot be deleted or overwritten)"},
                          {"write", "W  - writable by its owner"}, {"read", "R  - readable by its owner"},
                          {"pubwrite", "w  - writable by others"}, {"pubread", "r  - readable by others"}};
    const auto has = [](const dw::fs::Entry &e, const Attr &a) { return e.attrs.value(a.key).toBool(); };
    QVector<QCheckBox *> boxes;
    for (const Attr &a : attrs) {
        const auto on = std::count_if(ents.cbegin(), ents.cend(), [&](const dw::fs::Entry &e) { return has(e, a); });
        boxes << attrBox(a.label, int(on), ents.size());
        form->addRow(boxes.size() == 1 ? "Access:" : "", boxes.last());
    }
    std::unique_ptr<ArcFileFields> file;
    if (single && !ents[0].isDir()) file.reset(new ArcFileFields(ents[0], &dlg, form));
    if (!runForm(&dlg, form)) return false;
    for (int i = 0; i < ents.size(); ++i) {
        PropertyChange c;
        c.item = items[i];
        for (int k = 0; k < boxes.size(); ++k) c.attrs[attrs[k].key] = boxSays(boxes[k], has(ents[i], attrs[k]));
        if (file) file->changes(&c.attrs);
        if (nameEd && nameEd->text().trimmed() != ents[i].name)
            c.to = items[i].path.parent().child(nameEd->text().trimmed());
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
