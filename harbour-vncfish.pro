TARGET = harbour-vncfish

CONFIG += sailfishapp
QT += quick
LIBS += -lz

SOURCES += src/main.cpp src/des.cpp src/rfbclient.cpp src/rfbworker.cpp src/vncview.cpp
HEADERS += src/des.h src/rfbclient.h src/rfbworker.h src/vncview.h src/storage.h

DISTFILES += qml/harbour-vncfish.qml \
    qml/pages/*.qml \
    qml/cover/*.qml \
    qml/components/*.qml \
    harbour-vncfish.desktop \
    rpm/harbour-vncfish.spec

SAILFISHAPP_ICONS = 86x86 108x108 128x128 172x172
