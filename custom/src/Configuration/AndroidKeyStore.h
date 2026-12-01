#pragma once

#include "DataProtector.h"

namespace AndroidKeyStore {

DataProtector::Result keyStatus(const QString& keyId);
DataProtector::Result initializeKey(const QString& keyId);

} // namespace AndroidKeyStore
