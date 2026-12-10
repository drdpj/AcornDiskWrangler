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
// arcvolume.h - an Archimedes floppy (Arc::Disc: ADFS D, E or F) as a DiskWranglerCore dw::fs::Volume.
//
// Its files are ADFS files to everything else (fsId "adfs"): load and exec addresses (a file type and date stamp when
// stamped), and RISC OS's access: owner R W, locked, public r w (retro-files "acorn" access letters "LWRwr", the
// same bits as OS_File's attributes and the .inf format's). Paths are names from $ ("!App.!Run" is $.!App.!Run), as
// on an 8-bit ADFS disc. Volume attributes: the disc name (the map's, ten characters) and the boot option.
#pragma once

#include <diskwrangler/fs/volume.h>

#include "arcfs.h"

namespace Arc {

class NameRules : public dw::fs::NameRules {
public:
    bool valid(const QString &name, dw::fs::NodeKind kind, QString *why) const override;
    QString fromHost(const QString &hostName, dw::fs::NodeKind) const override;
};

class ArcVolume : public dw::fs::Volume {
public:
    explicit ArcVolume(Disc *disc) : m_disc(disc) {}     // the Disc must outlive the volume, and be attached
    Disc *disc() const { return m_disc; }

    QString fsId() const override { return "adfs"; }
    dw::fs::Caps caps() const override;
    QVector<dw::fs::AttrSpec> fileAttrs() const override;
    QStringList attrLetterOrder() const override;
    QVector<dw::fs::AttrSpec> volumeAttrs() const override;
    dw::fs::AttrValues volumeValues() const override;
    const dw::fs::NameRules &names() const override { return m_names; }
    dw::fs::VolumeInfo info() const override;

    bool list(const dw::fs::Path &dir, QVector<dw::fs::Entry> *out, QString *err) const override;
    bool read(const dw::fs::Path &file, QByteArray *out, QString *err) const override;
    bool write(const dw::fs::Path &dir, const QString &name, const QByteArray &data, const dw::fs::AttrValues &attrs,
               const QDateTime &when, bool replace, QString *err) override;
    bool mkdir(const dw::fs::Path &dir, const QString &name, QString *err) override;
    bool remove(const dw::fs::Path &node, QString *err) override;
    bool rename(const dw::fs::Path &from, const dw::fs::Path &to, QString *err) override;
    bool setAttrs(const dw::fs::Path &node, const dw::fs::AttrValues &a, QString *err) override;
    bool setVolumeAttrs(const dw::fs::AttrValues &a, QString *err) override;
    dw::fs::Report check() const override { return m_disc->check(); }
    bool reload(QString *err) override { return m_disc->reload(err); }
    // The disc map: the map's own object (boot block, both copies of the map) or the old map, each directory, each
    // file's disc object (all of it when the file has it to itself), the free space and any disc object no
    // directory holds (lost).
    bool hasUsage() const override { return true; }
    bool usage(dw::fs::UsageSink *sink, QString *err) const override;

    QMap<QString, QJsonObject> toRetro(const dw::fs::Entry &e) const override;
    dw::fs::AttrValues fromRetro(const QMap<QString, QJsonObject> &families, dw::fs::NodeKind kind) const override;
    bool parsePath(const QString &text, dw::fs::Path *out, QString *err) const override;
    // A DFS file's directory letter as on an 8-bit ADFS disc (deliberate change 3): $ the directory dropped on, another
    // letter a directory of that name in it, or with setFlattenLetters "L_NAME" (acorndw --letters=flatten)
    // a name found as FileCore finds it, through its territory's case folding (Dir::upper: ÿ is Y), not Qt's
    bool stat(const dw::fs::Path &node, dw::fs::Entry *out, QString *err) const override;
    dw::fs::Placement placeIncoming(const dw::TransferItem &item, const dw::fs::Path &targetDir) const override;
    void setFlattenLetters(bool on) { m_flatten = on; }
    QString displayPath(const dw::fs::Path &p) const override;

    // A directory's indirect disc address; an object's entry (and the address of the directory holding it)
    bool dirInd(const dw::fs::Path &dir, quint32 *ind, QString *err) const;
    bool find(const dw::fs::Path &node, quint32 *parent, Entry *e, QString *err) const;
    static dw::fs::Entry entry(const Entry &e);
    // What setAttrs does to an entry: access bits (bits 6 and 7, and D, kept as they are), then load and exec, then
    // the type (a file with no date stamp is stamped now, as *SetType does), then the date (an unstamped file becomes
    // Data, &FFD, as *Stamp makes it). Unknown keys are refused.
    static bool applyAttrs(Entry *e, const dw::fs::AttrValues &a, QString *err);
    static void stamp(Entry *e, quint32 type, const QDateTime &when);

private:
    bool removeTree(quint32 ind, QString *err);      // every object under a directory, freed (not the directory)
    Disc *m_disc;
    NameRules m_names;
    bool m_flatten = false;
};

} // namespace Arc
