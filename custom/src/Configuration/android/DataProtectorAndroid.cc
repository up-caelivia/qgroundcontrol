#include "AndroidKeyStore.h"

#include <limits>
#include <utility>

namespace {

constexpr int nonceSize = 12;
constexpr int tagSize = 16;
constexpr int overhead = nonceSize + tagSize;

} // namespace

DataProtector::Result DataProtector::protect(
    const SensitiveBuffer &plaintext,
    const QByteArray &context,
    QByteArray &ciphertext) const
{
    if (_keyId.isEmpty() || context.isEmpty() || plaintext.size() == 0
        || plaintext.size() > std::numeric_limits<int>::max() - overhead) {
        return Result::InvalidData;
    }
    if (!AndroidKeyStore::supportsKeystoreAes()) {
        return Result::Unsupported;
    }

    QByteArray candidate(plaintext.size() + overhead, '\0');
    const auto result = AndroidKeyStore::crypt(
        _keyId,
        true,
        plaintext.data(),
        plaintext.size(),
        context,
        candidate.data(),
        candidate.size());
    if (result == Result::Success) {
        ciphertext = std::move(candidate);
    }
    return result;
}

DataProtector::Result DataProtector::unprotect(
    const QByteArray &ciphertext,
    const QByteArray &context,
    SensitiveBuffer &plaintext) const
{
    if (_keyId.isEmpty() || context.isEmpty() || ciphertext.size() <= overhead) {
        return Result::InvalidData;
    }
    if (!AndroidKeyStore::supportsKeystoreAes()) {
        return Result::Unsupported;
    }

    SensitiveBuffer candidate(ciphertext.size() - overhead);
    const auto result = AndroidKeyStore::crypt(
        _keyId,
        false,
        ciphertext.constData(),
        ciphertext.size(),
        context,
        candidate.data(),
        candidate.size());
    if (result == Result::Success) {
        plaintext = std::move(candidate);
    }
    return result;
}
