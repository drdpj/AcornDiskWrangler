# Acorn Disk Wrangler - Copyright (C) 2026 Daniel Jameson
# Licensed under the GNU General Public License v3 or later (see LICENSE).
QT += widgets
CONFIG += c++17
TARGET = dragtest
INCLUDEPATH += ../src
SOURCES += dragtest.cpp ../src/mainwindow.cpp ../src/mainwindow_dos.cpp ../src/mainwindow_dfs.cpp \
    ../src/mainwindow_import.cpp ../src/mainwindow_copy.cpp ../src/viewer.cpp ../src/viewtext.cpp \
           ../src/mainwindow_open.cpp ../src/mainwindow_tree.cpp \
           ../src/mainwindow_files.cpp ../src/mainwindow_props.cpp \
           ../src/diskformat.cpp ../src/adfs.cpp ../src/arcfs.cpp ../src/arcfs_dir.cpp ../src/arcfs_map.cpp \
           ../src/arcfs_write.cpp \
           ../src/arcvolume.cpp \
           ../src/adfsvolume.cpp ../src/cfs.cpp ../src/cfsvolume.cpp ../src/zipvolume.cpp ../src/archivevolume.cpp ../src/riscosvolume.cpp ../src/riscosarchive.cpp ../src/riscosunpack.cpp ../src/newdisc.cpp ../src/dragout.cpp \
           ../src/hostpolicy.cpp \
           ../src/cli/backend.cpp                    # acorndw's own backend: its put, run in-process (step 5l's check)
HEADERS += ../src/mainwindow.h ../src/mainwindow_p.h ../src/viewer.h ../src/viewtext.h ../src/diskformat.h \
    ../src/adfs.h ../src/arcfs.h ../src/arcfs_p.h ../src/arcvolume.h ../src/newdisc.h ../src/dragout.h \
    ../src/hostpolicy.h ../src/cli/backend.h
!include(../core/diskwranglercore.pri): error("core/ is empty: run 'git submodule update --init'")
include(../core/diskwrangler-dfs.pri)                # DFS and FAT are DiskWranglerCore modules (step 4)
include(../core/diskwrangler-fat.pri)
include(../core/diskwrangler-tape.pri)               # tape images (UEF): the cassette filing system
include(../core/diskwrangler-archive.pri)            # zip files
include(../core/diskwrangler-cli.pri)                # the console program's layer, for that check
