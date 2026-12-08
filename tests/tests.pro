# Unit and protocol tests for the parts of VNC Viewer that do not need Sailfish:
# DES/VNC authentication, address parsing and the RFB client driven by a fake server.
# Build and run on any Linux with Qt 5 and zlib:  cd tests && qmake && make && ./tests
TEMPLATE = app
TARGET = tests
CONFIG += console c++11
CONFIG -= app_bundle
QT = core gui
LIBS += -lz

INCLUDEPATH += ../src

SOURCES += tst_vnc_viewer.cpp ../src/des.cpp ../src/rfbclient.cpp ../src/rfbworker.cpp
HEADERS += ../src/des.h ../src/rfbclient.h ../src/rfbworker.h
