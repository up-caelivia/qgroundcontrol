#include "DataProtector.h"
#include <utility>

SensitiveBuffer::SensitiveBuffer() = default;

SensitiveBuffer::SensitiveBuffer(int size)
    : _bytes(size > 0 ? std::make_unique<char[]>(size) : nullptr)
    , _size(size > 0 ? size : 0)
{
}

SensitiveBuffer::~SensitiveBuffer()
{
    _wipe();
}

SensitiveBuffer::SensitiveBuffer(SensitiveBuffer&& other) noexcept
    : _bytes(std::move(other._bytes))
    , _size(std::exchange(other._size, 0))
{
}

SensitiveBuffer& SensitiveBuffer::operator=(SensitiveBuffer &&other) noexcept
{
    if (this != &other) {
        _wipe();
        _bytes = std::move(other._bytes);
        _size = std::exchange(other._size, 0);
    }

    return *this;
}

char* SensitiveBuffer::data()
{
    return _bytes.get();
}

const char* SensitiveBuffer::data() const
{
    return _bytes.get();
}

int SensitiveBuffer::size() const
{
    return _size;
}

void SensitiveBuffer::_wipe()
{
    volatile char* toDelete = _bytes.get();

    for (int i = 0; i < _size; i++) {
        toDelete[i] = 0;
    }
}


DataProtector::DataProtector(QString keyId)
    : _keyId(std::move(keyId))
{
}
