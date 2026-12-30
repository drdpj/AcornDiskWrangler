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
// mainwindow_import.cpp - everything brought onto a disc or a tape: host files, and files of other discs.
#include "mainwindow.h"
#include "mainwindow_p.h"
#include "dragout.h"
#include <diskwrangler/fs/dfs/dfsvolume.h>

#include <QAction>
#include <QMessageBox>
#include <QStatusBar>
#include <QPair>
#include <QSet>

using namespace Adfs;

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

dw::fs::Placement MainWindow::placeInAdfs(const dw::TransferItem &it, const dw::fs::Path &target) {
    dw::fs::Placement p;
    p.dir = target;
    if (!it.hostPath.isEmpty()) {                 // a host file: its name, or its .inf's (which may name a letter)
        QString n = it.name;
        QChar letter;
        if (it.sourceFs == "dfs") {
            letter = n[0];
            n = n.mid(2);
        }
        p.name = sanitizeName(n);
        if (!letter.isNull() && !it.isDir) placeDfsLetter(letter, &p);
        return p;
    }
    QString name;
    const QChar letter = dfsLetter(it, m_run.internal, &name);
    p.name = fromAdfs(it) && isValidName(name) ? name : sanitizeName(name);     // (a zip can hold longer names)
    if (!it.isDir && fromDfs(it)) placeDfsLetter(letter, &p);
    return p;
}

// A file's attributes on ADFS. A host file: its .inf's numbers as they are (readInfs: they are read), else an Atom
// file's header's (applyAtomHeaders) or a HostFS name's; else, over a file already there, that one's, L too.
static dw::fs::AttrValues adfsAttrs(const dw::TransferItem &it, const dw::fs::Entry *replacing, bool readInfs) {
    quint32 load = 0, exec = 0;
    quint8 flags = FlagR | FlagW;
    InfData inf;
    if (it.hostPath.isEmpty()) {
        quint32 l = 0, e = 0;
        acornAddr(it, &l, &e);                    // (an address not given reads as 0, as it always did)
        if (fromAdfs(it)) flags = adfsFlags(it);
        else if (itemLocked(it)) flags |= FlagL;
        if (fromAdfs(it) || fromCfs(it)) {
            load = l;
            exec = e;
        } else if (fromDfs(it)) {
            load = dw::dfs::extendAddr(l);
            exec = dw::dfs::extendAddr(e);
        }
    } else if (readInfs && readInf(it.hostPath, &inf)) {
        load = inf.load;
        exec = inf.exec;
        flags = inf.flags;
    } else if (it.attrs.contains("acorn")) {
        const QJsonObject a = it.attrs.value("acorn");
        RetroFiles::parseHex(a["load"], &load);
        RetroFiles::parseHex(a["exec"], &exec);
    } else if (replacing) {
        const dw::fs::AttrValues &a = replacing->attrs;
        load = a.value("load").toUInt();
        exec = a.value("exec").toUInt();
        flags = quint8((a.value("read").toBool() ? FlagR : 0) | (a.value("write").toBool() ? FlagW : 0) |
                       (a.value("locked").toBool() ? FlagL : 0) | (a.value("execute").toBool() ? FlagE : 0));
    }
    return {{"load", load}, {"exec", exec}, {"read", bool(flags & FlagR)}, {"write", bool(flags & FlagW)},
            {"locked", bool(flags & FlagL)}, {"execute", bool(flags & FlagE)}};
}

// A file's attributes on DFS, which keeps 18 bits of an address. Narrowed the same way for every file: a RISC OS stamp
// can't be told from an address for sure (docs/retro-files-format.md), so never zero one on a guess.
static dw::fs::AttrValues dfsAttrs(const dw::TransferItem &in, const dw::fs::Entry *replacing) {
    dw::TransferItem it = in;
    takeLetter(&it);
    quint32 load = 0, exec = 0;
    bool locked = false;
    if (it.hostPath.isEmpty()) {
        quint32 l = 0, e = 0;
        if (acornAddr(it, &l, &e)) {
            load = l & 0x3FFFF;
            exec = e & 0x3FFFF;
        }
        locked = itemLocked(it);
    } else if (!it.sourceFs.isEmpty()) {          // a host file's .inf
        const QJsonObject a = it.attrs.value("acorn");
        RetroFiles::parseHex(a["load"], &load);
        RetroFiles::parseHex(a["exec"], &exec);
        load &= 0x3FFFF;
        exec &= 0x3FFFF;
        locked = a["access"].toString().contains('L');
    } else if (replacing) {                       // a plain file over a file keeps its addresses and lock
        load = replacing->attrs.value("load").toUInt();
        exec = replacing->attrs.value("exec").toUInt();
        locked = replacing->attrs.value("locked").toBool();
    }
    return {{"load", load}, {"exec", exec}, {"locked", locked}};
}

// An ADFS directory with a one-character name (e.g. $.F) may stand for a DFS directory letter: ask whether its files
// should go into DFS directory F (F.NAME) rather than $. Other folders: their files go where theirs would.
dw::xfer::DirChoice MainWindow::dirOntoDfs(int side, const dw::TransferItem &d) {
    dw::xfer::DirChoice ch;
    if (!d.hostPath.isEmpty()) return ch;
    const QString name = d.name;
    if (!(fromAdfs(d) && name.size() == 1 && name[0] != '$' && dw::dfs::validDir(name[0]))) return ch;
    bool keep = m_run.letterPolicy == 1;
    if (m_run.letterPolicy == 0 && !askKeepLetter(side, name, &keep)) {
        ch.action = dw::xfer::DirChoice::Cancel;
        return ch;
    }
    ch.action = dw::xfer::DirChoice::Into;
    ch.prefix = QString(LetterMark) + (keep ? name[0] : QChar('$'));
    return ch;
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
        h.place = [this](const dw::TransferItem &it, const dw::fs::Path &target) { return placeInAdfs(it, target); };
        h.attrs = [this](const dw::TransferItem &it, const dw::fs::Entry *replacing) {
            return adfsAttrs(it, replacing, m_optReadInf->isChecked());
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
        h.attrs = dfsAttrs;
        const int side = pane == PaneDfs1 ? 1 : 0;
        h.dirHook = [this, side](const dw::TransferItem &d, const dw::fs::Path &) { return dirOntoDfs(side, d); };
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
