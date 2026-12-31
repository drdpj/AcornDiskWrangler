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
// archivevolume.h - an archive (a zip, Spark or ArcFS file) as a DiskWranglerCore dw::fs::Volume, read only: its folders
// and files, and for each file what it is on a disc (an ADFS file, a DFS file or a plain one, with its addresses and
// access), so that copied onto a disc it is what it was. QtCore only. What an archive holds comes from the class for its
// kind (zipvolume.h, riscosvolume.h), which adds the nodes (addNode, Node::source, Node::item) and calls finishNodes.
// Paths are the names in the archive, parted by separator(); an entry whose name on a disc differs has it as its label.
// Two files of one name: the second is "NAME (2)".
#pragma once

#include <QHash>

#include <diskwrangler/fs/volume.h>
#include <diskwrangler/xfer/transferitem.h>

namespace Acorn {

class ArchiveVolume;

class ArchiveNameRules : public dw::fs::NameRules {
public:
    explicit ArchiveNameRules(const ArchiveVolume *v) : m_volume(v) {}
    bool valid(const QString &name, dw::fs::NodeKind kind, QString *why) const override;
    QString fromHost(const QString &hostName, dw::fs::NodeKind) const override { return hostName; }

private:
    const ArchiveVolume *m_volume;
};

class ArchiveVolume : public dw::fs::Volume {
public:
    // What a person calls it: "zip file", "Spark archive"; and in short, for the tab and the check: "Zip", "Spark"
    virtual QString kindName() const = 0;
    virtual QString shortName() const = 0;
    virtual QString file() const = 0;
    QString aKind() const { return (kindName().startsWith('A') ? "an " : "a ") + kindName(); }
    QString readOnlyWhy() const { return kindName() + "s can only be read"; }
    int files() const { return m_files; }
    bool acornFiles() const { return !m_mainFs.isEmpty(); }          // some file has Acorn's addresses
    // What a drag to another program says its files are: "dfs" if some are, else "adfs" if some are, else none
    QString mainFs() const { return m_mainFs; }
    // Files that don't unpack, for want of a password or because they are damaged; and a password for them: how many it opened
    virtual int lockedFiles() const { return 0; }
    virtual int unlock(const QString &) { return 0; }
    int dirId(const dw::fs::Path &dir) const { return nodeAt(dir); } // a number of its own for each folder (-1: no such)

    dw::fs::Caps caps() const override;
    QVector<dw::fs::AttrSpec> fileAttrs() const override;
    QStringList attrLetterOrder() const override { return {"locked", "write", "read", "execute", "pubwrite", "pubread"}; }
    const dw::fs::NameRules &names() const override { return m_rules; }
    dw::fs::VolumeInfo info() const override;
    QString sourceFsOf(const dw::fs::Path &dir, const dw::fs::Entry &e) const override;

    // A file can also be typed as it is listed, by its name on a disc ("6502-Z80/BBC" for 6502-Z80.BBC in a zip).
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

protected:
    struct Node {
        dw::fs::Entry entry;
        QString path;                                    // from the root, parted by separator()
        dw::TransferItem item;                           // what it is on a disc: name, sourceFs, "acorn" attributes
        bool damaged = false;                            // its problem is an error, not a kind of file that isn't read
        int source = -1;                                 // which of the archive's own entries; -1: a folder with none
        QVector<int> kids;
    };
    ArchiveVolume() : m_rules(this) {}
    virtual QChar separator() const { return '/'; }
    virtual bool readSource(int source, QByteArray *out, QString *err) const = 0;
    virtual QStringList checkNotes() const { return {}; }        // more for check() to say, as warnings
    virtual QString checkedText(int good) const;                 // check()'s line on how many files were good

    void clearNodes();                                   // the root alone
    int addNode(int parent, const QString &name, dw::fs::NodeKind kind);     // "NAME (2)" when the name is taken
    void finishNodes();                                  // once all are added: labels, attributes and order
    // The item an ADFS file or directory with these addresses and access (OS_File's attributes)
    static void setAcorn(dw::TransferItem *it, quint32 load, quint32 exec, quint32 attributes);
    QVector<Node> m_nodes;                               // 0: the root
    int m_files = 0;

private:
    bool refuse(QString *err) const { if (err) *err = readOnlyWhy(); return false; }
    int nodeAt(const dw::fs::Path &p) const;
    void finish(Node *n);
    void listLabels(int folder, const QString &in);
    ArchiveNameRules m_rules;
    QHash<QString, int> m_index;                         // path -> node
    QHash<QString, int> m_repeats;                       // a path had by several -> the last number given to one
    QHash<QString, int> m_listed;                        // path of labels -> node, where it isn't also a path
    QString m_mainFs;
};

} // namespace Acorn
