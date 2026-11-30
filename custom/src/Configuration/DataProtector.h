#pragma once

#include <QByteArray>
#include <QString>

#include <memory>
#include <utility>

class SensitiveBuffer
{
public:
    SensitiveBuffer();
    explicit SensitiveBuffer(int size);
    ~SensitiveBuffer();

    SensitiveBuffer(const SensitiveBuffer&) = delete;
    SensitiveBuffer& operator=(const SensitiveBuffer&) = delete;

    SensitiveBuffer(SensitiveBuffer&& other) noexcept;
    SensitiveBuffer& operator=(SensitiveBuffer&& other) noexcept;

    char* data();
    const char* data() const;
    int size() const;

private:
    void _wipe();

    std::unique_ptr<char[]> _bytes; 
    int _size = 0;
};

class DataProtector
{
public:
    enum class Result {
        Success = 0,
        InvalidData = 1,
        KeyMissing = 2,
        BackendUnavailable = 3,
        Unsupported = 4
    };

    explicit DataProtector(QString keyId);

    // Creates a key when the identifier has no key. Safe to retry.
    Result initializeKey() const;
    Result keyStatus() const;

    // Payloads and contexts must be non-empty.
    // The output is assigned only after the operation succeeds.
    Result protect(const SensitiveBuffer& plaintext,
                    const QByteArray& context,
                    QByteArray& ciphertext) const;

    Result unprotect(const QByteArray& ciphertext,
                    const QByteArray& context,
                    SensitiveBuffer& plaintext) const;
    
private:
    const QString _keyId;
};