TARGET = harbour-vnc-viewer

CONFIG += sailfishapp sailfishapp_i18n
QT += quick
LIBS += -lz

SOURCES += src/main.cpp src/des.cpp src/rfbclient.cpp src/rfbworker.cpp src/vncview.cpp
HEADERS += src/des.h src/rfbclient.h src/rfbworker.h src/vncview.h src/storage.h

DISTFILES += qml/harbour-vnc-viewer.qml \
    qml/pages/*.qml \
    qml/cover/*.qml \
    qml/components/*.qml \
    harbour-vnc-viewer.desktop \
    rpm/harbour-vnc-viewer.spec \
    translations/*.ts

TRANSLATIONS += translations/$${TARGET}-fi.ts

SAILFISHAPP_ICONS = 86x86 108x108 128x128 172x172
