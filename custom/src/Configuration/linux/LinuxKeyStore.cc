#include <libsecret/secret.h>
#include <openssl/rand.h>

#include "DataProtector.h"
#include "LinuxKeyStore.h"

#include <cstring>
#include <memory>

namespace {

using Result = DataProtector::Result;

constexpr int keySize = 32;
constexpr char keyIdAttribute[] = "qgc-configuration-key-id";
constexpr char itemLabel[] = "QGroundControl configuration wrapping key";

template<typename T>
using ObjectPtr = std::unique_ptr<T, decltype(&g_object_unref)>;

using ServicePtr = ObjectPtr<SecretService>;
using CollectionPtr = ObjectPtr<SecretCollection>;
using ItemPtr = ObjectPtr<SecretItem>;
using AttributesPtr = std::unique_ptr<GHashTable, decltype(&g_hash_table_unref)>;
using SecretPtr = std::unique_ptr<SecretValue, decltype(&secret_value_unref)>;

void freeItems(GList* items)
{
    g_list_free_full(items, g_object_unref);
}

Result defaultCollection(CollectionPtr& collection)
{
    ServicePtr service(secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, nullptr), g_object_unref);
    if (!service) {
        return Result::BackendUnavailable;
    }

    GError* error = nullptr;
    collection.reset(secret_collection_for_alias_sync(
        service.get(), "default", SECRET_COLLECTION_NONE, nullptr, &error));
    if (error) {
        g_error_free(error);
        return Result::BackendUnavailable;
    }
    if (!collection) {
        return Result::DefaultKeyringMissing;
    }

    CollectionPtr session(
        secret_collection_for_alias_sync(
            service.get(), "session", SECRET_COLLECTION_NONE, nullptr, &error),
        g_object_unref);

    if (error) {
        g_error_free(error);
        return Result::BackendUnavailable;
    }
    if (session && std::strcmp(
            g_dbus_proxy_get_object_path(G_DBUS_PROXY(collection.get())),
            g_dbus_proxy_get_object_path(G_DBUS_PROXY(session.get()))) == 0) {
        return Result::BackendUnavailable;
    }

    return secret_collection_get_locked(collection.get()) ? Result::KeyringLocked : Result::Success;
}

AttributesPtr keyAttributes(const QString& keyId)
{
    AttributesPtr attributes(
        g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        g_hash_table_unref);

    const QByteArray id = keyId.toUtf8();
    g_hash_table_insert(
        attributes.get(), g_strdup(keyIdAttribute), g_strdup(id.constData()));
    return attributes;
}

Result findItem(SecretCollection* collection, GHashTable* attributes, ItemPtr& item)
{
    GError* error = nullptr;
    std::unique_ptr<GList, decltype(&freeItems)> matches(
        secret_collection_search_sync(
            collection, nullptr, attributes, SECRET_SEARCH_ALL, nullptr, &error),
        freeItems);

    if (error) {
        g_error_free(error);
        return Result::BackendUnavailable;
    }
    if (!matches) {
        return Result::KeyMissing;
    }
    if (matches->next) {
        return Result::BackendUnavailable;
    }

    auto* match = SECRET_ITEM(matches->data);
    if (secret_item_get_locked(match)) {
        return Result::BackendUnavailable;
    }

    item.reset(SECRET_ITEM(g_object_ref(match)));
    return Result::Success;
}

Result createItem(SecretCollection* collection, GHashTable* attributes)
{
    SensitiveBuffer key(keySize);
    if (RAND_bytes(reinterpret_cast<unsigned char*>(key.data()), keySize) != 1) {
        return Result::BackendUnavailable;
    }

    SecretPtr secret(
        secret_value_new(key.data(), key.size(), "application/octet-stream"),
        secret_value_unref);
    key = SensitiveBuffer{};

    if (!secret) {
        return Result::BackendUnavailable;
    }

    GError* error = nullptr;
    ItemPtr item(
        secret_item_create_sync(
            collection, nullptr, attributes, itemLabel, secret.get(),
            SECRET_ITEM_CREATE_NONE, nullptr, &error),
        g_object_unref);

    const bool locked = g_error_matches(error, SECRET_ERROR, SECRET_ERROR_IS_LOCKED);
    g_clear_error(&error);
    return item ? Result::Success : (locked ? Result::KeyringLocked : Result::BackendUnavailable);
}

} // namespace

DataProtector::Result LinuxKeyStore::keyStatus(const QString& keyId)
{
    if (keyId.isEmpty()) {
        return Result::BackendUnavailable;
    }

    CollectionPtr collection(nullptr, g_object_unref);
    const auto collectionStatus = defaultCollection(collection);
    if (collectionStatus != Result::Success) {
        return collectionStatus;
    }

    const auto attributes = keyAttributes(keyId);
    ItemPtr item(nullptr, g_object_unref);

    return findItem(collection.get(), attributes.get(), item);
}

DataProtector::Result LinuxKeyStore::initializeKey(const QString& keyId)
{
    if (keyId.isEmpty()) {
        return Result::BackendUnavailable;
    }

    CollectionPtr collection(nullptr, g_object_unref);
    const auto collectionStatus = defaultCollection(collection);
    if (collectionStatus != Result::Success) {
        return collectionStatus;
    }

    const auto attributes = keyAttributes(keyId);
    ItemPtr item(nullptr, g_object_unref);
    const auto status = findItem(collection.get(), attributes.get(), item);
    if (status != Result::KeyMissing) {
        return status;
    }

    return createItem(collection.get(), attributes.get());
}

DataProtector::Result LinuxKeyStore::loadKey(
    const QString& keyId, SensitiveBuffer& key)
{
    if (keyId.isEmpty()) {
        return Result::BackendUnavailable;
    }

    CollectionPtr collection(nullptr, g_object_unref);
    const auto collectionStatus = defaultCollection(collection);
    if (collectionStatus != Result::Success) {
        return collectionStatus;
    }

    const auto attributes = keyAttributes(keyId);
    ItemPtr item(nullptr, g_object_unref);
    const auto status = findItem(collection.get(), attributes.get(), item);
    if (status != Result::Success) {
        return status;
    }

    GError* error = nullptr;
    if (!secret_item_load_secret_sync(item.get(), nullptr, &error)) {
        const bool locked = g_error_matches(error, SECRET_ERROR, SECRET_ERROR_IS_LOCKED);
        g_clear_error(&error);
        if (locked && defaultCollection(collection) == Result::KeyringLocked) {
            return Result::KeyringLocked;
        }
        return Result::BackendUnavailable;
    }

    SecretPtr secret(secret_item_get_secret(item.get()), secret_value_unref);
    if (!secret) {
        return Result::BackendUnavailable;
    }

    gsize size = 0;
    const char* bytes = secret_value_get(secret.get(), &size);
    if (!bytes || size != keySize) {
        return Result::BackendUnavailable;
    }

    SensitiveBuffer candidate(keySize);
    std::memcpy(candidate.data(), bytes, keySize);
    key = std::move(candidate);
    return Result::Success;
}
