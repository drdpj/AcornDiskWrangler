# Acorn Disk Wrangler - Copyright (C) 2026 Daniel Jameson
# Licensed under the GNU General Public License v3 or later (see LICENSE).
QT += widgets
CONFIG += c++17
TARGET = saveastest
INCLUDEPATH += ../src
SOURCES += saveastest.cpp ../src/mainwindow.cpp ../src/mainwindow_dos.cpp ../src/mainwindow_dfs.cpp \
    ../src/mainwindow_import.cpp ../src/mainwindow_copy.cpp ../src/viewer.cpp ../src/viewtext.cpp \
           ../src/mainwindow_open.cpp ../src/mainwindow_tree.cpp \
           ../src/mainwindow_files.cpp ../src/mainwindow_props.cpp \
           ../src/diskformat.cpp ../src/adfs.cpp ../src/arcfs.cpp ../src/arcfs_dir.cpp ../src/arcfs_map.cpp \
           ../src/arcfs_write.cpp \
           ../src/arcvolume.cpp \
           ../src/adfsvolume.cpp ../src/cfs.cpp ../src/cfsvolume.cpp ../src/zipvolume.cpp ../src/archivevolume.cpp ../src/riscosvolume.cpp ../src/riscosarchive.cpp ../src/riscosunpack.cpp ../src/newdisc.cpp ../src/dragout.cpp \
           ../src/hostpolicy.cpp
HEADERS += ../src/dragout.h ../src/hostpolicy.h ../src/mainwindow.h ../src/mainwindow_p.h ../src/viewer.h \
    ../src/viewtext.h ../src/diskformat.h ../src/adfs.h ../src/arcfs.h ../src/arcfs_p.h ../src/arcvolume.h \
    ../src/adfsvolume.h ../src/cfs.h ../src/cfsvolume.h ../src/zipvolume.h ../src/archivevolume.h ../src/riscosvolume.h ../src/riscosarchive.h ../src/riscosunpack.h ../src/newdisc.h
!include(../core/diskwranglercore.pri): error("core/ is empty: run 'git submodule update --init'")
include(../core/diskwrangler-dfs.pri)                # DFS and FAT are DiskWranglerCore modules (step 4)
include(../core/diskwrangler-fat.pri)
include(../core/diskwrangler-tape.pri)               # tape images (UEF): the cassette filing system
include(../core/diskwrangler-archive.pri)            # zip files
