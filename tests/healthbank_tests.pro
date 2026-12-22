QT += core gui quick quickcontrols2 testlib
CONFIG += c++17 testcase link_pkgconfig
PKGCONFIG += sqlcipher libsodium
TARGET = healthbank_tests
TEMPLATE = app

INCLUDEPATH += ../src

HEADERS += ../src/backend.h ../src/catalog.h ../src/intake.h ../src/reader.h ../src/report.h ../src/store.h \
    ../src/theme.h ../src/translator.h ../src/vault.h
SOURCES += healthbank_tests.cpp ../src/backend.cpp ../src/catalog.cpp ../src/intake.cpp ../src/reader.cpp \
    ../src/report.cpp ../src/store.cpp ../src/theme.cpp ../src/translator.cpp ../src/vault.cpp
RESOURCES += ../src/resources.qrc
