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
// zipvolume.h - a zip file as a DiskWranglerCore dw::fs::Volume, read only: its files with the load and exec addresses
// and access they had, so that copied onto a disc they are what they were. QtCore only. Where those come from, for each
// file (the core's dw::archive::ZipFile reads the zip itself):
//   - the extra field RISC OS's zip programs write (ID "AC", "ARC0": load, exec, attributes): an ADFS file. Its name in
//     the zip has '.' where Acorn's had '/', and '#' where it had '?' (and four more), and gets them back;
//   - an .inf file beside it (NAME.inf), read as this program reads one on the computer (parseInf, applyInf): an ADFS or
//     a DFS file. The .inf isn't listed;
//   - a RISC OS HostFS name (NAME,ttt or NAME,llllllll-eeeeeeee: applyHostFsName), and with it, as on the computer, the
//     plain names beside it are Text;
//   - else none: a file like any on the computer.
// Paths are the names in the zip, parted by '/'; an entry whose name on a disc differs has it as its label. Two files of
// one name: the second is "NAME (2)".
#pragma once

#include <QHash>

#include <diskwrangler/archive/zipfile.h>
#include <diskwrangler/fs/volume.h>
#include <diskwrangler/xfer/transferitem.h>

namespace Acorn {

class ZipNameRules : public dw::fs::NameRules {
public:
    bool valid(const QString &name, dw::fs::NodeKind kind, QString *why) const override;
    QString fromHost(const QString &hostName, dw::fs::NodeKind) const override { return hostName; }
};

class ZipVolume : public dw::fs::Volume {
public:
    bool open(const QString &path, QString *err);        // false: it can't be read as a zip
    QString file() const { return m_zip.path(); }
    int files() const { return m_files; }
    bool acornFiles() const { return !m_mainFs.isEmpty(); }          // some file has Acorn's addresses
    // What a drag to another program says its files are: "dfs" if some are, else "adfs" if some are, else none
    QString mainFs() const { return m_mainFs; }
    int dirId(const dw::fs::Path &dir) const { return nodeAt(dir); } // a number of its own for each folder (-1: no such)

    QString fsId() const override { return "zip"; }
    dw::fs::Caps caps() const override;
    QVector<dw::fs::AttrSpec> fileAttrs() const override;
    QStringList attrLetterOrder() const override { return {"locked", "write", "read", "execute", "pubwrite", "pubread"}; }
    const dw::fs::NameRules &names() const override { return m_rules; }
    dw::fs::VolumeInfo info() const override;
    QString hostNameFor(const dw::fs::Entry &e) const override;
    QString sourceFsOf(const dw::fs::Path &dir, const dw::fs::Entry &e) const override;

    // A file can also be typed as it is listed, by its name on a disc ("6502-Z80/BBC" for 6502-Z80.BBC).
    bool parsePath(const QString &text, dw::fs::Path *out, QString *err) const override;

    bool list(const dw::fs::Path &dir, QVector<dw::fs::Entry> *out, QString *err) const override;
    bool stat(const dw::fs::Path &node, dw::fs::Entry *out, QString *err) const override;
    bool read(const dw::fs::Path &file, QByteArray *out, QString *err) const override;
    bool write(const dw::fs::Path &, const QString &, const QByteArray &, const dw::fs::AttrValues &, const QDateTime &, bool,
               QString *err) override { return refuse(err); }
    bool remove(const dw::fs::Path &, QString *err) override { return refuse(err); }
    bool setAttrs(const dw::fs::Path &, const dw::fs::AttrValues &, QString *err) override { return refuse(err); }
    dw::fs::Report check() const override;               // every file unpacked and its checksum compared
    bool reload(QString *) override { return true; }
    QMap<QString, QJsonObject> toRetroIn(const dw::fs::Path &dir, const dw::fs::Entry &e) const override;

    static QString readOnlyWhy() { return "zip files can only be read"; }

private:
    struct Node {
        dw::fs::Entry entry;
        QString path;                                    // from the root, parted by '/'
        dw::TransferItem item;                           // what it is on a disc: name, sourceFs, "acorn" attributes
        int zipEntry = -1;                               // -1: a folder with no entry of its own
        QVector<int> kids;
    };
    static bool refuse(QString *err) { if (err) *err = readOnlyWhy(); return false; }
    int nodeAt(const dw::fs::Path &p) const;
    int folderNode(const QStringList &parts);            // made if it isn't there
    int addNode(int parent, const QString &dir, const QString &name, dw::fs::NodeKind kind);
    QHash<QString, int> sidecars() const;
    bool takeInf(int infEntry, dw::TransferItem *it) const;
    void takeHostFsNames();
    void finish(Node *n);
    void listLabels(int folder, const QString &in);
    dw::archive::ZipFile m_zip;
    ZipNameRules m_rules;
    QVector<Node> m_nodes;                               // 0: the root
    QHash<QString, int> m_index;                         // path, parted by '/' -> node
    QHash<QString, int> m_listed;                        // path of labels, parted by '/' -> node, where it isn't also a path
    QHash<QString, int> m_folders;                       // a folder's path as the zip gives it ("/A/B") -> node
    QString m_mainFs;
    int m_files = 0;
};

} // namespace Acorn
