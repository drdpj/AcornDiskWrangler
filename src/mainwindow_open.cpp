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
#include <diskwrangler/device/hostfile.h>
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
#include <QInputDialog>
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
        "Disc and tape images, zip files and archives (" + dw::anyCase("*.dat *.img *.ima *.dsk *.hdf *.adf *.adl *.adm *.ads *.ssd *.dsd *.bin *.imd *.td0 *.uef *.zip *.arc *.spk") +
            ");;Tape images (" + dw::anyCase("*.uef") + ");;Zip files and Spark and ArcFS archives (" + dw::anyCase("*.zip *.arc *.spk *,ddc") + ");;All files (*)");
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

// An archive doesn't say that it has a password: some of its files just don't unpack. Asked until they all do, or Cancel:
// it is open either way, with the ones that don't marked in the list.
void MainWindow::askPassword() {
    Acorn::ArchiveVolume *archive = m_doc.archive();
    QString before;
    while (const int locked = archive->lockedFiles()) {
        const QString some = locked == archive->files() ? QString(locked == 1 ? "Its one file doesn't" : "None of its files")
                                                        : QString("%1 of its %2 files don't").arg(locked).arg(archive->files());
        const QString text = before + some + " unpack: damaged, or packed with a password.\n\nPassword (Cancel opens it without):";
        bool ok = false;
        const QString password = QInputDialog::getText(this, archive->shortName() + " archive", text, QLineEdit::Normal, QString(), &ok);
        if (!ok) return;
        const int opened = archive->unlock(password);
        before = opened == 0 ? QString("That password opens none of them.\n\n")
                             : QString("That password opened %1.\n\n").arg(opened);
    }
}

bool MainWindow::openDocument(const QString &path, const dw::fs::Verdict &, const dw::fs::Candidate *pick, int force) {
    const DiskInfo info = pick ? diskInfo(*pick) : m_unknown;
    // the contents can't always tell (e.g. a blank disc): then detection uses the format's usual order
    QString sidesHow = force >= 0 ? "set by hand" : (info.sides.doubleSided() && !info.sidesConfirmed ? "assumed" : "");
    if (info.kind == DiskInfo::AdfsNewMap) {
        QMessageBox::information(this, "Not supported",
                                 info.description + "\n\nAcorn Disk Wrangler opens the ADFS D, E and F floppies, but not "
                                 "E+ and F+ ones or Archimedes hard discs.");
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
    if (m_doc.isArchive()) askPassword();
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
    if (m_doc.isArchive()) {
        statusBar()->showMessage("Opened " + path + " - " + m_doc.info().description + ".  Drag its files onto a disc or into a folder; "
                                 "nothing in the " + (m_doc.isZip() ? "zip" : "archive") + " is changed.", 15000);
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
// Another window with this file open. For Save as and New disc image, which would write over it.
bool MainWindow::openElsewhere(const QString &path) const {
    const auto windows = allWindows();
    for (const MainWindow *w : windows)
        if (w != this && w->m_doc.isOpen() && dw::sameFile(w->m_doc.path(), path)) return true;
    return false;
}

// A tape: UEF, compressed or not (the filter chosen), with the changes, checked.
void MainWindow::saveTapeAsDialog() {
    const QFileInfo fi(m_doc.path());
    const QString gz = "UEF tape, compressed (*.uef)", plain = "UEF tape, uncompressed (*.uef)";
    QString filter = m_doc.tape().gzip() ? gz : plain;
    const QString name = fi.absolutePath() + "/" + fi.completeBaseName() + "-copy." + fi.suffix();
    const QString p = QFileDialog::getSaveFileName(this, "Save as", name, gz + ";;" + plain, &filter);
    if (p.isEmpty()) return;
    if (openElsewhere(p)) { QMessageBox::warning(this, "Save as", "That file is open in another window."); return; }
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = m_doc.saveTapeAs(p, filter == gz, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) { QMessageBox::warning(this, "Save as", "Not saved: " + err); return; }
    refresh();
    updateUi();
}

// The copy's file and kind. Empty: cancelled.
QString MainWindow::askCopyFile(dw::device::Kind *kind) {
    using dw::device::Kind;
    const QFileInfo fi(m_img.path());
    const Kind own = m_img.containerKind();
    const QString base = fi.absolutePath() + "/" + fi.completeBaseName(), copy = base + "-copy." + fi.suffix();
    *kind = own;
    if (!m_doc.convertible())
        return QFileDialog::getSaveFileName(this, "Save as", copy,
                                            QString("Disc image (*.%1);;All files (*)").arg(fi.suffix()));
    const QString imd = "ImageDisk (*.imd)";
    const QString edsk = "Extended DSK image (*.dsk)";
    const QString dsk = "Standard DSK image (*.dsk)";
    // the image's own suffix first: the dialog gives a name the first suffix of the filter chosen
    QStringList suffixes = {"*.adf", "*.adl", "*.adm", "*.ads", "*.ssd", "*.dsd", "*.img", "*.ima", "*.dsk", "*.bin"};
    if (own == Kind::Raw && !fi.suffix().isEmpty()) {
        suffixes.removeAll("*." + fi.suffix().toLower());
        suffixes.prepend("*." + fi.suffix());
    }
    const QString raw = "Raw image (" + suffixes.join(' ') + ")";
    QString filter = own == Kind::Raw ? raw : own == Kind::Dsk ? dsk : own == Kind::Edsk ? edsk : imd;
    const QString start = own == Kind::Td0 ? base + ".imd" : copy;                  // TeleDisk: a writable kind
    const QString p = QFileDialog::getSaveFileName(this, "Save as",
                                                   start,
                                                   QStringList{imd, edsk, dsk, raw}.join(";;"), &filter);
    *kind = filter == imd ? Kind::Imd : filter == edsk ? Kind::Edsk : filter == dsk ? Kind::Dsk : Kind::Raw;
    return p;
}

// Opens the copy in this window, read as this disc was (an Atom disc).
void MainWindow::openCopy(const QString &path) {
    if (!m_readAs.isEmpty()) openNextAs(path, m_readAs);
    openFile(path);
}

// ---------------------------------------------------------------- save as
// A floppy can be saved as ImageDisk, standard or extended DSK, or a raw image (deliberate change 8), through the same
// code as acorndw convert (Adfs::OpenedDisc::writeCopy): the copy is checked, then opened in this window. What the copy
// is comes from the filter chosen, never from the name typed (as in CP/M Disk Wrangler), so the dialog starts on the
// image's own kind. A copy of the image's own kind is made as it always was; a hard disc (and a disc nothing
// recognised) is saved only as a copy of its own kind, in the dialog it always had.
void MainWindow::saveAsDialog() {
    if (m_doc.isTape()) { saveTapeAsDialog(); return; }
    if (!m_img.isOpen()) return;
    dw::device::Kind kind;
    const QString p = askCopyFile(&kind);
    if (p.isEmpty()) return;
    const bool sameKind = kind == m_img.containerKind();
    const QString abs = QFileInfo(p).absoluteFilePath();
    if (dw::sameFile(p, m_img.path())) {                 // under any name: a link to it, another case
        if (sameKind) { save(); return; }
        QMessageBox::warning(this, "Save as", "That is the image's own file. Choose another name for the " +
                                                  dw::device::kindName(kind) + ".");
        return;
    }
    if (openElsewhere(p)) { QMessageBox::warning(this, "Save as", "That file is open in another window."); return; }
    QString err;
    if (!sameKind) {                                     // written with what is staged, checked, then opened
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = m_doc.writeCopy(p, kind, QString(), true, &err);
        QApplication::restoreOverrideCursor();
        if (!ok) { QMessageBox::warning(this, "Save as", "Not saved: " + err); return; }
        m_doc.revert();                                  // the changes are in the copy, which this window now shows
        openCopy(p);
        return;
    }
    if (!m_img.dirty() || !m_img.editable()) {          // nothing to write, or opened read-only: copy, then open the copy
        if (!dw::copyOnto(m_img.path(), p, &err)) {
            QMessageBox::warning(this, "Save as", QString("Not saved: could not copy the image to %1: %2").arg(p, err));
            return;
        }
        openCopy(p);
        return;
    }
    if (!m_img.moveToCopy(p, &err)) { QMessageBox::warning(this, "Save as", err); return; }
    if (!m_readAs.isEmpty()) m_readAsPath = abs;         // the window now shows the copy, read as before
    save();                                              // writes the staged changes into the copy
    updateUi();                                          // title now shows the new name
}

// ---------------------------------------------------------------- new image

namespace {
// The New disc image dialog: a kind of disc (or a tape), its title, its side order, and for the DOS Plus 640K disc
// where to take DOSBOOT (Acorn's boot code) from. What doesn't apply to the kind chosen is hidden or greyed out.
class NewImageDialog : public QDialog {
public:
    explicit NewImageDialog(QWidget *parent);
    int typeIndex() const { return m_type->currentIndex(); }
    const NewDisc::TypeInfo &type() const { return NewDisc::info(NewDisc::Type(m_type->currentData().toInt())); }
    QString title() const { return m_title->text(); }
    bool sequential() const { return type().doubleSided && m_sequential->isChecked(); }
    QString bootSource() const { return m_boot->text(); }

private:
    QWidget *makeSides();
    QWidget *makeBoot(const QString &last);
    void browse();
    void follow();

    QComboBox *m_type;
    QLineEdit *m_title, *m_boot;
    QLabel *m_titleLabel, *m_bootLabel, *m_note;
    QRadioButton *m_sequential;
    QWidget *m_sides, *m_bootBox;
};
} // namespace

NewImageDialog::NewImageDialog(QWidget *parent) : QDialog(parent) {
    const AppSettings st;
    setWindowTitle("New disc image");
    m_type = new QComboBox;
    for (const NewDisc::TypeInfo &t : NewDisc::types()) m_type->addItem(t.name, int(t.type));
    m_type->setCurrentIndex(qBound(0, st.value("newType", 2).toInt(), m_type->count() - 1));
    m_title = new QLineEdit;
    m_titleLabel = new QLabel;
    m_sides = makeSides();
    m_note = new QLabel;
    m_note->setWordWrap(false);         // explicit line breaks: wrapped labels in a form layout get clipped
    m_bootBox = makeBoot(st.value("dosbootSource").toString());
    m_bootLabel = new QLabel("Boot code from:");
    auto *form = new QFormLayout;
    form->addRow("Format:", m_type);
    form->addRow(m_titleLabel, m_title);
    form->addRow("Side order:", m_sides);
    form->addRow(m_bootLabel, m_bootBox);
    form->addRow(m_note);
    connect(m_type, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { follow(); });
    follow();
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *top = new QVBoxLayout(this);
    top->setSizeConstraint(QLayout::SetFixedSize);     // grow and shrink with the (wrapped) note
    top->addLayout(form);
    top->addWidget(bb);
}

QWidget *NewImageDialog::makeSides() {
    auto *interleaved = new QRadioButton("Interleaved: each cylinder's side 0 track, then its side 1 track (usual)");
    m_sequential = new QRadioButton("Sequential: all of side 0, then all of side 1");
    interleaved->setChecked(true);
    auto *box = new QWidget;
    auto *v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(interleaved);
    v->addWidget(m_sequential);
    return box;
}

QWidget *NewImageDialog::makeBoot(const QString &last) {
    auto *box = new QWidget;
    auto *h = new QHBoxLayout(box);
    h->setContentsMargins(0, 0, 0, 0);
    m_boot = new QLineEdit(last);
    auto *button = new QPushButton("Browse...");
    h->addWidget(m_boot, 1);
    h->addWidget(button);
    connect(button, &QPushButton::clicked, this, [this] { browse(); });
    return box;
}

void NewImageDialog::browse() {
    const QString from = m_boot->text().isEmpty() ? AppSettings().value("lastDir").toString() : m_boot->text();
    const QString filter = "DOS Plus 640K disc or DOSBOOT (" + dw::anyCase("*.adl *.adf *.img *.dsk dosboot*") +
                           ");;All files (*)";
    const QString p = QFileDialog::getOpenFileName(this, "DOSBOOT from a DOS Plus 640K disc image, or a DOSBOOT file",
                                                   from, filter);
    if (!p.isEmpty()) m_boot->setText(p);
}

void NewImageDialog::follow() {
    const NewDisc::TypeInfo &t = type();
    const bool tape = t.type == NewDisc::Uef, hybrid = t.type == NewDisc::Acorn640;
    m_titleLabel->setText(QString(t.titleWhat) + ":");
    m_title->setMaxLength(t.titleMax);
    m_titleLabel->setVisible(!tape);                    // a tape has no title and no sides
    m_title->setVisible(!tape);
    m_sides->setEnabled(t.doubleSided);
    m_bootLabel->setVisible(hybrid);
    m_bootBox->setVisible(hybrid);
    m_note->setText(hybrid ? "Set up like Acorn's DOS Plus 640K discs, with no DOS files.\n"
                             "DOSBOOT is Acorn's boot code, so it is copied from a disc you have:\n"
                             "a DOS Plus 640K image (its boot track is copied exactly) or a DOSBOOT file."
                    : tape ? "An empty cassette tape. Files added to it are saved as the BBC Micro saves them,\n"
                             "one after another; their order on the tape can be changed by dragging."
                           : QString());
    m_note->setVisible(!m_note->text().isEmpty());
}

// The new image's file; its name is suggested from the title: "Games Disc" -> "Games Disc.adl". Empty: cancelled.
QString MainWindow::askNewFile(const QString &title, const QString &suffix, bool tape) {
    const QString name = tape || title.trimmed().isEmpty() ? QString("untitled") : dw::hostSafeName(title.trimmed());
    const QString path = QFileDialog::getSaveFileName(
        this, tape ? "Create tape image" : "Create disc image",
        AppSettings().value("lastDir").toString() + "/" + name + "." + suffix,
        QString("%1 (*.%2);;All files (*)").arg(tape ? "Tape image" : "Disc image", suffix));
    return path.isEmpty() ? path : withExtension("New disc image", path, suffix);
}

void MainWindow::newImageDialog() {
    NewImageDialog dlg(this);
    if (dlg.exec() != QDialog::Accepted) return;
    AppSettings st;
    st.setValue("newType", dlg.typeIndex());
    if (!dlg.bootSource().isEmpty()) st.setValue("dosbootSource", dlg.bootSource());

    const NewDisc::TypeInfo &t = dlg.type();
    const bool tape = t.type == NewDisc::Uef;
    const QString path = askNewFile(dlg.title(), t.suffix, tape);
    if (path.isEmpty()) return;
    const bool openHere = m_doc.isOpen() && dw::sameFile(m_doc.path(), path);
    if (openHere || openElsewhere(path)) {
        QMessageBox::warning(this, "New disc image", "That file is open in another window. Close it first, or choose another name.");
        return;
    }
    QString err;
    if (!NewDisc::create(path, t.type, tape ? QString() : dlg.title(), dlg.sequential(), &err, dlg.bootSource())) {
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
