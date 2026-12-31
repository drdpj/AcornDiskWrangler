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
// riscosarchive.h - the archives RISC OS's own archivers make, read only: Spark's (!Spark, SparkFS) and ArcFS's. (Not
// arcfs.h, which is the Archimedes' floppies.) QtCore only. Both have file type &DDC, so which a file is comes from its
// first bytes. The formats, and what real archives add to their descriptions: docs/disc-formats.md.
// Everything read is untrusted: every length and offset is checked against the file.
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

namespace Acorn {

class RiscosArchive {
public:
    enum Kind { None, Spark, ArcFs };
    struct Entry {
        QString name;                    // as on a disc: a '.' (in a name from a PC) is a '/'
        int parent = -1;                 // the folder's entry, always before this one; -1: the root
        bool isDir = false;
        bool acorn = true;               // false: a PC's entry in a Spark archive, with no addresses or access
        quint8 method = 0;               // riscosunpack.h's
        int bits = 0;                    // LZW's longest code; 0: the data says
        quint32 load = 0, exec = 0, attributes = 0;      // attributes: OS_File's
        quint32 packed = 0, size = 0;
        quint16 crc = 0;
        bool hasCrc = true;              // ArcFS can leave it out
        qint64 offset = 0;               // of its data
        QDateTime when;                  // a PC entry's
        QString problem;                 // why it can't be read; empty: it can
        bool locked = false;             // it doesn't unpack to its checksum: damaged, or packed with a password
    };

    static Kind identify(const QString &path);
    // false: it can't be read (err). One whose end is missing opens with what is there, and notes() says so.
    bool open(const QString &path, QString *err);
    QString path() const { return m_path; }
    Kind kind() const { return m_kind; }
    const QVector<Entry> &entries() const { return m_entries; }
    const QStringList &notes() const { return m_notes; }         // what is wrong with the archive as a whole
    bool read(int i, QByteArray *out, QString *err) const;
    // Nothing in an archive says which files have a password, so opening it unpacks them (up to 64 MB) and marks the ones
    // that fail as locked. unlock tries a password on those, beside any given before, and returns how many it opened.
    int lockedFiles() const;
    int unlock(const QByteArray &password);
    static QString lockedWhy() { return "damaged, or packed with a password"; }

private:
    bool unpackEntry(const Entry &e, QByteArray *out) const;
    bool unpackWith(const Entry &e, const QByteArray &password, QByteArray *out) const;
    void findLocked();
    quint32 word(qint64 at, int bytes = 4) const;
    QString nameAt(qint64 at, int max) const;
    bool isSparkFolder(const Entry &e, qint64 end) const;
    bool sparkHeader(qint64 *at, qint64 end, Entry *e) const;
    bool readSpark(qint64 at, qint64 end, int parent, int depth);
    bool readArcFs(QString *err);
    Entry arcFsEntry(qint64 at, qint64 dataStart) const;
    void note(const QString &s) { if (!m_notes.contains(s)) m_notes << s; }
    QString m_path;
    Kind m_kind = None;
    QByteArray m_data;
    QVector<Entry> m_entries;
    QStringList m_notes;
    QVector<QByteArray> m_passwords;
};

} // namespace Acorn
