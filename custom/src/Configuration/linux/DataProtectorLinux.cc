#include "DataProtector.h"
#include "LinuxKeyStore.h"

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <limits>

#include <QtEndian>

#include <cstring>
#include <initializer_list>
#include <memory>
#include <utility>

namespace {

using Result = DataProtector::Result;
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

constexpr char magic[] = "QGCLINUX";
constexpr int magicSize = sizeof(magic) - 1;
constexpr char formatVersion = 1;
constexpr int wrappedSizeOffset = magicSize + 1;
constexpr int payloadSizeOffset = wrappedSizeOffset + sizeof(quint32);
constexpr int headerSize = payloadSizeOffset + sizeof(quint32);

constexpr int keySize = 32;
constexpr int wrappedKeySize = keySize + 8;
constexpr int nonceSize = 12;
constexpr int tagSize = 16;
constexpr int maxPayloadSize = 1024 * 1024;
constexpr int maxBindingFieldSize = 4096;

unsigned char* opensslBytes(char* bytes)
{
    return reinterpret_cast<unsigned char*>(bytes);
}

const unsigned char* opensslBytes(const char* bytes)
{
    return reinterpret_cast<const unsigned char*>(bytes);
}

Result transformDataKey(
    bool wrap, const QString& keyId, const char* input, char* output)
{
    SensitiveBuffer wrappingKey;
    const auto status = LinuxKeyStore::loadKey(keyId, wrappingKey);
    if (status != Result::Success) {
        return status;
    }

    CipherContext ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    if (!ctx) {
        return Result::BackendUnavailable;
    }

    EVP_CIPHER_CTX_set_flags(ctx.get(), EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
    if (EVP_CipherInit_ex(
            ctx.get(), EVP_aes_256_wrap(), nullptr,
            opensslBytes(wrappingKey.data()), nullptr, wrap) != 1) {
        return Result::BackendUnavailable;
    }
    wrappingKey = SensitiveBuffer{};

    const int inputSize = wrap ? keySize : wrappedKeySize;
    const int outputSize = wrap ? wrappedKeySize : keySize;
    SensitiveBuffer candidate(wrappedKeySize + 2 * EVP_MAX_BLOCK_LENGTH);
    int written = 0;
    int tail = 0;

    if (EVP_CipherUpdate(
            ctx.get(), opensslBytes(candidate.data()), &written,
            opensslBytes(input), inputSize) != 1
        || EVP_CipherFinal_ex(
            ctx.get(), opensslBytes(candidate.data() + written), &tail) != 1
        || written + tail != outputSize) {
        return wrap ? Result::BackendUnavailable : Result::InvalidData;
    }

    std::memcpy(output, candidate.data(), outputSize);
    return Result::Success;
}

class AesGcm
{
public:
    explicit AesGcm(bool encrypt)
        : _encrypt(encrypt)
    {
    }

    bool initialize(const char* keyBytes)
    {
        return _ctx
            && EVP_CipherInit_ex(_ctx.get(), EVP_aes_256_gcm(), nullptr,
            opensslBytes(keyBytes), nullptr, _encrypt) == 1;
    }

    Result crypt(
        const char* input,
        char* output,
        int size,
        const QByteArray& nonce,
        const QByteArray& associatedData,
        QByteArray& tag)
    {
        int written = 0;
        if (EVP_CipherInit_ex(
                _ctx.get(), nullptr, nullptr, nullptr,
                opensslBytes(nonce.constData()), -1) != 1
            || EVP_CipherUpdate(
                _ctx.get(), nullptr, &written,
                opensslBytes(associatedData.constData()), associatedData.size()) != 1
            || EVP_CipherUpdate(
                _ctx.get(), opensslBytes(output), &written,
                opensslBytes(input), size) != 1
            || written != size) {
            return Result::BackendUnavailable;
        }

        if (!_encrypt
            && EVP_CIPHER_CTX_ctrl(
                _ctx.get(), EVP_CTRL_GCM_SET_TAG, tagSize, tag.data()) != 1) {
            return Result::BackendUnavailable;
        }

        SensitiveBuffer finalBytes(EVP_MAX_BLOCK_LENGTH);
        int tail = 0;
        if (EVP_CipherFinal_ex(_ctx.get(), opensslBytes(finalBytes.data()), &tail) != 1) {
            return _encrypt ? Result::BackendUnavailable : Result::InvalidData;
        }

        if (tail != 0
            || (_encrypt
                && EVP_CIPHER_CTX_ctrl(
                    _ctx.get(), EVP_CTRL_GCM_GET_TAG, tagSize, tag.data()) != 1)) {
            return Result::BackendUnavailable;
        }

        return Result::Success;
    }

private:
    CipherContext _ctx{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
    const bool _encrypt;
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
    QByteArray nonce(nonceSize, Qt::Uninitialized);
    if (RAND_bytes(opensslBytes(key.data()), keySize) != 1
        || RAND_bytes(opensslBytes(nonce.data()), nonceSize) != 1) {
        return Result::BackendUnavailable;
    }

    QByteArray wrapped(wrappedKeySize, Qt::Uninitialized);
    const auto wrapStatus = transformDataKey(true, _keyId, key.data(), wrapped.data());
    if (wrapStatus != Result::Success) {
        return wrapStatus;
    }

    AesGcm cipher(true);
    if (!cipher.initialize(key.data())) {
        return Result::BackendUnavailable;
    }
    key = SensitiveBuffer{};

    QByteArray record = makeHeader(
        static_cast<quint32>(wrapped.size()), static_cast<quint32>(plaintext.size()));
    record.append(wrapped);

    const QByteArray associatedData = record + binding;
    QByteArray payload(plaintext.size(), Qt::Uninitialized);
    QByteArray tag(tagSize, Qt::Uninitialized);

    const auto status = cipher.crypt(
        plaintext.data(), payload.data(), plaintext.size(), nonce, associatedData, tag);
    if (status != Result::Success) {
        return status;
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
    if (wrappedSize != wrappedKeySize || payloadSize == 0 || payloadSize > maxPayloadSize) {
        return Result::InvalidData;
    }

    const int nonceOffset = headerSize + static_cast<int>(wrappedSize);
    const int payloadOffset = nonceOffset + nonceSize;
    if (ciphertext.size() != payloadOffset + static_cast<int>(payloadSize) + tagSize) {
        return Result::InvalidData;
    }

    AesGcm cipher(false);
    {
        SensitiveBuffer key(keySize);
        const auto status = transformDataKey(false, _keyId, bytes + headerSize, key.data());
        if (status != Result::Success) {
            return status;
        }
        if (!cipher.initialize(key.data())) {
            return Result::BackendUnavailable;
        }
    }

    const QByteArray associatedData = ciphertext.left(nonceOffset) + binding;
    const QByteArray nonce = ciphertext.mid(nonceOffset, nonceSize);
    QByteArray tag = ciphertext.right(tagSize);
    SensitiveBuffer candidate(static_cast<int>(payloadSize));

    const auto status = cipher.crypt(
        bytes + payloadOffset, candidate.data(), candidate.size(), nonce, associatedData, tag);
    if (status != Result::Success) {
        return status;
    }

    plaintext = std::move(candidate);
    return Result::Success;
}
