#include <libsecret/secret.h>
#include <openssl/rand.h>

#include "LinuxKeyStore.h"
#include "gst/gstobject.h"

#include <cstring>
#include <memory>

namespace {

using Result = DataProtector::Result;

constexpr int keySize = 32;
constexpr char keyIdAttribute[] = "qgc-configuration-key-id";
constexpr char itemLabel[] = "QGroundControl configuration wrapping key";

template<typename T>
using ObjectPtr = std::unique_ptr<T, decltype(&g_object_unref)>;

using CollectionPtr = ObjectPtr<SecretCollection>;
using ItemPtr = ObjectPtr<SecretItem>;
using AttributesPtr = std::unique_ptr<GHashTable, decltype(&g_hash_table_unref)>;
using SecretPtr = std::unique_ptr<SecretValue, decltype(&secret_value_unref)>;

// TODO: finish the implementation

} // namespace

DataProtector::Result LinuxKeyStore::keyStatus(const QString& keyId)
{

    return DataProtector::Result::Unsupported;
}

DataProtector::Result LinuxKeyStore::initializeKey(const QString& keyId)
{

    return DataProtector::Result::Unsupported;
}

DataProtector::Result LinuxKeyStore::loadKey(
    const QString& keyId, SensitiveBuffer& key)
{

    return DataProtector::Result::Unsupported;
}