#include "DataProtector.h"

#include <qt_windows.h>
#include <bcrypt.h>
#include <dpapi.h>

#include <QtEndian>

#include <climits>
#include <cstring>
#include <initializer_list>
#include <utility>

namespace {

using Result = DataProtector::Result;

constexpr char magic[] = "QGCDPAPI";
constexpr int magicSize = sizeof(magic) - 1;
constexpr char formatVersion = 1;
constexpr int wrappedSizeOffset = magicSize + 1;
constexpr int payloadSizeOffset = wrappedSizeOffset + sizeof(quint32);
constexpr int headerSize = payloadSizeOffset + sizeof(quint32);

constexpr int keySize = 32;
constexpr int nonceSize = 12;
constexpr int tagSize = 16;
constexpr int maxWrappedKeySize = 64 * 1024;
constexpr int maxPayloadSize = 1024 * 1024;
constexpr int maxBindingFieldSize = 4096;

PUCHAR windowsBytes(const char* bytes)
{
    return reinterpret_cast<PUCHAR>(const_cast<char*>(bytes));
}

DATA_BLOB inputBlob(const char* bytes, int size)
{
    return {static_cast<DWORD>(size), windowsBytes(bytes)};
}

class DpapiOutput
{
public:
    DpapiOutput() = default;

    ~DpapiOutput()
    {
        if (blob.pbData) {
            SecureZeroMemory(blob.pbData, blob.cbData);
            LocalFree(blob.pbData);
        }
    }

    DATA_BLOB blob{};
private:
    Q_DISABLE_COPY(DpapiOutput)
};

class AesGcm
{
public:
    AesGcm() = default;

    ~AesGcm()
    {
        if (_key) {
            BCryptDestroyKey(_key);
        }
        if (_algorithm) {
            BCryptCloseAlgorithmProvider(_algorithm, 0);
        }
    }

    bool initialize(PUCHAR keyBytes)
    {
        if (BCryptOpenAlgorithmProvider(
                &_algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) {
            return false;
        }

        wchar_t mode[] = BCRYPT_CHAIN_MODE_GCM;
        if (BCryptSetProperty(
                _algorithm, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(mode),
                static_cast<ULONG>(sizeof(mode)), 0) != 0) {
            return false;
        }

        ULONG objectSize = 0;
        ULONG resultSize = 0;
        if (BCryptGetProperty(
                _algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
                static_cast<ULONG>(sizeof(objectSize)), &resultSize, 0) != 0
            || resultSize != sizeof(objectSize)
            || objectSize == 0
            || objectSize > static_cast<ULONG>(INT_MAX)) {
            return false;
        }

        _keyObject = SensitiveBuffer(static_cast<int>(objectSize));
        return BCryptGenerateSymmetricKey(
            _algorithm, &_key, windowsBytes(_keyObject.data()), objectSize,
            keyBytes, keySize, 0) == 0;
    }

    bool crypt(
        bool encrypt,
        const char* input,
        char* output,
        int size,
        QByteArray& nonce,
        QByteArray& associatedData,
        QByteArray& tag) const
    {
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = windowsBytes(nonce.data());
        info.cbNonce = static_cast<ULONG>(nonce.size());
        info.pbAuthData = windowsBytes(associatedData.data());
        info.cbAuthData = static_cast<ULONG>(associatedData.size());
        info.pbTag = windowsBytes(tag.data());
        info.cbTag = static_cast<ULONG>(tag.size());

        ULONG bytesWritten = 0;
        const ULONG inputSize = static_cast<ULONG>(size);
        const auto operation = encrypt ? BCryptEncrypt : BCryptDecrypt;
        return operation(
            _key, windowsBytes(input), inputSize, &info,
            nullptr, 0, windowsBytes(output), inputSize, &bytesWritten, 0) == 0
            && bytesWritten == inputSize;
    }

private:
    Q_DISABLE_COPY(AesGcm)

    BCRYPT_ALG_HANDLE _algorithm = nullptr;
    BCRYPT_KEY_HANDLE _key = nullptr;
    SensitiveBuffer _keyObject;
};

QByteArray documentBinding(const QString& keyId, const QByteArray& context)
{
    const QByteArray id = keyId.toUtf8();
    if (id.isEmpty() || id.size() > maxBindingFieldSize
        || context.isEmpty() || context.size() > maxBindingFieldSize) {
        return {};
    }

    QByteArray binding;
    for (const QByteArray* field : {&id, &context}) {
        char length[sizeof(quint32)];
        qToBigEndian<quint32>(static_cast<quint32>(field->size()), length);
        binding.append(length, static_cast<int>(sizeof(length)));
        binding.append(*field);
    }
    return binding;
}

QByteArray makeHeader(quint32 wrappedSize, quint32 payloadSize)
{
    QByteArray header(magic, magicSize);
    header.resize(headerSize);
    header[magicSize] = formatVersion;
    qToBigEndian<quint32>(wrappedSize, header.data() + wrappedSizeOffset);
    qToBigEndian<quint32>(payloadSize, header.data() + payloadSizeOffset);
    return header;
}

} // namespace

DataProtector::Result DataProtector::protect(
    const SensitiveBuffer& plaintext,
    const QByteArray& context,
    QByteArray& ciphertext) const
{
    const QByteArray binding = documentBinding(_keyId, context);
    if (binding.isEmpty() || plaintext.size() == 0 || plaintext.size() > maxPayloadSize) {
        return Result::InvalidData;
    }

    SensitiveBuffer key(keySize);
    QByteArray nonce(nonceSize, '\0');
    if (BCryptGenRandom(nullptr, windowsBytes(key.data()), keySize,
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0
        || BCryptGenRandom(nullptr, windowsBytes(nonce.data()), nonceSize,
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return Result::BackendUnavailable;
    }

    const QByteArray entropy = QByteArrayLiteral("qgc.dataprotector.dpapi.wrap.v1:") + binding;
    DATA_BLOB source = inputBlob(key.data(), key.size());
    DATA_BLOB scope = inputBlob(entropy.constData(), entropy.size());
    DpapiOutput wrapped;

    if (!CryptProtectData(&source, nullptr, &scope, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &wrapped.blob)
        || !wrapped.blob.pbData
        || wrapped.blob.cbData == 0
        || wrapped.blob.cbData > maxWrappedKeySize) {
        return Result::BackendUnavailable;
    }

    AesGcm cipher;
    if (!cipher.initialize(windowsBytes(key.data()))) {
        return Result::BackendUnavailable;
    }
    key = SensitiveBuffer{};

    QByteArray record = makeHeader(wrapped.blob.cbData, static_cast<quint32>(plaintext.size()));
    record.append(reinterpret_cast<const char*>(wrapped.blob.pbData),
                  static_cast<int>(wrapped.blob.cbData));
    QByteArray associatedData = record + binding;
    QByteArray payload(plaintext.size(), '\0');
    QByteArray tag(tagSize, '\0');

    if (!cipher.crypt(true, plaintext.data(), payload.data(), plaintext.size(),
                      nonce, associatedData, tag)) {
        return Result::BackendUnavailable;
    }

    record.append(nonce);
    record.append(payload);
    record.append(tag);

    ciphertext = std::move(record);
    return Result::Success;
}

DataProtector::Result DataProtector::unprotect(
    const QByteArray& ciphertext,
    const QByteArray& context,
    SensitiveBuffer& plaintext) const
{
    const QByteArray binding = documentBinding(_keyId, context);
    if (binding.isEmpty() || ciphertext.size() < headerSize
        || std::memcmp(ciphertext.constData(), magic, magicSize) != 0
        || ciphertext.at(magicSize) != formatVersion) {
        return Result::InvalidData;
    }

    const char* bytes = ciphertext.constData();
    const quint32 wrappedSize = qFromBigEndian<quint32>(bytes + wrappedSizeOffset);
    const quint32 payloadSize = qFromBigEndian<quint32>(bytes + payloadSizeOffset);
    if (wrappedSize == 0 || wrappedSize > maxWrappedKeySize
        || payloadSize == 0 || payloadSize > maxPayloadSize) {
        return Result::InvalidData;
    }

    const int nonceOffset = headerSize + static_cast<int>(wrappedSize);
    const int payloadOffset = nonceOffset + nonceSize;
    if (ciphertext.size() != payloadOffset + static_cast<int>(payloadSize) + tagSize) {
        return Result::InvalidData;
    }

    AesGcm cipher;
    {
        const QByteArray entropy = QByteArrayLiteral("qgc.dataprotector.dpapi.wrap.v1:") + binding;
        DATA_BLOB wrapped = inputBlob(bytes + headerSize, static_cast<int>(wrappedSize));
        DATA_BLOB scope = inputBlob(entropy.constData(), entropy.size());
        DpapiOutput key;

        if (!CryptUnprotectData(&wrapped, nullptr, &scope, nullptr, nullptr,
                                CRYPTPROTECT_UI_FORBIDDEN, &key.blob)) {
            return GetLastError() == ERROR_INVALID_DATA
                ? Result::InvalidData : Result::BackendUnavailable;
        }
        if (!key.blob.pbData || key.blob.cbData != keySize) {
            return Result::InvalidData;
        }
        if (!cipher.initialize(key.blob.pbData)) {
            return Result::BackendUnavailable;
        }
    }

    QByteArray associatedData = ciphertext.left(nonceOffset) + binding;
    QByteArray nonce = ciphertext.mid(nonceOffset, nonceSize);
    QByteArray tag = ciphertext.right(tagSize);
    SensitiveBuffer candidate(static_cast<int>(payloadSize));

    if (!cipher.crypt(false, bytes + payloadOffset, candidate.data(), candidate.size(),
                      nonce, associatedData, tag)) {
        return Result::InvalidData;
    }

    plaintext = std::move(candidate);
    return Result::Success;
}
