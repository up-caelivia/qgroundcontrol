#include "AndroidKeyStore.h"
#include "DataProtector.h"
#include "JsonConfigurationStore.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtAndroidExtras/QAndroidJniObject>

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
    const QString storeKey = QStringLiteral("qgc.configuration.store");
    const auto initialStatus = AndroidKeyStore::keyStatus(storeKey);
    if (initialStatus == Result::KeyMissing) {
        QTemporaryDir missingDir(QDir(appDirectory).filePath(QStringLiteral("missing-key-XXXXXX")));
        if (!missingDir.isValid()) {
            return false;
        }
        const QString protectedPath = QDir(missingDir.path()).filePath(QStringLiteral("existing.enc"));
        const QString legacyPath = QDir(missingDir.path()).filePath(QStringLiteral("ntrip.json"));
        const QByteArray fixture("synthetic encrypted fixture");
        const QByteArray legacy("{\"username\":\"synthetic-user\"}");
        if (!writeFixture(protectedPath, fixture) || !writeFixture(legacyPath, legacy)) {
            return false;
        }
        JsonConfigurationStore store(missingDir.path());
        QVariantMap loaded;
        if (store.read(key, loaded, error) != ReadResult::NotFound
            || store.write(key, expected, error)
            || AndroidKeyStore::keyStatus(storeKey) != Result::KeyMissing) {
            return false;
        }
        QByteArray preserved;
        if (!readFixture(protectedPath, preserved) || preserved != fixture
            || !readFixture(legacyPath, preserved) || preserved != legacy
            || QFile::exists(QDir(missingDir.path()).filePath(QStringLiteral("ntrip.enc")))) {
            return false;
        }
        QTemporaryDir existingDir(QDir(appDirectory).filePath(QStringLiteral("missing-key-existing-XXXXXX")));
        if (!existingDir.isValid()) {
            return false;
        }
        const QString existingPath = QDir(existingDir.path()).filePath(QStringLiteral("ntrip.enc"));
        const QByteArray existingCiphertext(40, 'x');
        if (!writeFixture(existingPath, existingCiphertext)) {
            return false;
        }
        {
            JsonConfigurationStore existingStore(existingDir.path());
            QVariantMap unchanged {{QStringLiteral("sentinel"), true}};
            const QVariantMap before = unchanged;
            error.clear();
            if (existingStore.read(key, unchanged, error) != ReadResult::Error
                || error.isEmpty() || unchanged != before
                || AndroidKeyStore::keyStatus(storeKey) != Result::KeyMissing) {
                return false;
            }
            error.clear();
            if (existingStore.write(key, expected, error) || error.isEmpty()) {
                return false;
            }
        }
        if (!readFixture(existingPath, preserved) || preserved != existingCiphertext
            || AndroidKeyStore::keyStatus(storeKey) != Result::KeyMissing) {
            return false;
        }
        qInfo("DataProtector probe: missing-key store checks passed; existing ciphertext preserved.");
    } else if (initialStatus == Result::Success) {
        qInfo("DataProtector probe: missing-key store check skipped; test key already exists.");
    } else {
        return false;
    }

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

} // namespace

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);

    const QString directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (directory.isEmpty() || !QDir().mkpath(directory)) {
        return fail("opening private app storage");
    }

    if (!testConfigurationStore(directory)) {
        return fail("configuration store checks");
    }

    const QString path = QDir(directory).filePath(QStringLiteral("synthetic-record.bin"));
    const QString keyId = QStringLiteral("org.qgroundcontrol.dataprotectorprobe.key");
    const DataProtector protector(keyId);
    const QByteArray context("dataprotector-probe:v1");
    constexpr char sample[] = "Synthetic NTRIP record";
    constexpr int sampleSize = sizeof(sample) - 1;

    QByteArray ciphertext;
    QFile existing(path);
    const bool reopening = existing.exists();

    if (reopening) {
        if (!existing.open(QIODevice::ReadOnly) || existing.size() > 4096) {
            return fail("reading persisted ciphertext");
        }
        ciphertext = existing.readAll();
        if (existing.error() != QFileDevice::NoError) {
            return fail("reading persisted ciphertext");
        }
    } else {
        auto result = AndroidKeyStore::initializeKey(keyId);
        if (result != Result::Success) {
            return fail("initializing the key", result);
        }

        SensitiveBuffer input(sampleSize);
        std::memcpy(input.data(), sample, sampleSize);
        result = protector.protect(input, context, ciphertext);
        if (result != Result::Success) {
            return fail("encrypting the synthetic record", result);
        }
    }

    {
        SensitiveBuffer output;
        const auto result = protector.unprotect(ciphertext, context, output);
        if (result != Result::Success || output.size() != sampleSize
            || std::memcmp(output.data(), sample, sampleSize) != 0) {
            return fail("verifying the synthetic record", result);
        }
    }

    SensitiveBuffer rejected;
    if (protector.unprotect(ciphertext.left(1), context, rejected)
            != Result::InvalidData || rejected.size() != 0) {
        return fail("rejecting a truncated record");
    }

    if (protector.unprotect(ciphertext, QByteArray("different-context"), rejected)
            != Result::InvalidData || rejected.size() != 0) {
        return fail("rejecting the wrong context");
    }

    QByteArray tampered = ciphertext;
    const int last = tampered.size() - 1;
    tampered[last] = static_cast<char>(tampered.at(last) ^ 1);
    if (protector.unprotect(tampered, context, rejected)
            != Result::InvalidData || rejected.size() != 0) {
        return fail("rejecting a modified tag");
    }

    const DataProtector missingKey(QStringLiteral("org.qgroundcontrol.dataprotectorprobe.missing"));
    if (missingKey.unprotect(ciphertext, context, rejected)
            != Result::KeyMissing || rejected.size() != 0) {
        return fail("opening a record without its key");
    }

    if (!reopening) {
        QSaveFile file(path);
        file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly) || file.write(ciphertext) != ciphertext.size()
            || !file.commit()) {
            return fail("committing the encrypted record");
        }
    }

    const auto alias = QAndroidJniObject::fromString(keyId);
    const auto level = QAndroidJniObject::callStaticObjectMethod(
        "org/mavlink/qgroundcontrol/DataProtector",
        "keySecurityLevel",
        "(Ljava/lang/String;)Ljava/lang/String;",
        alias.object<jstring>());
    const QString protection = level.isValid() ? level.toString() : QStringLiteral("unknown");
    const int sdk = QAndroidJniObject::getStaticField<jint>("android/os/Build$VERSION", "SDK_INT");
    qInfo("DataProtector probe: Android API %d, key protection: %s", sdk, qPrintable(protection));

    qInfo("DataProtector probe: %s. All rejection checks passed.",
          reopening ? "reopened persisted ciphertext" : "saved ciphertext");

    const auto probeDirectory = QAndroidJniObject::fromString(directory);
    const jboolean rsaPassed = QAndroidJniObject::callStaticMethod<jboolean>(
        "org/mavlink/qgroundcontrol/RsaWrappingProbe",
        "run",
        "(Ljava/lang/String;)Z",
        probeDirectory.object<jstring>());
    if (rsaPassed != JNI_TRUE) {
        return fail("RSA wrapping probe");
    }
    return 0;
}
