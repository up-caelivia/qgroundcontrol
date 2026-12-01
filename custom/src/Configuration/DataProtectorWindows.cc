#include "DataProtector.h"

#include <qt_windows.h>
#include <dpapi.h>

#include <climits>
#include <cstring>
#include <utility>

namespace {

class DpapiOutput
{
public:
    ~DpapiOutput()
    {
        if (blob.pbData) {
            SecureZeroMemory(blob.pbData, blob.cbData);
            LocalFree(blob.pbData);
        }
    }

    bool isValid() const
    {
        return blob.pbData && blob.cbData > 0 && blob.cbData <= static_cast<DWORD>(INT_MAX);
    }

    DATA_BLOB blob{};
};

DATA_BLOB inputBlob(const char* data, int size)
{
    return {
        static_cast<DWORD>(size),
        reinterpret_cast<BYTE*>(const_cast<char*>(data))
    };
}

QByteArray optionalEntropy(const QString& keyId, const QByteArray& context)
{
    const QByteArray key = keyId.toUtf8();
    return QByteArrayLiteral("qgc.dataprotector.dpapi.v1:")
        + QByteArray::number(key.size()) + ':' + key + context;
}

} // namespace

DataProtector::Result DataProtector::protect(
    const SensitiveBuffer &plaintext,
    const QByteArray &context,
    QByteArray &ciphertext) const
{
    if (_keyId.isEmpty() || context.isEmpty() || plaintext.size() == 0) {
        return Result::InvalidData;
    }

    const QByteArray entropy = optionalEntropy(_keyId, context);
    DATA_BLOB source = inputBlob(plaintext.data(), plaintext.size());
    DATA_BLOB scope = inputBlob(entropy.constData(), entropy.size());
    DpapiOutput output;

    // defaults to the current user
    if (!CryptProtectData(&source, nullptr, &scope, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &output.blob)
        || !output.isValid()) {
        return Result::BackendUnavailable;
    }

    ciphertext = QByteArray(
        reinterpret_cast<const char*>(output.blob.pbData),
        static_cast<int>(output.blob.cbData));

    return Result::Success;
}

DataProtector::Result DataProtector::unprotect(
    const QByteArray &ciphertext,
    const QByteArray &context,
    SensitiveBuffer &plaintext) const
{
    if (_keyId.isEmpty() || context.isEmpty() || ciphertext.isEmpty()) {
        return Result::InvalidData;
    }

    const QByteArray entropy = optionalEntropy(_keyId, context);
    DATA_BLOB source = inputBlob(ciphertext.constData(), ciphertext.size());
    DATA_BLOB scope = inputBlob(entropy.constData(), entropy.size());
    DpapiOutput output;

    if (!CryptUnprotectData(&source, nullptr, &scope, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &output.blob)) {
        return GetLastError() == ERROR_INVALID_DATA
            ? Result::InvalidData : Result::BackendUnavailable;
    }

    if (!output.isValid()) {
        return Result::InvalidData;
    }

    SensitiveBuffer candidate(static_cast<int>(output.blob.cbData));
    std::memcpy(candidate.data(), output.blob.pbData, output.blob.cbData);
    plaintext = std::move(candidate);

    return Result::Success;
}
