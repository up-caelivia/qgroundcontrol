TEMPLATE = app
TARGET = DataProtectorLinux
CONFIG += console c++17 link_pkgconfig
CONFIG -= app_bundle
QT += core
QT -= gui
DEFINES += QGC_HAS_CONFIGURATION_ENCRYPTION QGC_LINUX_CONFIGURATION_ENCRYPTION
PKGCONFIG += libsecret-1 libcrypto
ROOT = $$clean_path($$PWD/../../..)
INCLUDEPATH += $$ROOT/custom/src $$ROOT/custom/src/Configuration $$ROOT/src/Settings/Configuration
SOURCES += main.cc \
           $$ROOT/custom/src/Configuration/DataProtector.cc \
           $$ROOT/custom/src/Configuration/linux/DataProtectorLinux.cc \
           $$ROOT/custom/src/Configuration/linux/LinuxKeyStore.cc \
           $$ROOT/src/Settings/Configuration/JsonConfigurationStore.cc
