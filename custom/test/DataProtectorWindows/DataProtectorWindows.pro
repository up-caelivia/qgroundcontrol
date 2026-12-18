TEMPLATE = app
TARGET = DataProtectorWindows
CONFIG += console c++17
CONFIG -= app_bundle
QT += core network
DEFINES += QGC_HAS_CONFIGURATION_ENCRYPTION
ROOT = $$clean_path($$PWD/../../..)
INCLUDEPATH += $$ROOT/custom/src $$ROOT/custom/src/Configuration $$ROOT/src/Settings/Configuration $$ROOT/src/NTRIP
SOURCES += main.cc \
           $$ROOT/custom/src/Configuration/DataProtector.cc \
           $$ROOT/custom/src/Configuration/windows/DataProtectorWindows.cc \
           $$ROOT/src/Settings/Configuration/JsonConfigurationStore.cc \
           $$ROOT/src/NTRIP/NTRIPConfigurationMigration.cc \
           $$ROOT/src/NTRIP/NTRIPConfigurationValidation.cc \
           $$ROOT/src/NTRIP/NTRIPConfigurationCodec.cc
LIBS += -lcrypt32 -lbcrypt
metadata = $$clean_path($$ROOT/src/Settings/NTRIP.SettingsGroup.json)
resource = $$OUT_PWD/probe-resources.qrc
resourceLines = "<RCC><qresource prefix=\"/json\"><file alias=\"NTRIP.SettingsGroup.json\">$$metadata</file></qresource></RCC>"
write_file($$resource, resourceLines)
RESOURCES += $$resource
