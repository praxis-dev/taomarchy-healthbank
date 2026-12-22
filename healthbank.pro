QT += core gui qml quick quickcontrols2

CONFIG += c++17 release link_pkgconfig
PKGCONFIG += sqlcipher libsodium
TARGET = healthbank
TEMPLATE = app

HEADERS += \
    src/backend.h \
    src/catalog.h \
    src/intake.h \
    src/reader.h \
    src/report.h \
    src/store.h \
    src/theme.h \
    src/translator.h \
    src/vault.h

SOURCES += \
    src/main.cpp \
    src/backend.cpp \
    src/catalog.cpp \
    src/intake.cpp \
    src/reader.cpp \
    src/report.cpp \
    src/store.cpp \
    src/theme.cpp \
    src/translator.cpp \
    src/vault.cpp

RESOURCES += src/resources.qrc
