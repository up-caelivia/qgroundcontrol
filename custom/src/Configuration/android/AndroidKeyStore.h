#pragma once

#include "DataProtector.h"

namespace AndroidKeyStore {

bool supportsKeystoreAes();
DataProtector::Result keyStatus(const QString& keyId);
DataProtector::Result initializeKey(const QString& keyId);
DataProtector::Result crypt(const QString& keyId, bool encrypt,
                            const char* input, int inputSize,
                            const QByteArray& context, char* output, int outputSize);

} // namespace AndroidKeyStore
