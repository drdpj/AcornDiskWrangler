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
// hostpolicy.h - how this program's items become host files, and host files become items (QtCore only: the
// command-line program uses it too). The .inf sidecar reader, the policy Extract to host and drag-out write with, and
// acornHostRead, how the core's one host reader reads host files and folders for Add files and acorndw put.
#pragma once

#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>
#include <diskwrangler/xfer/hostread.h>
#include <diskwrangler/xfer/retrofiles.h>
#include <diskwrangler/xfer/transferitem.h>

#include "adfsflags.h"

// .inf sidecar: NAME LOAD EXEC [LENGTH] [ATTR|L]; NAME may be "D.NAME" (DFS directory letter). Read by
// DiskWranglerCore's DFS module (dw::dfs::readInf); this is it with the access as Adfs::Flag bits.
struct InfData {
    QString name;
    QChar dir;
    quint32 load = 0, exec = 0;
    quint8 flags = Adfs::FlagR | Adfs::FlagW;
    bool pubRead = false, pubWrite = false;   // RISC OS's public r and w: bits 4 and 5 of the access byte (arc-2)
};
// A name with '.' in it that isn't D.NAME (a tape file's "V1.0": the cassette filing system has no directories) is
// kept whole, where the core's reader would take the dots as ADFS levels and keep the last ("0"), when the .inf
// quotes it (as Extract writes a tape name with a '.' or a space) or it is the host file's own name (less the " (2)"
// a repeated name was given on the host).
bool readInf(const QString &hostPath, InfData *out);
// The line itself, for the file of that host name (a zip's .inf files: zipvolume.h).
bool parseInf(const QString &line, const QString &hostName, InfData *out);
// The item named, and given its load, exec and access, as an .inf says; so by a HostFS name (below; false: a plain name).
void applyInf(const InfData &inf, dw::TransferItem *it);
bool applyHostFsName(const QString &hostName, qint64 mtimeMs, dw::TransferItem *it);

// How both of this program's readers of host files (the window's Add files, drops and pastes, and acorndw put) use the
// core's one host reader (dw::xfer::readHost, step 5l). With .inf files read (Tools > Read .inf files, acorndw's
// --sidecars=inf): a file's sidecar (NAME.inf beside NAME) is not a file of its own, and a file with one takes its
// name and attributes from it: "D.NAME" gives a DFS item (sourceFs "dfs", name "D.NAME", so it is placed by the DFS
// letter rules), anything else an ADFS item; load, exec and access go in the "acorn" attributes. Without: plain
// host files. No size limit.
// Acorn Atom files with a header (series atom): atm, a file named *.atm (any case) - MAME's quickload and the Atom
// software archives: a 16-byte name (NULs after it), load, exec and length (2 bytes each, low byte first), then the
// data - is read by its header; one whose length is more than follows is a plain file. atomInPc: every file is
// AtomInPC's - load and exec (2 bytes each), the data's length (4 bytes; 0 = the rest of the file), 8 reserved bytes,
// then the data - and one whose length is more than follows is an error. A file read by its .inf isn't. The hook only
// marks the item (attrs family "atomhdr"); applyAtomHeaders takes the header off once the data is read.
// RISC OS HostFS names (RPCEmu's and Arculator's host file system, which keep a file's RISC OS information in its host
// name): a file that is read without an .inf - none beside it, or .inf files not read - and whose name ends ",ttt"
// (a file type, 3 hex digits) or ",llllllll-eeeeeeee" (load and exec, 8 hex digits each), any case, is read as
// HostFS writes it, whatever the options: the suffix comes off the name, a '.' in what is left becomes '/' (HostFS's
// own swap), and the item is an ADFS one (sourceFs "adfs", access WR) with its load and exec. A typed file's date is
// the host file's time, taken as UTC as RPCEmu does (the RISC OS stamp: centiseconds since 1900). A plain name is a
// plain file, as before (HostFS itself reads one as Text, FFF, but the window and acorndw have always read it as
// data with no addresses), unless it comes from HostFS: a plain name in a folder that holds a HostFS-named file, or
// (applyHostFsText) read with other files that have HostFS names, is Text (FFF), dated by its time, its '.' a '/'
// (owner, 9 Dec 2026). The hook marks the items (attrs family "hostfs"); applyHostFsText decides and takes the marks
// off: call it on every batch readHost returns.
bool isSidecar(const QString &hostPath, bool useInf);
void applyHostFsText(QVector<dw::TransferItem> *items);
dw::xfer::HostReadOptions acornHostRead(bool useInf, bool atm = false, bool atomInPc = false);

// After readHost (items and their folders' kids): the items whose header was bad are taken out and listed in errors
// (CannotRead, the reason "not an AtomInPC file: ..."). Returns false if there were any.
bool takeAtomHeaderErrors(QVector<dw::TransferItem> *items, QVector<dw::xfer::HostReadError> *errors);
// apply: the header taken off the data, the item named by it (an .atm file's own name, if it has one) and given its
// load and exec ("acorn" attributes, sourceFs "adfs", as an .inf without a letter); otherwise the file left as it was
// read (a DOS disc). The mark is taken off either way.
void applyAtomHeaders(QVector<dw::TransferItem> *items, bool apply);

namespace RetroFiles {

// What is written beside, or into the name of, each Acorn file copied to the host (Extract, drags, Edit > Copy,
// acorndw get --sidecars): nothing, an .inf sidecar, or a RISC OS HostFS name (Name,ttt; Name,llllllll-eeeeeeee).
enum class HostNames { Plain, Inf, HostFs };

// The HostFS name for a file with load and exec (the base already host-safe): ",ttt" when typed may be true, load's top 12 bits are set
// and the date they hold with exec is plausible (1981-2100, the window's own rule for showing a type), nothing for
// Text (FFF) unless the base itself ends like a suffix, else ",llllllll-eeeeeeee" (both lower-case, as RPCEmu writes
// them). *stampMs: the file's time (ms since 1970, UTC) for a typed file, else -1.
// typed is false for DFS and tape files: their filing systems hold no RISC OS types, so their addresses are always kept
// whole, however they look.
QString hostFsName(const QString &base, quint32 load, quint32 exec, bool typed = true, qint64 *stampMs = nullptr);
// The other way: a host name ending in a HostFS suffix -> the name less it ('.' -> '/'), and load and exec (a typed
// file's date from mtimeMs, the host file's time). False for a plain name.
bool parseHostFsName(const QString &host, qint64 mtimeMs, QString *name, quint32 *load, quint32 *exec);

bool parseHex(const QJsonValue &v, quint32 *out);
QString hex8(quint32 v);

// DFS files named NAME or D.NAME, FAT names keep their extension apart, and (HostNames::Inf) an Acorn .inf sidecar
// beside every ADFS, DFS and tape file, exactly as Extract to host writes it (a tape file's: access 04, execute only,
// when it is protected, else 03); or (HostNames::HostFs) each ADFS, DFS and tape file named as RISC OS HostFS names
// it (hostFsName; a '/' in its name becomes '.', a clash's _2 goes before the suffix, a typed file's time is its
// RISC OS date; only an ADFS file is taken as typed). HostFS has nowhere for the access bits: they are left behind.
class AcornPolicy : public dw::xfer::HostPolicy {
public:
    explicit AcornPolicy(HostNames names) : m_names(names) {}
    // .inf sidecars or none (CP/M Disk Wrangler's interop_adw builds this file and uses this form)
    explicit AcornPolicy(bool writeInf) : m_names(writeInf ? HostNames::Inf : HostNames::Plain) {}
    QString hostName(const dw::TransferItem &it) const override;
    bool keepExtension(const dw::TransferItem &it) const override { return it.sourceFs == "fat"; }
    int uniqueAt(const dw::TransferItem &it, const QString &host) const override;
    QString sidecarName(const dw::TransferItem &it, const QString &host) const override;
    QByteArray sidecar(const dw::TransferItem &it) const override;
    // a file with a RISC OS type in its HostFS name: its date
    void afterFile(const dw::TransferItem &it, const QString &absDir, const QString &relDir, const QString &host,
                   dw::xfer::UsedNames &used, QStringList *topLevel, QStringList *errors) const override;
private:
    // An ADFS, DFS or tape file with addresses, named the HostFS way.
    bool hostFsFile(const dw::TransferItem &it) const;
    QString baseName(const dw::TransferItem &it) const;
    HostNames m_names;
};

} // namespace RetroFiles
