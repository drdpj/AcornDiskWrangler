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
// zipvolume.h - a zip file as an ArchiveVolume (archivevolume.h). QtCore only. Where each file's load and exec
// addresses and access come from (the core's dw::archive::ZipFile reads the zip itself):
//   - the extra field RISC OS's zip programs write (ID "AC", "ARC0": load, exec, attributes): an ADFS file. Its name in
//     the zip has '.' where Acorn's had '/', and '#' where it had '?' (and four more), and gets them back;
//   - an .inf file beside it (NAME.inf), read as this program reads one on the computer (parseInf, applyInf): an ADFS or
//     a DFS file. The .inf isn't listed;
//   - a RISC OS HostFS name (NAME,ttt or NAME,llllllll-eeeeeeee: applyHostFsName), and with it, as on the computer, the
//     plain names beside it are Text;
//   - else none: a file like any on the computer.
#pragma once

#include <diskwrangler/archive/zipfile.h>

#include "archivevolume.h"

namespace Acorn {

class ZipVolume : public ArchiveVolume {
public:
    bool open(const QString &path, QString *err);        // false: it can't be read as a zip
    QString kindName() const override { return "zip file"; }
    QString shortName() const override { return "Zip"; }
    QString file() const override { return m_zip.path(); }
    QString fsId() const override { return "zip"; }
    QString hostNameFor(const dw::fs::Entry &e) const override;

private:
    bool readSource(int source, QByteArray *out, QString *err) const override { return m_zip.read(source, out, err); }
    int folderNode(const QStringList &parts);            // made if it isn't there
    QHash<QString, int> sidecars() const;
    bool takeInf(int infEntry, dw::TransferItem *it) const;
    static bool takeAcornField(const dw::archive::ZipFile::Entry &z, dw::TransferItem *it);
    void takeHostFsNames();
    dw::archive::ZipFile m_zip;
    QHash<QString, int> m_folders;                       // a folder's path as the zip gives it ("/A/B") -> node
};

} // namespace Acorn
