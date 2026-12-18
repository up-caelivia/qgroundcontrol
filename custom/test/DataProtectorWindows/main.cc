#include "NTRIPConfigurationMigration.h"
#include "NTRIPConfigurationCodec.h"
#include "NTRIPConfigurationValidation.h"
#include "DataProtector.h"
#include "JsonConfigurationStore.h"

#include <QDir>
#include <QFile>
#include <QCoreApplication>
#include <QSettings>
#include <QSaveFile>
#include <QStringList>
#include <QTemporaryDir>
#include <QtEndian>

#include <cstring>

namespace {

using Result = DataProtector::Result;

int fail(const char* operation, Result result = Result::BackendUnavailable)
{
    qCritical("DataProtector probe: %s failed (result %d)",
              operation, static_cast<int>(result));
    return 1;
}

bool writeFixture(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly)
        && file.write(bytes) == bytes.size()
        && file.commit();
}

bool readFixture(const QString& path, QByteArray& bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    bytes = file.readAll();
    return file.error() == QFileDevice::NoError;
}

bool testConfigurationStore(const QString& appDirectory)
{
    using ReadResult = ConfigurationStoreInterface::ReadResult;
    const QString key = QStringLiteral("ntrip");
    const QVariantMap expected {
        {QStringLiteral("username"), QStringLiteral("synthetic-user")},
        {QStringLiteral("password"), QStringLiteral("synthetic-password")},
        {QStringLiteral("host"), QStringLiteral("synthetic.example")}
    };
    QString error;
    const QString persistentDir = QDir(appDirectory).filePath(QStringLiteral("store-persistence"));
    const QString encryptedPath = QDir(persistentDir).filePath(QStringLiteral("ntrip.enc"));
    const bool reopening = QFile::exists(encryptedPath);
    {
        JsonConfigurationStore store(persistentDir);
        QVariantMap loaded;
        if (reopening) {
            if (store.read(key, loaded, error) != ReadResult::Loaded || loaded != expected) {
                return false;
            }
        } else if (!store.write(key, expected, error)) {
            return false;
        }
    }
    QByteArray encrypted;
    if (!readFixture(encryptedPath, encrypted)
        || encrypted.contains("synthetic-user")
        || encrypted.contains("synthetic-password")
        || encrypted.contains("synthetic.example")) {
        return false;
    }
    {
        JsonConfigurationStore store(persistentDir);
        QVariantMap loaded;
        if (store.read(key, loaded, error) != ReadResult::Loaded || loaded != expected) {
            return false;
        }
    }
    qInfo("DataProtector probe: store %s.",
          reopening ? "reopened persisted profile" : "saved encrypted profile");

    QTemporaryDir temporaryDir(QDir(appDirectory).filePath(QStringLiteral("store-checks-XXXXXX")));
    if (!temporaryDir.isValid()) {
        return false;
    }
    const QString jsonPath = QDir(temporaryDir.path()).filePath(QStringLiteral("ntrip.json"));
    const QString ciphertextPath = QDir(temporaryDir.path()).filePath(QStringLiteral("ntrip.enc"));
    const QByteArray strayJson("{\"username\":\"different-synthetic-user\"}");
    if (!writeFixture(jsonPath, strayJson)) {
        return false;
    }

    JsonConfigurationStore store(temporaryDir.path());
    const QVariantMap sentinel {{QStringLiteral("sentinel"), true}};
    QVariantMap loaded = sentinel;
    if (store.read(key, loaded, error) != ReadResult::NotFound
        || loaded != sentinel || QFile::exists(ciphertextPath)) {
        return false;
    }
    if (!store.write(key, expected, error)
        || store.read(key, loaded, error) != ReadResult::Loaded || loaded != expected) {
        return false;
    }

    if (!readFixture(ciphertextPath, encrypted) || encrypted.isEmpty()) {
        return false;
    }
    encrypted[encrypted.size() - 1] = static_cast<char>(encrypted.at(encrypted.size() - 1) ^ 1);
    if (!writeFixture(ciphertextPath, encrypted)) {
        return false;
    }
    loaded = sentinel;
    if (store.read(key, loaded, error) != ReadResult::Error || loaded != sentinel) {
        return false;
    }

    QByteArray preserved;
    if (!readFixture(ciphertextPath, preserved) || preserved != encrypted
        || !readFixture(jsonPath, preserved) || preserved != strayJson) {
        return false;
    }
    qInfo("DataProtector probe: plaintext JSON ignored and damaged ciphertext preserved.");
    return true;
}

bool testProfileValidation()
{
    NTRIPConfiguration profile;
    profile.id = QStringLiteral("9d360aea-1434-4b1e-b17d-1696882dc835");
    profile.name = QStringLiteral("Synthetic profile");
    profile.port = 2101;
    profile.mountpoint = QStringLiteral("TEST");
    profile.username = QStringLiteral("synthetic-user");
    profile.password = QStringLiteral(" password: with spaces! ");
    QString error;

    const QStringList validHosts{
        QStringLiteral("Caster"),
        QStringLiteral("caster-2.example."),
        QStringLiteral("192.0.2.10"),
        QStringLiteral("2001:db8::1"),
        QStringLiteral("fe80::1%eth0"),
        QStringLiteral("b\u00fccher.example")
    };
    for (const QString& host : validHosts) {
        profile.hostAddress = host;
        if (!NTRIPConfigurationValidation::validate(profile, error)) {
            return false;
        }
    }

    const QStringList invalidHosts{
        QStringLiteral("bad_name.example"),
        QStringLiteral("caster..example"),
        QStringLiteral("-caster.example"),
        QStringLiteral("caster-.example"),
        QStringLiteral("192.0.2.999"),
        QStringLiteral("127.1"),
        QStringLiteral("fe80::1%eth0!"),
        QStringLiteral("[2001:db8::1]"),
        QStringLiteral("caster.example:2101"),
        QStringLiteral("https://caster.example"),
        QString(64, QLatin1Char('a')) + QStringLiteral(".example")
    };
    for (const QString& host : invalidHosts) {
        profile.hostAddress = host;
        if (NTRIPConfigurationValidation::validate(profile, error) || error.isEmpty()) {
            return false;
        }
    }

    profile.hostAddress = QStringLiteral("caster.example");
    profile.username.append(QLatin1Char('\n'));
    if (NTRIPConfigurationValidation::validate(profile, error) || error.isEmpty()) {
        return false;
    }
    profile.username.chop(1);
    profile.password.append(QChar(0x7f));
    if (NTRIPConfigurationValidation::validate(profile, error) || error.isEmpty()) {
        return false;
    }
    qInfo("DataProtector probe: hostname and credential validation passed.");
    return true;
}

bool testIniMigration(const QString& directory)
{
    const QString settingsPath = QDir(directory).filePath(QStringLiteral("ini-settings"));
    if (!QDir().mkpath(settingsPath)) {
        return false;
    }
    QCoreApplication::setOrganizationName(QStringLiteral("NtripProbe"));
    QCoreApplication::setApplicationName(QStringLiteral("PersistenceTest"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsPath);
    {
        QSettings settings;
        settings.clear();
        settings.setValue(QStringLiteral("NTRIP/ntripServerHostAddress"), QStringLiteral("synthetic.example"));
        settings.setValue(QStringLiteral("NTRIP/ntripServerPort"), 2101);
        settings.setValue(QStringLiteral("NTRIP/ntripUsername"), QStringLiteral("synthetic-user"));
        settings.setValue(QStringLiteral("NTRIP/ntripPassword"), QStringLiteral("synthetic-password"));
        settings.setValue(QStringLiteral("NTRIP/ntripMountpoint"), QStringLiteral("TEST"));
        settings.setValue(QStringLiteral("unrelated"), 42);
        settings.sync();
        if (settings.status() != QSettings::NoError) return false;
    }
    QString error;
    const QString startupKey = QStringLiteral("NTRIP/ntripServerConnectEnabled");
    const QString invalidStartup = QStringLiteral("invalid");
    QSettings settings;
    settings.setValue(startupKey, invalidStartup);
    settings.sync();
    NTRIPProfileDocument imported;
    if (settings.status() != QSettings::NoError
        || NTRIPConfigurationMigration::readLegacy(imported, error)
        || error.isEmpty() || !imported.profiles.isEmpty()
        || settings.value(startupKey).toString() != invalidStartup) {
        return false;
    }
    settings.setValue(startupKey, false);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        return false;
    }

    QString fingerprint;
    if (!NTRIPConfigurationMigration::readLegacy(imported, error, &fingerprint)
        || imported.profiles.size() != 1 || fingerprint.isEmpty()) {
        return false;
    }
    const auto profile = imported.profiles.cbegin().value();
    if (profile.hostAddress != QStringLiteral("synthetic.example")
        || profile.password != QStringLiteral("synthetic-password") || profile.port != 2101) return false;
    const QString markerKey = QStringLiteral("pendingLegacyCleanup");
    QVariantMap document = NTRIPConfigurationCodec::encode(imported);
    document.insert(markerKey, fingerprint);
    const QString storePath = QDir(directory).filePath(QStringLiteral("ini-store"));
    {
        JsonConfigurationStore store(storePath);
        if (!store.write(QStringLiteral("ntrip"), document, error)) {
            return false;
        }
    }

    QVariantMap restored;
    {
        // Recreate the store to exercise the state left before plaintext cleanup.
        JsonConfigurationStore store(storePath);
        if (store.read(QStringLiteral("ntrip"), restored, error) != ConfigurationStoreInterface::ReadResult::Loaded
            || restored != document) {
            return false;
        }
    }
    const QString savedFingerprint = restored.value(markerKey).toString();
    const QString passwordKey = QStringLiteral("NTRIP/ntripPassword");
    const QString changedPassword = QStringLiteral("changed-synthetic-password");
    {
        QSettings settings;
        settings.setValue(passwordKey, changedPassword);
        settings.sync();
        if (settings.status() != QSettings::NoError
            || NTRIPConfigurationMigration::removeLegacy(savedFingerprint, error)
            || error.isEmpty()
            || settings.value(passwordKey).toString() != changedPassword) {
            return false;
        }
        settings.setValue(passwordKey, profile.password);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            return false;
        }
    }
    if (!NTRIPConfigurationMigration::removeLegacy(savedFingerprint, error)
        || !NTRIPConfigurationMigration::removeLegacy(savedFingerprint, error)) {
        return false;
    }
    {
        QSettings settings;
        if (settings.contains(QStringLiteral("NTRIP/ntripPassword"))
            || settings.value(QStringLiteral("unrelated")).toInt() != 42) return false;
        JsonConfigurationStore store(storePath);
        QVariantMap restored;
        NTRIPProfileDocument decoded;
        if (store.read(QStringLiteral("ntrip"), restored, error) != ConfigurationStoreInterface::ReadResult::Loaded
            || !NTRIPConfigurationCodec::decode(restored, decoded, error)
            || decoded.profiles.size() != 1
            || decoded.profiles.cbegin().value().password != QStringLiteral("synthetic-password")) return false;
    }
    qInfo("DataProtector probe: INI import, conflict preservation, repeated cleanup and reopen passed (component sequence).");
    return true;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    if (app.arguments().size() != 2 || !QDir().mkpath(app.arguments().at(1))) return fail("fixture directory");
    const QString directory = app.arguments().at(1);
    if (!testProfileValidation()) return fail("profile validation");
    if (!testConfigurationStore(directory) || !testIniMigration(directory)) return fail("store or INI checks");
    const DataProtector protector(QStringLiteral("org.qgroundcontrol.dataprotectorprobe.key"));
    const QByteArray context("dataprotector-probe:v1");
    constexpr char sample[] = "Synthetic NTRIP record";
    constexpr int sampleSize = sizeof(sample) - 1;
    SensitiveBuffer input(sampleSize);
    std::memcpy(input.data(), sample, sampleSize);

    QByteArray ciphertext;
    QByteArray repeatedSave;
    if (protector.protect(input, context, ciphertext) != Result::Success
        || protector.protect(input, context, repeatedSave) != Result::Success
        || ciphertext == repeatedSave) {
        return fail("AES-GCM saves with fresh keys and nonces");
    }
    const auto matchesSample = [&sample, sampleSize](const SensitiveBuffer& output) {
        return output.size() == sampleSize
            && std::memcmp(output.data(), sample, sampleSize) == 0;
    };
    SensitiveBuffer output;
    if (protector.unprotect(ciphertext, context, output) != Result::Success
        || !matchesSample(output)
        || protector.unprotect(repeatedSave, context, output) != Result::Success
        || !matchesSample(output)) {
        return fail("DPAPI and AES-GCM round trip");
    }

    constexpr int wrappedKeyLengthOffset = 9;
    constexpr int headerSize = 17;
    constexpr int nonceSize = 12;
    constexpr int tagSize = 16;
    constexpr int fixedSize = headerSize + nonceSize + tagSize;
    if (!ciphertext.startsWith("QGCDPAPI") || ciphertext.size() <= fixedSize + sampleSize) {
        return fail("versioned ciphertext layout");
    }

    const quint32 wrappedSize = qFromBigEndian<quint32>(
        ciphertext.constData() + wrappedKeyLengthOffset);
    if (wrappedSize != static_cast<quint32>(ciphertext.size() - fixedSize - sampleSize)) {
        return fail("wrapped key length");
    }

    // Reuse a populated output buffer to verify that failed reads leave it intact.
    if (protector.unprotect(ciphertext.left(1), context, output) == Result::Success
        || !matchesSample(output)
        || protector.unprotect(ciphertext, QByteArray("different-context"), output) == Result::Success
        || !matchesSample(output)
        || protector.unprotect(ciphertext.chopped(1), context, output) == Result::Success
        || !matchesSample(output)) {
        return fail("truncated record or wrong context rejection");
    }

    const int nonceOffset = headerSize + static_cast<int>(wrappedSize);
    const int changedOffsets[]{
        0, 8, wrappedKeyLengthOffset, 13, headerSize, nonceOffset,
        nonceOffset + nonceSize, ciphertext.size() - 1
    };
    for (int offset : changedOffsets) {
        QByteArray changed = ciphertext;
        changed[offset] = static_cast<char>(changed.at(offset) ^ 1);
        const auto result = protector.unprotect(changed, context, output);
        if (result == Result::Success || !matchesSample(output)
            || (offset >= nonceOffset && result != Result::InvalidData)) {
            return fail("modified record rejection", result);
        }
    }

    qInfo("DataProtector probe: round trip, fresh saves, wrong context and tamper rejection passed.");
    return 0;
}
