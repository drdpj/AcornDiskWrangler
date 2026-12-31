# Acorn Disk Wrangler - Copyright (C) 2026 Daniel Jameson
# Licensed under the GNU General Public License v3 or later (see LICENSE).
QT = core
CONFIG += c++17 console
TARGET = floptest
INCLUDEPATH += ../src
SOURCES += floptest.cpp ../src/adfs.cpp ../src/arcfs.cpp ../src/arcfs_dir.cpp ../src/arcfs_map.cpp \
    ../src/arcfs_write.cpp \
    ../src/diskformat.cpp ../src/riscosarchive.cpp ../src/riscosunpack.cpp ../src/cfs.cpp \
    ../src/cfsvolume.cpp
HEADERS += ../src/adfs.h ../src/arcfs.h ../src/arcfs_p.h ../src/diskformat.h ../src/riscosarchive.h ../src/riscosunpack.h
!include(../core/diskwrangler-dfs.pri): error("core/ is empty: run 'git submodule update --init'")   # DFS and FAT: DiskWranglerCore modules on its device layer
include(../core/diskwrangler-fat.pri)
include(../core/diskwrangler-tape.pri)               # tape images (UEF): the cassette filing system
include(../core/diskwrangler-archive.pri)            # zip files
