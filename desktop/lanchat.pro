QT += widgets network websockets sql

CONFIG += c++17 warn_on utf8_source
CONFIG -= qml quick

TEMPLATE = app
TARGET = lanchat
VERSION = 0.2.0

DEFINES += APP_VERSION=\\\"$$VERSION\\\"

INCLUDEPATH += $$PWD/src

DESTDIR = build
OBJECTS_DIR = build/obj
MOC_DIR = build/moc
RCC_DIR = build/rcc
UI_DIR = build/ui

SOURCES += \
    src/main.cpp \
    src/mainwindow.cpp \
    src/loginwidget.cpp \
    src/apiclient.cpp \
    src/appconfig.cpp \
    src/traycontroller.cpp \
    src/models.cpp \
    src/cache.cpp \
    src/wsclient.cpp \
    src/chatpage.cpp

HEADERS += \
    src/mainwindow.h \
    src/loginwidget.h \
    src/apiclient.h \
    src/appconfig.h \
    src/traycontroller.h \
    src/models.h \
    src/cache.h \
    src/wsclient.h \
    src/chatpage.h

unix:!macx {
    target.path = /usr/local/bin
    INSTALLS += target
}

win32 {
    QMAKE_TARGET_PRODUCT = "LanChat Modern"
    QMAKE_TARGET_DESCRIPTION = "LanChat modern desktop client"
    QMAKE_TARGET_COMPANY = "LanChat"
    QMAKE_TARGET_COPYRIGHT = "LanChat"
}
