#include "DataProtector.h"
#include "JsonConfigurationStore.h"
#include "Configuration/linux/LinuxKeyStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <cstring>

using Result = DataProtector::Result;
using ReadResult = ConfigurationStoreInterface::ReadResult;

#define CHECK(condition, message) do { \
    if (!(condition)) { qCritical("FAIL: %s", message); return false; } \
} while (false)

bool writeFile(const QString& path, const QByteArray& data)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly)
        && file.write(data) == data.size() && file.commit();
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool unavailable(const QString& root)
{
    const QString id = QStringLiteral("qgc.linux.probe.unavailable");
    CHECK(LinuxKeyStore::keyStatus(id) == Result::BackendUnavailable, "unavailable keyring status");
    const QString dir = QDir(root).filePath(QStringLiteral("unavailable"));
    JsonConfigurationStore store(dir);
    QString error;
    CHECK(!store.write(QStringLiteral("ntrip"), {{QStringLiteral("password"), QStringLiteral("synthetic-password")}}, error),
          "unavailable keyring must reject writes");
    CHECK(!error.isEmpty() && !QFile::exists(QDir(dir).filePath(QStringLiteral("ntrip.enc"))),
          "unavailable keyring must not create ciphertext");
    qInfo("PASS: unavailable keyring rejects writes");
    return true;
}

bool protectorChecks()
{
    const QString id = QStringLiteral("qgc.linux.probe.key");
    const auto initial = LinuxKeyStore::keyStatus(id);
    CHECK(initial == Result::KeyMissing || initial == Result::Success, "initial key status");
    if (initial == Result::KeyMissing) {
        SensitiveBuffer missing;
        CHECK(LinuxKeyStore::loadKey(id, missing) == Result::KeyMissing, "missing key status");
    }
    CHECK(LinuxKeyStore::initializeKey(id) == Result::Success, "initialize key");
    CHECK(LinuxKeyStore::initializeKey(id) == Result::Success, "repeat key initialization");
    CHECK(LinuxKeyStore::keyStatus(id) == Result::Success, "key status after initialization");
    SensitiveBuffer firstKey;
    SensitiveBuffer secondKey;
    CHECK(LinuxKeyStore::loadKey(id, firstKey) == Result::Success && firstKey.size() == 32,
          "load wrapping key");
    CHECK(LinuxKeyStore::loadKey(id, secondKey) == Result::Success && secondKey.size() == 32
          && std::memcmp(firstKey.data(), secondKey.data(), 32) == 0, "wrapping key persistence");

    const DataProtector protector(id);
    const QByteArray context("synthetic-context");
    const QByteArray text("synthetic NTRIP credentials");
    SensitiveBuffer plain(text.size());
    std::memcpy(plain.data(), text.constData(), static_cast<size_t>(text.size()));
    QByteArray encrypted;
    QByteArray encryptedAgain;
    CHECK(protector.protect(plain, context, encrypted) == Result::Success, "encrypt");
    CHECK(protector.protect(plain, context, encryptedAgain) == Result::Success
          && encrypted != encryptedAgain, "fresh encryption randomness");
    CHECK(encrypted.startsWith("QGCLINUX") && !encrypted.contains(text), "encrypted format and plaintext absence");
    SensitiveBuffer output;
    CHECK(protector.unprotect(encrypted, context, output) == Result::Success
          && output.size() == text.size() && std::memcmp(output.data(), text.constData(), text.size()) == 0,
          "decrypt round trip");
    CHECK(protector.unprotect(encrypted, QByteArray("wrong-context"), output) != Result::Success
          && output.size() == text.size() && std::memcmp(output.data(), text.constData(), text.size()) == 0,
          "wrong context must fail without modifying output");
    CHECK(protector.unprotect(encrypted.left(1), context, output) == Result::InvalidData,
          "truncated record rejection");
    CHECK(protector.unprotect(encrypted.chopped(1), context, output) == Result::InvalidData,
          "truncated tag rejection");
    const int offsets[] = {0, 8, 9, 13, 17, 57, 69, encrypted.size() - 1};
    for (int offset : offsets) {
        CHECK(offset < encrypted.size(), "tamper offset");
        QByteArray modified = encrypted;
        modified[offset] = static_cast<char>(modified.at(offset) ^ 1);
        CHECK(protector.unprotect(modified, context, output) != Result::Success
              && output.size() == text.size() && std::memcmp(output.data(), text.constData(), text.size()) == 0,
              "tampered record rejection and output preservation");
    }
    const DataProtector missing(QStringLiteral("qgc.linux.probe.missing"));
    CHECK(missing.unprotect(encrypted, context, output) == Result::KeyMissing, "missing wrapping key rejection");
    qInfo("PASS: key lifecycle, round trip, randomness, binding and tampering");
    return true;
}

bool storeChecks(const QString& root)
{
    const QString dir = QDir(root).filePath(QStringLiteral("persistent-store"));
    const QString path = QDir(dir).filePath(QStringLiteral("ntrip.enc"));
    const QVariantMap document{{QStringLiteral("host"), QStringLiteral("synthetic.example")},
                               {QStringLiteral("password"), QStringLiteral("synthetic-password")}};
    const bool reopening = QFile::exists(path);
    QString error;
    {
        JsonConfigurationStore store(dir);
        QVariantMap loaded;
        if (reopening) {
            CHECK(store.read(QStringLiteral("ntrip"), loaded, error) == ReadResult::Loaded
                  && loaded == document, "persisted store reopen");
        } else {
            CHECK(store.write(QStringLiteral("ntrip"), document, error), "initial store write");
        }
    }
    const QByteArray ciphertext = readFile(path);
    CHECK(ciphertext.startsWith("QGCLINUX") && !ciphertext.contains("synthetic-password")
          && !ciphertext.contains("synthetic.example"), "store ciphertext format");
    CHECK((QFileInfo(path).permissions() & (QFileDevice::ReadGroup | QFileDevice::WriteGroup
          | QFileDevice::ReadOther | QFileDevice::WriteOther)) == 0, "store file permissions");
    {
        JsonConfigurationStore store(dir);
        QVariantMap loaded;
        CHECK(store.read(QStringLiteral("ntrip"), loaded, error) == ReadResult::Loaded
              && loaded == document, "store round trip");
    }

    const QString orphanDir = QDir(root).filePath(QStringLiteral("orphan-store"));
    CHECK(QDir().mkpath(orphanDir), "orphan directory");
    const QString orphan = QDir(orphanDir).filePath(QStringLiteral("existing.enc"));
    const QByteArray marker("synthetic orphan ciphertext");
    CHECK(writeFile(orphan, marker), "orphan fixture");
    {
        JsonConfigurationStore store(orphanDir);
        CHECK(!store.write(QStringLiteral("ntrip"), document, error) && !error.isEmpty(),
              "missing key with existing encrypted data must fail");
    }
    CHECK(readFile(orphan) == marker && !QFile::exists(QDir(orphanDir).filePath(QStringLiteral("ntrip.enc"))),
          "orphan file preserved");

    const QString movedDir = QDir(root).filePath(QStringLiteral("moved-store"));
    CHECK(QDir().mkpath(movedDir), "moved directory");
    const QString moved = QDir(movedDir).filePath(QStringLiteral("ntrip.enc"));
    CHECK(writeFile(moved, ciphertext), "moved ciphertext fixture");
    {
        JsonConfigurationStore store(movedDir);
        QVariantMap unchanged{{QStringLiteral("sentinel"), true}};
        const QVariantMap before = unchanged;
        CHECK(store.read(QStringLiteral("ntrip"), unchanged, error) == ReadResult::Error
              && unchanged == before && readFile(moved) == ciphertext,
              "directory binding and ciphertext preservation");
    }
    qInfo("PASS: store %s, file permissions, orphan-key safety and directory binding",
          reopening ? "reopened" : "saved");
    return true;
}

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("QgcLinuxEncryptionProbe"));
    if (app.arguments().size() != 3) {
        qCritical("Usage: DataProtectorLinux <available|unavailable> <fixture-dir>");
        return 2;
    }
    const QString root = QDir(app.arguments().at(2)).absolutePath();
    if (!QDir().mkpath(root)) {
        qCritical("FAIL: fixture root");
        return 2;
    }
    const bool ok = app.arguments().at(1) == QStringLiteral("unavailable")
        ? unavailable(root) : protectorChecks() && storeChecks(root);
    return ok ? 0 : 1;
}
