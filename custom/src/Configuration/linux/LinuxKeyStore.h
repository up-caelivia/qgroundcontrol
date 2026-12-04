#pragma once

#include "DataProtector.h"

namespace LinuxKeyStore {

DataProtector::Result keyStatus(const QString& keyId);
DataProtector::Result initializeKey(const QString& keyId);
DataProtector::Result loadKey(const QString& keyId, SensitiveBuffer& key);

} // namespace LinuxKeyStore