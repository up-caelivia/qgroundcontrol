TEMPLATE = app
TARGET = DataProtectorAndroid
CONFIG += c++17
QT += androidextras

!android: error(Use the Qt 5.15 Android kit for this probe.)

DEFINES += QGC_HAS_CONFIGURATION_ENCRYPTION

ANDROID_MIN_SDK_VERSION = 23
ANDROID_TARGET_SDK_VERSION = 33
ANDROID_PACKAGE_SOURCE_DIR = $$OUT_PWD/probe-package

CUSTOM_DIR = $$clean_path($$PWD/../..)
PROTECTOR_DIR = $$CUSTOM_DIR/src/Configuration
STORE_DIR = $$clean_path($$CUSTOM_DIR/../src/Settings/Configuration)
BRIDGE_DIR = src/org/mavlink/qgroundcontrol

INCLUDEPATH += $$PROTECTOR_DIR $$PROTECTOR_DIR/android $$CUSTOM_DIR/src $$STORE_DIR
HEADERS += $$PROTECTOR_DIR/android/AndroidKeyStore.h \
           $$PROTECTOR_DIR/DataProtector.h \
           $$STORE_DIR/ConfigurationStoreInterface.h \
           $$STORE_DIR/JsonConfigurationStore.h
SOURCES += main.cc \
           $$PROTECTOR_DIR/DataProtector.cc \
           $$PROTECTOR_DIR/android/AndroidKeyStore.cc \
           $$PROTECTOR_DIR/android/DataProtectorAndroid.cc \
           $$STORE_DIR/JsonConfigurationStore.cc

manifestSource = $$PWD/android/AndroidManifest.xml
stageManifest.target = $$ANDROID_PACKAGE_SOURCE_DIR/AndroidManifest.xml
stageManifest.depends = $$manifestSource
stageManifest.commands = $$QMAKE_MKDIR $$shell_quote($$ANDROID_PACKAGE_SOURCE_DIR) && \
    $$QMAKE_COPY $$shell_quote($$manifestSource) $$shell_quote($$stageManifest.target)

bridgeSource = $$CUSTOM_DIR/android/$$BRIDGE_DIR/DataProtector.java
bridgeDestination = $$ANDROID_PACKAGE_SOURCE_DIR/$$BRIDGE_DIR
stageBridge.target = $$bridgeDestination/DataProtector.java
stageBridge.depends = $$bridgeSource
stageBridge.commands = $$QMAKE_MKDIR $$shell_quote($$bridgeDestination) && \
    $$QMAKE_COPY $$shell_quote($$bridgeSource) $$shell_quote($$stageBridge.target)

rsaProbeSource = $$PWD/android/$$BRIDGE_DIR/RsaWrappingProbe.java
stageRsaProbe.target = $$bridgeDestination/RsaWrappingProbe.java
stageRsaProbe.depends = $$rsaProbeSource
stageRsaProbe.commands = $$QMAKE_MKDIR $$shell_quote($$bridgeDestination) && \
    $$QMAKE_COPY $$shell_quote($$rsaProbeSource) $$shell_quote($$stageRsaProbe.target)

QMAKE_EXTRA_TARGETS += stageManifest stageBridge stageRsaProbe
PRE_TARGETDEPS += $$stageManifest.target $$stageBridge.target $$stageRsaProbe.target
