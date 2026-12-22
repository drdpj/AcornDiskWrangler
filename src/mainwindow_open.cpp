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
// mainwindow_open.cpp - opening a disc, the side order and the Atom reading, Save As, a new image, Save and Revert.
#include "mainwindow.h"
#include <diskwrangler/app/appsettings.h>
#include "mainwindow_p.h"
#include "newdisc.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QPushButton>
#include <QDialog>
#include <QRadioButton>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QStatusBar>
#include <QTabWidget>

using namespace Adfs;

// Every main window, oldest first (the kit's list of its windows, the ones that are this program's).
static QList<MainWindow *> allWindows() {
    QList<MainWindow *> l;
    const auto all = dw::ui::DiscWindow::all();
    for (dw::ui::DiscWindow *w : all)
        if (auto *m = qobject_cast<MainWindow *>(w)) l << m;
    return l;
}

// ---------------------------------------------------------------- open/save

bool MainWindow::confirmDiscard() {
    if (!m_doc.dirty()) return true;
    auto b = QMessageBox::question(this, "Unsaved changes",
                                   "The image has unsaved changes. Save them first?",
                                   QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
                                   QMessageBox::Save);
    if (b == QMessageBox::Cancel) return false;
    if (b == QMessageBox::Save) return save();
    return true;
}

void MainWindow::openDialog() {
    AppSettings s;
    QString p = QFileDialog::getOpenFileName(
        this, "Open disc image", s.value("lastDir").toString(),
        "Disc and tape images (" + dw::anyCase("*.dat *.img *.ima *.dsk *.hdf *.adf *.adl *.adm *.ads *.ssd *.dsd *.bin *.imd *.td0 *.uef") +
            ");;Tape images (" + dw::anyCase("*.uef") + ");;All files (*)");
    if (p.isEmpty()) return;
    openInWindow(p);                            // each disc lives in its own window, so they can be dragged between
}

// Each disc in its own window (Open..., New disc image, dropped images): a new one, closed again if the disc didn't open.
dw::ui::DiscWindow *MainWindow::createWindow() { return makeWindow<MainWindow>(); }

// ---------------------------------------------------------------- opening, on the kit's open pipeline (openFile)
// confirmDiscard (beforeOpen) -> detectImage -> the kit asks when two readings are equally likely, and hands a CP/M
// disc to CP/M Disk Wrangler (handOverMessage: this program's words) -> openDocument -> afterOpen (the notices).

// Readings asked for before the file is opened (openNextAs): absolute path -> fsId.
static QHash<QString, QString> &pendingReadings() {
    static QHash<QString, QString> h;
    return h;
}

void MainWindow::openNextAs(const QString &path, const QString &fsId) {
    pendingReadings()[QFileInfo(path).absoluteFilePath()] = fsId;
}

bool MainWindow::detectImage(const QString &path, int force, dw::fs::Verdict *verdict) {
    m_unknown = DiskInfo();
    *verdict = detectCandidates(path, force, &m_unknown);     // never refuses: a file nothing reads is opened as ADFS
    // the reading asked for (Tools > Read as Acorn Atom DOS, a new Atom disc): it holds for this file in this window
    const QString abs = QFileInfo(path).absoluteFilePath();
    if (pendingReadings().contains(abs)) { m_readAs = pendingReadings().take(abs); m_readAsPath = abs; }
    else if (abs != m_readAsPath) { m_readAs.clear(); m_readAsPath.clear(); }
    if (!m_readAs.isEmpty()) {
        for (int i = 0; i < verdict->ranked.size(); ++i) {
            if (verdict->ranked[i].fsId != m_readAs || verdict->ranked[i].foreign()) continue;
            verdict->ranked.move(i, 0);
            verdict->best = 0;
            verdict->rival = -1;
            verdict->action = dw::fs::Verdict::Open;
            break;
        }
    }
    return true;
}

dw::ui::DiscWindow::NotOpened MainWindow::handOverMessage(const QString &, const dw::fs::Verdict &, const dw::fs::Candidate &pick) const {
    // CP/M discs are CP/M Disk Wrangler's: the kit starts it with the image, or shows this (with where to get it)
    const DiskInfo info = diskInfo(pick);
    const QString why = info.kind == DiskInfo::AcornCpm
        ? "Its DFS catalogue holds only $.CPMDISC, a locked file that keeps DFS off the CP/M files."
        : "Its files are CP/M files, kept in Torch's own filesystem.";
    NotOpened m;
    m.title = "A CP/M disc";
    m.startedTitle = "A CP/M disc";
    m.text = info.description + "\n\n" + why + " Open it with " + pick.owner.name + " (github.com/drdpj/CPMDiskWrangler).";
    return m;
}

bool MainWindow::openDocument(const QString &path, const dw::fs::Verdict &, const dw::fs::Candidate *pick, int force) {
    const DiskInfo info = pick ? diskInfo(*pick) : m_unknown;
    // the contents can't always tell (e.g. a blank disc): then detection uses the format's usual order
    QString sidesHow = force >= 0 ? "set by hand" : (info.sides.doubleSided() && !info.sidesConfirmed ? "assumed" : "");
    if (info.kind == DiskInfo::AdfsNewMap) {
        QMessageBox::information(this, "Not supported",
                                 info.description + "\n\nADFS D/E (new map) discs are not supported yet.");
        return false;
    }
    if (info.kind == DiskInfo::ForeignTape) {
        QMessageBox::information(this, "Not an Acorn tape",
                                 "This is " + info.description + ".\n\nAcorn Disk Wrangler reads BBC Micro and Electron "
                                 "tapes (UEF files); no program of the family reads this kind of tape yet.");
        return false;
    }
    QString err;
    if (!m_doc.open(path, info, &err)) {        // the document: the image and its mounts (an unknown disc as ADFS)
        QMessageBox::critical(this, "Cannot open image", err);
        refresh(); updateUi();
        return false;
    }
    m_opened = info;
    m_sidesHow = info.sides.doubleSided() ? sidesHow : QString();
    AppSettings().setValue("lastDir", QFileInfo(path).absolutePath());
    refresh();
    if (m_dos.attached()) {
        Report dr = m_dos.check();
        m_doc.setDosOk(dr.ok());
        if (!dr.ok())
            showReport("DOS volume has errors",
                       "The DOS filesystem has structural errors, so it can be browsed but not changed.", dr, true);
    }
    for (int s = 0; s < 2; ++s)
        if (m_doc.dfs(s).attached()) {
            Report dr = m_doc.dfs(s).check();
            m_doc.setDfsOk(s, dr.ok());
            if (!dr.ok())
                showReport(m_doc.dfsDriveName(s) + " has errors",
                           QString("This %1 catalogue has errors, so the drive can be browsed but not changed.").arg(atomDisc() ? "Atom" : "DFS"), dr, true);
        }
    m_tabs->setCurrentIndex(0);
    updateUi();
    return true;
}

// The read-only notices and the status line once a disc is open (no refresh: openDocument has made the rows).
void MainWindow::afterOpen(const QString &path) {
    const DiskInfo &info = m_opened;
    QString pad;
    if (m_img.needsPadding())
        pad = QString("  NOTE: the image file is %1 bytes shorter than a full disc; it will be padded with zeros when saved.")
                  .arg(m_img.fullSize() - m_img.fileSize());
    const Report &r = m_img.openReport();
    if (m_doc.isTape()) {
        const Acorn::Cfs::Tape &t = m_doc.cfs()->tapeRead();
        int bad = 0;
        for (const Acorn::Cfs::Item &i : t.items) if (i.type == Acorn::Cfs::Item::FileItem && !i.file.problems.isEmpty()) ++bad;
        const QString ro = m_doc.readOnlyWhy(m_doc.tapeMount());
        statusBar()->showMessage("Opened " + path + " - " + info.description +
                                     (bad ? QString(", %1 with problems - see Tools > Check.").arg(bad) : QString(".")) +
                                     (ro.isEmpty() ? QString("  Files dropped on it are added at the end; drag them to change the order.")
                                                   : "  Read-only: " + ro + "."), 15000);
        return;
    }
    if (m_img.isAdfs() && !r.ok()) {
        showReport("Image failed validation",
                   "This image's free space map / directory structure is damaged, so it has been opened "
                   "READ-ONLY. Nothing can be added or changed until it has been repaired.", r, true);
    } else if (!m_img.editable()) {
        QMessageBox::information(this, "Read-only", m_img.containerKind() == dw::device::Kind::Td0
                                     ? "TeleDisk images can only be read, so it has been opened read-only. Files can be copied from it."
                                     : "The image file is not writable, so it has been opened read-only.");
    } else if (m_img.isAdfs() && !r.warnings.isEmpty() && info.kind != DiskInfo::AdfsDosHybrid) {
        statusBar()->showMessage("Opened with warnings - see Tools > Check." + pad, 15000);
    } else {
        QString sides;
        if (m_sidesHow == "assumed")
            sides = "  The side order can't be told from the contents, so the usual order (interleaved) is used - Tools > Side order to change.";
        statusBar()->showMessage("Opened " + path + " - " + (info.description.isEmpty() ? QString("ADFS") : info.description) + "." + pad + sides, 15000);
    }
}

// ---------------------------------------------------------------- side order

bool MainWindow::readWithSideOrder(bool sequential) {
    if (!m_img.isOpen() || !m_img.sideLayout().doubleSided() || !m_img.isRawFile()) return false;
    if (m_img.sideLayout().sequential == sequential && !m_img.convertPending()) { updateUi(); return true; }
    bool ok = openFile(m_img.path(), sequential ? 1 : 0);   // read again, the order given (nothing is written)
    updateUi();
    return ok;
}

bool MainWindow::atomDisc() const {
    return m_doc.isOpen() && !m_doc.isTape() && m_doc.dfs(0).attached() && m_doc.dfs(0).atom();
}

bool MainWindow::readAsAtom(bool atom) {
    if (!m_doc.isOpen() || m_doc.isTape() || !m_doc.dfs(0).attached()) { updateUi(); return false; }
    if (atomDisc() == atom) { updateUi(); return true; }
    const dw::device::SideOrder &sl = m_img.sideLayout();
    const int force = sl.doubleSided() && m_img.isRawFile() ? (sl.sequential ? 1 : 0) : -1;   // the side order kept
    const QString path = m_img.path();
    openNextAs(path, atom ? "atom" : "dfs");
    const bool ok = openFile(path, force);              // read again (nothing is written; unsaved changes are asked about)
    pendingReadings().remove(QFileInfo(path).absoluteFilePath());   // not taken when the open was cancelled
    updateUi();
    return ok && atomDisc() == atom;
}

bool MainWindow::convertSideOrder(bool toSequential, bool confirm) {
    if (!m_img.isOpen() || !m_img.sideLayout().doubleSided() || !m_img.isRawFile()) return false;
    if (confirm) {
        QString to = toSequential ? "sequentially (all of side 0, then all of side 1)"
                                  : "interleaved (each cylinder's side 0 track, then its side 1 track)";
        if (QMessageBox::question(this, "Convert side order",
                                  "Rewrite the image file with its two sides stored " + to + "?\n\n"
                                  "The disc's contents don't change, only the order of the tracks in the file. "
                                  "Use this when an emulator or tool expects the other order.\n\n"
                                  "It is done when you save; Revert cancels it.") != QMessageBox::Yes)
            return false;
    }
    QString err;
    if (!m_doc.setConvertSides(toSequential, &err)) {
        QMessageBox::warning(this, "Convert side order", err);
        return false;
    }
    updateUi();
    return true;
}
// ---------------------------------------------------------------- save as
// A floppy can be saved as ImageDisk, standard or extended DSK, or a raw image (deliberate change 8), through the same
// code as acorndw convert (Adfs::OpenedDisc::writeCopy): the copy is checked, then opened in this window. What the copy
// is comes from the filter chosen, never from the name typed (as in CP/M Disk Wrangler), so the dialog starts on the
// image's own kind. A copy of the image's own kind is made as it always was; a hard disc (and a disc nothing
// recognised) is saved only as a copy of its own kind, in the dialog it always had.
void MainWindow::saveAsDialog() {
    if (m_doc.isTape()) {                                // UEF, compressed or not (the filter chosen), with the changes, checked
        QFileInfo fi(m_doc.path());
        const QString gz = "UEF tape, compressed (*.uef)", plain = "UEF tape, uncompressed (*.uef)";
        QString filter = m_doc.tape().gzip() ? gz : plain;
        const QString p = QFileDialog::getSaveFileName(this, "Save as", fi.absolutePath() + "/" + fi.completeBaseName() + "-copy." + fi.suffix(),
                                                       gz + ";;" + plain, &filter);
        if (p.isEmpty()) return;
        const QString abs = QFileInfo(p).absoluteFilePath();
        const auto windows = allWindows();
        for (MainWindow *w : windows)
            if (w != this && w->m_doc.isOpen() && QFileInfo(w->m_doc.path()).absoluteFilePath() == abs) {
                QMessageBox::warning(this, "Save as", "That file is open in another window."); return; }
        QString err;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = m_doc.saveTapeAs(p, filter == gz, &err);
        QApplication::restoreOverrideCursor();
        if (!ok) { QMessageBox::warning(this, "Save as", "Not saved: " + err); return; }
        refresh(); updateUi();
        return;
    }
    if (!m_img.isOpen()) return;
    using dw::device::Kind;
    QFileInfo fi(m_img.path());
    const Kind own = m_img.containerKind();
    Kind kind = own;
    QString p;
    if (!m_doc.convertible()) {
        p = QFileDialog::getSaveFileName(this, "Save as", fi.absolutePath() + "/" + fi.completeBaseName() + "-copy." + fi.suffix(),
                                         QString("Disc image (*.%1);;All files (*)").arg(fi.suffix()));
    } else {
        const QString imd = "ImageDisk (*.imd)";
        const QString edsk = "Extended DSK image (*.dsk)";
        const QString dsk = "Standard DSK image (*.dsk)";
        // the image's own suffix first: the dialog gives a name the first suffix of the filter chosen
        QStringList rawSuffixes = {"*.adf", "*.adl", "*.adm", "*.ads", "*.ssd", "*.dsd", "*.img", "*.ima", "*.dsk", "*.bin"};
        if (own == Kind::Raw && !fi.suffix().isEmpty()) {
            rawSuffixes.removeAll("*." + fi.suffix().toLower());
            rawSuffixes.prepend("*." + fi.suffix());
        }
        const QString raw = "Raw image (" + rawSuffixes.join(' ') + ")";
        QString filter = own == Kind::Raw ? raw : own == Kind::Dsk ? dsk : own == Kind::Edsk ? edsk : imd;
        const QString name = own == Kind::Td0 ? fi.completeBaseName() + ".imd"                // TeleDisk: a writable kind
                                              : fi.completeBaseName() + "-copy." + fi.suffix();
        p = QFileDialog::getSaveFileName(this, "Save as", fi.absolutePath() + "/" + name,
                                         QStringList{imd, edsk, dsk, raw}.join(";;"), &filter);
        kind = filter == imd ? Kind::Imd : filter == edsk ? Kind::Edsk : filter == dsk ? Kind::Dsk : Kind::Raw;
    }
    if (p.isEmpty()) return;
    QString abs = QFileInfo(p).absoluteFilePath();
    if (abs == fi.absoluteFilePath()) {
        if (kind == own) { save(); return; }
        QMessageBox::warning(this, "Save as", "That is the image's own file. Choose another name for the " + dw::device::kindName(kind) + ".");
        return;
    }
    const auto windows = allWindows();
    for (MainWindow *w : windows)
        if (w != this && w->m_doc.isOpen() && QFileInfo(w->m_doc.path()).absoluteFilePath() == abs) {
            QMessageBox::warning(this, "Save as", "That file is open in another window."); return; }
    QString err;
    if (kind != own) {                                   // another kind: written with what is staged, checked, then opened
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = m_doc.writeCopy(p, kind, QString(), true, &err);
        QApplication::restoreOverrideCursor();
        if (!ok) { QMessageBox::warning(this, "Save as", "Not saved: " + err); return; }
        m_doc.revert();                                  // the changes are in the copy, which this window now shows
        if (!m_readAs.isEmpty()) openNextAs(p, m_readAs);  // read as this disc was (an Atom disc)
        openFile(p);
        return;
    }
    if (!m_img.dirty() || !m_img.editable()) {          // nothing to write, or opened read-only: copy, then open the copy
        if (!QFile::exists(p) || QFile::remove(p)) QFile::copy(m_img.path(), p);
        QFile(p).setPermissions(QFile(p).permissions() | QFile::WriteOwner);
        if (!m_readAs.isEmpty()) openNextAs(p, m_readAs);
        openFile(p);
        return;
    }
    if (!m_img.moveToCopy(p, &err)) { QMessageBox::warning(this, "Save as", err); return; }
    if (!m_readAs.isEmpty()) m_readAsPath = abs;         // the window now shows the copy, read as before
    save();                                              // writes the staged changes into the copy
    updateUi();                                          // title now shows the new name
}

// ---------------------------------------------------------------- new image

void MainWindow::newImageDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("New disc image");
    auto *form = new QFormLayout;
    auto *type = new QComboBox;
    for (const NewDisc::TypeInfo &t : NewDisc::types()) type->addItem(t.name, int(t.type));
    AppSettings st;
    type->setCurrentIndex(qBound(0, st.value("newType", 2).toInt(), type->count() - 1));
    auto *title = new QLineEdit;
    auto *titleLabel = new QLabel;
    auto *il = new QRadioButton("Interleaved: each cylinder's side 0 track, then its side 1 track (usual)");
    auto *seq = new QRadioButton("Sequential: all of side 0, then all of side 1");
    il->setChecked(true);
    auto *sideBox = new QWidget;
    auto *sv = new QVBoxLayout(sideBox);
    sv->setContentsMargins(0, 0, 0, 0);
    sv->addWidget(il);
    sv->addWidget(seq);
    auto *note = new QLabel;
    note->setWordWrap(false);         // explicit line breaks: wrapped labels in a form layout get clipped
    // DOS Plus 640K: where to take DOSBOOT (Acorn's boot code) from
    auto *bootBox = new QWidget;
    auto *bh = new QHBoxLayout(bootBox);
    bh->setContentsMargins(0, 0, 0, 0);
    auto *boot = new QLineEdit(st.value("dosbootSource").toString());
    auto *browse = new QPushButton("Browse...");
    bh->addWidget(boot, 1);
    bh->addWidget(browse);
    auto *bootLabel = new QLabel("Boot code from:");
    connect(browse, &QPushButton::clicked, &dlg, [&] {
        QString p = QFileDialog::getOpenFileName(&dlg, "DOSBOOT from a DOS Plus 640K disc image, or a DOSBOOT file",
                                                 boot->text().isEmpty() ? st.value("lastDir").toString() : boot->text(),
                                                 "DOS Plus 640K disc or DOSBOOT (" + dw::anyCase("*.adl *.adf *.img *.dsk dosboot*") + ");;All files (*)");
        if (!p.isEmpty()) boot->setText(p);
    });
    form->addRow("Format:", type);
    form->addRow(titleLabel, title);
    form->addRow("Side order:", sideBox);
    form->addRow(bootLabel, bootBox);
    form->addRow(note);
    auto upd = [&] {
        const NewDisc::TypeInfo &t = NewDisc::info(NewDisc::Type(type->currentData().toInt()));
        titleLabel->setText(QString(t.titleWhat) + ":");
        title->setMaxLength(t.titleMax);
        const bool tape = t.type == NewDisc::Uef;           // a tape has no title and no sides
        titleLabel->setVisible(!tape);
        title->setVisible(!tape);
        sideBox->setEnabled(t.doubleSided);
        bool hyb = t.type == NewDisc::Acorn640;
        bootLabel->setVisible(hyb);
        bootBox->setVisible(hyb);
        note->setText(hyb ? "Set up like Acorn's DOS Plus 640K discs, with no DOS files.\n"
                            "DOSBOOT is Acorn's boot code, so it is copied from a disc you have:\n"
                            "a DOS Plus 640K image (its boot track is copied exactly) or a DOSBOOT file."
                      : tape ? "An empty cassette tape. Files added to it are saved as the BBC Micro saves them,\n"
                               "one after another; their order on the tape can be changed by dragging."
                             : QString());
        note->setVisible(!note->text().isEmpty());
    };
    connect(type, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, upd);
    upd();
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *top = new QVBoxLayout(&dlg);
    top->setSizeConstraint(QLayout::SetFixedSize);     // grow and shrink with the (wrapped) note
    top->addLayout(form);
    top->addWidget(bb);
    if (dlg.exec() != QDialog::Accepted) return;
    st.setValue("newType", type->currentIndex());
    if (!boot->text().isEmpty()) st.setValue("dosbootSource", boot->text());

    const NewDisc::TypeInfo &t = NewDisc::info(NewDisc::Type(type->currentData().toInt()));
    QString ext = t.suffix;
    // suggest a file name from the title: "Games Disc" -> "Games Disc.adl"
    const bool tape = t.type == NewDisc::Uef;
    QString base = tape || title->text().trimmed().isEmpty() ? QString("untitled") : dw::hostSafeName(title->text().trimmed());
    QString path = QFileDialog::getSaveFileName(this, tape ? "Create tape image" : "Create disc image",
                                                st.value("lastDir").toString() + "/" + base + "." + ext,
                                                QString("%1 (*.%2);;All files (*)").arg(tape ? "Tape image" : "Disc image", ext));
    if (path.isEmpty()) return;
    path = withExtension("New disc image", path, ext);
    if (path.isEmpty()) return;
    QString abs = QFileInfo(path).absoluteFilePath();
    const auto windows = allWindows();
    for (MainWindow *w : windows)
        if (w->m_doc.isOpen() && QFileInfo(w->m_doc.path()).absoluteFilePath() == abs) {
            QMessageBox::warning(this, "New disc image", "That file is open in another window. Close it first, or choose another name.");
            return;
        }
    bool sequential = t.doubleSided && seq->isChecked();
    QString err;
    if (!NewDisc::create(path, t.type, tape ? QString() : title->text(), sequential, &err, boot->text())) {
        QMessageBox::critical(this, "New disc image", "Could not create the image:\n" + err);
        return;
    }
    st.setValue("lastDir", QFileInfo(path).absolutePath());
    if (NewDisc::isAtom(t.type)) openNextAs(path, "atom");   // a blank Atom disc looks like a blank DFS disc
    openInWindow(path);                          // in this window if it is empty, else in a new one
}

bool MainWindow::save() {
    if (!m_doc.isOpen() || !(m_doc.dirty() || m_img.needsPadding())) return true;
    QString err;
    bool converting = m_doc.convertPending();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    bool ok = m_doc.save(&err, m_optBackup->isChecked());   // the document's checked save (the volumes it touches)
    QApplication::restoreOverrideCursor();
    if (converting && !m_doc.convertPending()) m_sidesHow.clear();   // the file's side order changed (the document has it)
    if (!ok) {
        QMessageBox::critical(this, "Save failed", err);
        refresh(); updateUi();
        return false;
    }
    refresh(); updateUi();
    statusBar()->showMessage(m_doc.isTape() ? "Saved. The tape was read back: the same files."
                                            : "Saved. Free space map and directories re-checked: OK.", 6000);
    return true;
}

void MainWindow::revert() {
    if (!m_doc.dirty()) return;
    if (QMessageBox::question(this, "Revert", "Discard all unsaved changes?") != QMessageBox::Yes) return;
    m_doc.revert();
    refresh(); updateUi();
}
