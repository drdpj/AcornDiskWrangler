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
// riscosvolume.h - a Spark or ArcFS archive (riscosarchive.h) as an ArchiveVolume. QtCore only. Its files are ADFS files,
// but for a PC's in a Spark archive, which are plain. Paths are ADFS's: "$.Folder.File", '/' a character of a name.
#pragma once

#include "archivevolume.h"
#include "riscosarchive.h"

namespace Acorn {

class RiscosVolume : public ArchiveVolume {
public:
    bool open(const QString &path, QString *err);
    QString kindName() const override { return shortName() + " archive"; }
    QString shortName() const override { return m_archive.kind() == RiscosArchive::Spark ? "Spark" : "ArcFS"; }
    QString file() const override { return m_archive.path(); }
    QString fsId() const override { return shortName().toLower(); }
    int lockedFiles() const override { return m_archive.lockedFiles(); }
    int unlock(const QString &password) override;
    bool parsePath(const QString &text, dw::fs::Path *out, QString *err) const override;
    QString displayPath(const dw::fs::Path &p) const override;

private:
    void markLocked();
    QChar separator() const override { return '.'; }
    bool readSource(int source, QByteArray *out, QString *err) const override { return m_archive.read(source, out, err); }
    QStringList checkNotes() const override { return m_archive.notes(); }
    QString checkedText(int good) const override;
    RiscosArchive m_archive;
};

} // namespace Acorn
