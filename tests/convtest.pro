# Acorn Disk Wrangler - Copyright (C) 2026 Daniel Jameson
# Licensed under the GNU General Public License v3 or later (see LICENSE).
QT = core
CONFIG += c++17 console
TARGET = convtest
INCLUDEPATH += ../src
SOURCES += convtest.cpp ../src/cli/backend.cpp ../src/diskformat.cpp ../src/adfs.cpp ../src/arcfs.cpp \
    ../src/arcfs_dir.cpp ../src/arcfs_map.cpp ../src/arcfs_write.cpp ../src/arcvolume.cpp ../src/adfsvolume.cpp \
    ../src/cfs.cpp \
    ../src/cfsvolume.cpp ../src/zipvolume.cpp ../src/archivevolume.cpp ../src/riscosvolume.cpp ../src/riscosarchive.cpp ../src/riscosunpack.cpp \
    ../src/newdisc.cpp ../src/hostpolicy.cpp
HEADERS += ../src/cli/backend.h ../src/diskformat.h ../src/adfs.h ../src/arcfs.h ../src/arcfs_p.h ../src/arcvolume.h \
    ../src/adfsvolume.h ../src/cfs.h ../src/cfsvolume.h ../src/zipvolume.h ../src/archivevolume.h ../src/riscosvolume.h ../src/riscosarchive.h ../src/riscosunpack.h ../src/newdisc.h ../src/hostpolicy.h
!include(../core/diskwrangler-dfs.pri): error("core/ is empty: run 'git submodule update --init'")
include(../core/diskwrangler-fat.pri)
include(../core/diskwrangler-tape.pri)               # tape images (UEF): the cassette filing system
include(../core/diskwrangler-archive.pri)            # zip files
include(../core/diskwrangler-cli.pri)
