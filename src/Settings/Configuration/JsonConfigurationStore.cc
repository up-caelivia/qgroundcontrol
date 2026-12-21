/****************************************************************************
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

#include "JsonConfigurationStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMetaType>
#include <QMutexLocker>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <cmath>
#include <utility>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <sys/stat.h>
#elif defined(Q_OS_WIN)
#include <qt_windows.h>
#endif

#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION
#ifdef Q_OS_ANDROID
#include "Configuration/android/AndroidKeyStore.h"
#elif defined(QGC_LINUX_CONFIGURATION_ENCRYPTION)
#include "Configuration/linux/LinuxKeyStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <dirent.h>
#endif
#include "Configuration/DataProtector.h"
#endif

#include <cstring>

namespace {

using ReadResult = ConfigurationStoreInterface::ReadResult;

constexpr qint64 MaxDocumentBytes = 1024 * 1024;
constexpr int MaxDocumentDepth = 16;

enum class DocumentStatus {
    Missing,
    Present,
    Error
};

bool isJsonCompatible(const QVariant& value, int depth = 0)
{
    if (depth > MaxDocumentDepth) {
        return false;
    }

    if (!value.isValid()) {
        return true;
    }

    switch (value.userType()) {
    case QMetaType::Nullptr:
    case QMetaType::Bool:
    case QMetaType::QString:
    case QMetaType::QStringList:
    case QMetaType::Int:
    case QMetaType::UInt:
        return true;

    case QMetaType::LongLong: {
        const qlonglong number = value.toLongLong();
        return number >= -9007199254740991LL
            && number <= 9007199254740991LL;
    }

    case QMetaType::ULongLong:
        return value.toULongLong() <= 9007199254740991ULL;

    case QMetaType::Float:
    case QMetaType::Double:
        return std::isfinite(value.toDouble());

    case QMetaType::QVariantList: {
        const QVariantList list = value.toList();

        for (const QVariant& entry : list) {
            if (!isJsonCompatible(entry, depth + 1)) {
                return false;
            }
        }

        return true;
    }

    case QMetaType::QVariantMap: {
        const QVariantMap map = value.toMap();

        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            if (!isJsonCompatible(it.value(), depth + 1)) {
                return false;
            }
        }

        return true;
    }

    default:
        return false;
    }
}

DocumentStatus documentStatus(const QString& path, QString& error)
{
#ifdef Q_OS_UNIX
    struct stat status {};
    const QByteArray encodedPath = QFile::encodeName(path);

    if (::lstat(encodedPath.constData(), &status) == 0) {
        if (!S_ISREG(status.st_mode)) {
            error = QObject::tr(
                "The configuration document is not a regular file.");
            return DocumentStatus::Error;
        }

        return DocumentStatus::Present;
    }

    const int nativeError = errno;

    if (nativeError == ENOENT) {
        return DocumentStatus::Missing;
    }

    error = QObject::tr("Cannot inspect the configuration document.");
    return DocumentStatus::Error;
#elif defined(Q_OS_WIN)
    const DWORD attributes = GetFileAttributesW(
        reinterpret_cast<LPCWSTR>(path.utf16()));

    if (attributes == INVALID_FILE_ATTRIBUTES) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            return DocumentStatus::Missing;
        }

        error = QObject::tr("Cannot inspect the configuration document.");
        return DocumentStatus::Error;
    }

    if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
        error = QObject::tr(
            "The configuration document is not a regular file.");
        return DocumentStatus::Error;
    }

    return DocumentStatus::Present;
#else
    Q_UNUSED(path);
    error = QObject::tr("Configuration storage is unsupported on this platform.");
    return DocumentStatus::Error;
#endif
}

ReadResult readDocument(
    const QString& path, qint64 maxBytes, QByteArray& bytes, QString& error)
{
    const DocumentStatus status = documentStatus(path, error);
    if (status == DocumentStatus::Error) {
        return ReadResult::Error;
    }
    if (status == DocumentStatus::Missing) {
        return ReadResult::NotFound;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = QObject::tr("Cannot open the configuration document.");
        return ReadResult::Error;
    }

    QByteArray candidate = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError) {
        error = QObject::tr("Cannot read the configuration document.");
        return ReadResult::Error;
    }
    if (candidate.size() > maxBytes) {
        error = QObject::tr("The configuration document is too large.");
        return ReadResult::Error;
    }

    bytes = std::move(candidate);
    return ReadResult::Loaded;
}

bool parseDocument(const QByteArray& bytes, QVariantMap& document, QString& error)
{
    if (bytes.size() > MaxDocumentBytes) {
        error = QObject::tr("The configuration document is too large.");
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument json = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !json.isObject()) {
        error = QObject::tr("The configuration document contains invalid JSON.");
        return false;
    }

    QVariantMap candidate = json.object().toVariantMap();
    if (!isJsonCompatible(candidate)) {
        error = QObject::tr(
            "The configuration document exceeds the supported structure.");
        return false;
    }

    document = std::move(candidate);
    return true;
}

#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION

constexpr char configurationKeyId[] = "qgc.configuration.store";

#ifdef Q_OS_ANDROID
constexpr qint64 maxEncryptedDocumentBytes = MaxDocumentBytes + 12 + 16;
#else
constexpr qint64 maxEncryptedDocumentBytes = 2 * MaxDocumentBytes;
#endif

QString configurationKeyIdForDirectory(const QString& directory)
{
#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
    const QString canonicalPath = QFileInfo(directory).canonicalFilePath();
    if (canonicalPath.isEmpty()) {
        return {};
    }

    const QByteArray digest = QCryptographicHash::hash(
        QFile::encodeName(canonicalPath), QCryptographicHash::Sha256).toHex();

    return QStringLiteral("%1:%2:%3").arg(
        QString::fromLatin1(configurationKeyId),
        QCoreApplication::applicationName(),
        QString::fromLatin1(digest));
#else
    Q_UNUSED(directory);
    return QString::fromLatin1(configurationKeyId);
#endif
}

QByteArray configurationContext(const QString& documentKey)
{
    return QByteArrayLiteral("qgc.configuration.store:")
        + documentKey.toUtf8();
}

#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
QString keyringError(DataProtector::Result result)
{
    switch (result) {
    case DataProtector::Result::KeyringLocked:
        return QObject::tr("The desktop keyring is locked. Unlock it in your system keyring manager and try again.");
    case DataProtector::Result::DefaultKeyringMissing:
        return QObject::tr("No default desktop keyring is configured.");
    default:
        return {};
    }
}
#endif

bool encryptDocument(
    const QString& keyId,
    const QString& documentKey,
    const QByteArray& json,
    QByteArray& encryptedDocument,
    QString& error);

bool decryptDocument(
    const QString& keyId,
    const QString& documentKey,
    const QByteArray& encryptedDocument,
    QByteArray& json,
    QString& error);

#if defined(Q_OS_ANDROID) || defined(QGC_LINUX_CONFIGURATION_ENCRYPTION)
#ifdef Q_OS_ANDROID
namespace ConfigurationKeyStore = AndroidKeyStore;
#else
namespace ConfigurationKeyStore = LinuxKeyStore;
#endif

bool canInitializeKey(const QString& directory, QString& error)
{
#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
    const auto closeDirectory = [](DIR* entries) { closedir(entries); };
    const QByteArray directoryPath = QFile::encodeName(directory);
    std::unique_ptr<DIR, decltype(closeDirectory)> entries(
        opendir(directoryPath.constData()), closeDirectory);
    if (!entries) {
        error = QObject::tr("Cannot inspect the configuration directory.");
        return false;
    }

    for (;;) {
        errno = 0;
        const dirent* entry = readdir(entries.get());
        if (!entry) {
            if (errno != 0) {
                error = QObject::tr("Cannot inspect the configuration directory.");
                return false;
            }
            return true;
        }

        const QByteArray name = QByteArray::fromRawData(
            entry->d_name, static_cast<int>(std::strlen(entry->d_name)));
        if (name.endsWith(".enc")) {
            break;
        }
    }
#else
    const QDir dir(directory);
    if (!QFileInfo(directory).isReadable()) {
        error = QObject::tr("Cannot inspect the configuration directory.");
        return false;
    }
    const QStringList files = dir.entryList(
        {QStringLiteral("*.enc")},
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    if (files.isEmpty()) {
        return true;
    }
#endif

    error = QObject::tr("An encrypted configuration exists, but its key is missing.");
    return false;
}

bool ensureKey(const QString& directory, const QString& keyId, QString& error)
{
    using Result = DataProtector::Result;

    const auto status = ConfigurationKeyStore::keyStatus(keyId);
    if (status == Result::Success) {
        return true;
    }
#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
    error = keyringError(status);
    if (!error.isEmpty()) {
        return false;
    }
#endif
    if (status != Result::KeyMissing) {
        error = QObject::tr("The configuration encryption service is unavailable.");
        return false;
    }
    if (!canInitializeKey(directory, error)) {
        return false;
    }
    const auto initialized = ConfigurationKeyStore::initializeKey(keyId);
#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
    error = keyringError(initialized);
    if (!error.isEmpty()) {
        return false;
    }
#endif
    if (initialized != Result::Success) {
        error = QObject::tr("Cannot initialize the configuration encryption key.");
        return false;
    }
    return true;
}
#endif
#endif

bool writeDocument(const QString& path, const QByteArray& bytes, QString& error)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        error = QObject::tr("Cannot open the configuration document for writing.");
        return false;
    }
#ifdef Q_OS_UNIX
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        file.cancelWriting();
        error = QObject::tr("Cannot restrict configuration-file permissions.");
        return false;
    }
#endif
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        error = QObject::tr("Cannot write the complete configuration document.");
        return false;
    }
    if (!file.commit()) {
        error = QObject::tr("Cannot commit the configuration document.");
        return false;
    }
    return true;
}

} // namespace

JsonConfigurationStore::JsonConfigurationStore(const QString& directory)
    : _directory(QDir::cleanPath(directory))
{
}

JsonConfigurationStore::~JsonConfigurationStore() = default;

bool JsonConfigurationStore::_preparePath(
    const QString& key,
    QString& path,
    QString& error) const
{
    static const QRegularExpression validKey(
        QStringLiteral("\\A[a-z][a-z0-9-]{0,63}\\z"));

    if (!validKey.match(key).hasMatch()) {
        error = QObject::tr("Invalid configuration document key.");
        return false;
    }

    if (!QDir::isAbsolutePath(_directory)) {
        error = QObject::tr(
            "The configuration directory must be an absolute path.");
        return false;
    }

    if (!_lock) {
        const QFileInfo directoryInfo(_directory);

        if (directoryInfo.isSymLink()
            || (directoryInfo.exists() && !directoryInfo.isDir())) {
            error = QObject::tr("The configuration directory is invalid.");
            return false;
        }

        if (!QDir().mkpath(_directory)) {
            error = QObject::tr("Cannot create the configuration directory.");
            return false;
        }

#ifdef Q_OS_UNIX
        const QFileDevice::Permissions permissions =
            QFileDevice::ReadOwner
            | QFileDevice::WriteOwner
            | QFileDevice::ExeOwner;

        if (!QFile::setPermissions(_directory, permissions)) {
            error = QObject::tr(
                "Cannot restrict configuration-directory permissions.");
            return false;
        }
#endif

        std::unique_ptr<QLockFile> lock(new QLockFile(
            QDir(_directory).filePath(
                QStringLiteral(".configuration-store.lock"))));

        // Retain the single-writer lock from before loading until destruction.
        lock->setStaleLockTime(0);

        if (!lock->tryLock(0)) {
            error = QObject::tr(
                "The configuration store is unavailable or is being "
                "used by another application instance.");
            return false;
        }

        _lock = std::move(lock);
    }

#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION
    path = QDir(_directory).filePath(key + QStringLiteral(".enc"));
#else
    path = QDir(_directory).filePath(key + QStringLiteral(".json"));
#endif
    return true;
}

ConfigurationStoreInterface::ReadResult JsonConfigurationStore::read(
    const QString& key,
    QVariantMap& document,
    QString& error) const
{
    error.clear();
    QMutexLocker locker(&_mutex);
    QString path;
    if (!_preparePath(key, path, error)) {
        return ReadResult::Error;
    }

    QByteArray bytes;
#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION
    QByteArray ciphertext;
    const ReadResult status = readDocument(path, maxEncryptedDocumentBytes, ciphertext, error);
    if (status != ReadResult::Loaded) {
        return status;
    }
    const QString keyId = configurationKeyIdForDirectory(_directory);
    if (!decryptDocument(keyId, key, ciphertext, bytes, error)) {
        return ReadResult::Error;
    }
#else
    const ReadResult status = readDocument(path, MaxDocumentBytes, bytes, error);
    if (status != ReadResult::Loaded) {
        return status;
    }
#endif
    return parseDocument(bytes, document, error) ? ReadResult::Loaded : ReadResult::Error;
}

bool JsonConfigurationStore::write(
    const QString& key,
    const QVariantMap& document,
    QString& error)
{
    error.clear();

    if (!isJsonCompatible(document)) {
        error = QObject::tr(
            "The configuration document contains unsupported values.");
        return false;
    }

    const QByteArray bytes =
        QJsonDocument(QJsonObject::fromVariantMap(document))
            .toJson(QJsonDocument::Compact);

    if (bytes.size() > MaxDocumentBytes) {
        error = QObject::tr("The configuration document is too large.");
        return false;
    }

    QByteArray candidate = bytes;

    QMutexLocker locker(&_mutex);
    QString path;

    if (!_preparePath(key, path, error)) {
        return false;
    }

    const DocumentStatus status = documentStatus(path, error);

    if (status == DocumentStatus::Error) {
        return false;
    }

#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION
    const QString keyId = configurationKeyIdForDirectory(_directory);
#if defined(Q_OS_ANDROID) || defined(QGC_LINUX_CONFIGURATION_ENCRYPTION)
    if (!ensureKey(_directory, keyId, error)) {
        return false;
    }
#endif
    if (!encryptDocument(keyId, key, bytes, candidate, error)) {
        return false;
    }
#endif

    return writeDocument(path, candidate, error);
}

bool JsonConfigurationStore::remove(const QString& key, QString& error)
{
    error.clear();
    QMutexLocker locker(&_mutex);
    QString path;

    if (!_preparePath(key, path, error)) {
        return false;
    }

    const DocumentStatus status = documentStatus(path, error);

    if (status == DocumentStatus::Error) {
        return false;
    }

    if (status == DocumentStatus::Present && !QFile::remove(path)) {
        error = QObject::tr("Cannot remove the configuration document.");
        return false;
    }

    return true;
}

namespace {

#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION

bool encryptDocument(
    const QString& keyId,
    const QString& documentKey,
    const QByteArray& json,
    QByteArray& encryptedDocument,
    QString& error)
{
    if (json.isEmpty()) {
        error = QObject::tr(
            "The configuration document is empty.");
        return false;
    }

    SensitiveBuffer plaintext(json.size());

    std::memcpy(
        plaintext.data(),
        json.constData(),
        static_cast<size_t>(json.size()));

    const DataProtector protector(keyId);

    QByteArray candidate;

    const DataProtector::Result result = protector.protect(
        plaintext,
        configurationContext(documentKey),
        candidate);

#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
    error = keyringError(result);
    if (!error.isEmpty()) {
        return false;
    }
#endif
    if (result != DataProtector::Result::Success) {
        error = QObject::tr("Cannot encrypt the configuration document.");
        return false;
    }

    if (candidate.size() > maxEncryptedDocumentBytes) {
        error = QObject::tr(
            "The encrypted configuration document is too large.");
        return false;
    }

    encryptedDocument = std::move(candidate);
    return true;
}


bool decryptDocument(
    const QString& keyId,
    const QString& documentKey,
    const QByteArray& encryptedDocument,
    QByteArray& json,
    QString& error)
{
    const DataProtector protector(keyId);
    SensitiveBuffer plaintext;

    const DataProtector::Result result = protector.unprotect(
        encryptedDocument,
        configurationContext(documentKey),
        plaintext);

    switch (result) {
    case DataProtector::Result::Success:
        break;
    case DataProtector::Result::InvalidData:
        error = QObject::tr(
            "The configuration document failed authentication.");
        return false;
    case DataProtector::Result::KeyMissing:
        error = QObject::tr(
            "The configuration encryption key is unavailable.");
        return false;
    case DataProtector::Result::BackendUnavailable:
        error = QObject::tr(
            "The configuration encryption service is unavailable.");
        return false;
#ifdef QGC_LINUX_CONFIGURATION_ENCRYPTION
    case DataProtector::Result::KeyringLocked:
    case DataProtector::Result::DefaultKeyringMissing:
        error = keyringError(result);
        return false;
#endif
    case DataProtector::Result::Unsupported:
        error = QObject::tr(
            "Configuration encryption is not supported on this device.");
        return false;
    }

    QByteArray candidate(
        plaintext.data(),
        plaintext.size());

    json = std::move(candidate);
    return true;
}

#endif

} // namespace
