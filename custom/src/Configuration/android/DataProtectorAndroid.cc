#include "AndroidKeyStore.h"

#include <QtAndroidExtras/QAndroidJniEnvironment>
#include <QtAndroidExtras/QAndroidJniObject>

#include <limits>
#include <utility>

namespace {

using Result = DataProtector::Result;

constexpr char bridgeClass[] = "org/mavlink/qgroundcontrol/DataProtector";
constexpr int nonceSize = 12;
constexpr int tagSize = 16;
constexpr int overhead = nonceSize + tagSize;

bool supportsKeystoreAes()
{
    return QAndroidJniObject::getStaticField<jint>(
        "android/os/Build$VERSION", "SDK_INT") >= 23;
}

bool clearException(JNIEnv* env)
{
    if (!env->ExceptionCheck()) {
        return false;
    }

    env->ExceptionClear();
    return true;
}

Result callBridgeMethod(QAndroidJniEnvironment& env, const char* name,
                        const char* signature, const jvalue* arguments)
{
    const jclass javaClass = env.findClass(bridgeClass);
    if (clearException(env) || !javaClass) {
        return Result::BackendUnavailable;
    }

    const jmethodID method = env->GetStaticMethodID(javaClass, name, signature);
    if (clearException(env) || !method) {
        return Result::BackendUnavailable;
    }

    const jint value = env->CallStaticIntMethodA(javaClass, method, arguments);
    if (clearException(env)) {
        return Result::BackendUnavailable;
    }

    const auto result = static_cast<Result>(value);
    switch (result) {
    case Result::Success:
    case Result::InvalidData:
    case Result::KeyMissing:
    case Result::BackendUnavailable:
    case Result::Unsupported:
        return result;
    }

    return Result::BackendUnavailable;
}

// Create a java byte buffer referring the specified address and size
QAndroidJniObject directBuffer(JNIEnv* env, const void* data, int size)
{
    jobject buffer = env->NewDirectByteBuffer(const_cast<void*>(data), size);
    if (clearException(env) || !buffer) {
        return {};
    }

    auto object = QAndroidJniObject::fromLocalRef(buffer);
    if (clearException(env)) {
        return {};
    }
    return object;
}

Result callBridge(const QString& keyId,
                  bool encrypt,
                  const char* input,
                  int inputSize,
                  const QByteArray& context,
                  char* output,
                  int outputSize)
{
    QAndroidJniEnvironment env;
    const auto alias = QAndroidJniObject::fromString(keyId);
    if (clearException(env) || !alias.isValid()) {
        return Result::BackendUnavailable;
    }

    const auto source = directBuffer(env, input, inputSize);
    const auto associatedData = directBuffer(env, context.constData(), context.size());
    const auto destination = directBuffer(env, output, outputSize);

    if (!source.isValid() || !associatedData.isValid() || !destination.isValid()) {
        return Result::BackendUnavailable;
    }

    jvalue arguments[5]{};
    arguments[0].l = alias.object();
    arguments[1].z = encrypt ? JNI_TRUE : JNI_FALSE;
    arguments[2].l = source.object();
    arguments[3].l = associatedData.object();
    arguments[4].l = destination.object();
    return callBridgeMethod(
        env, "crypt",
        "(Ljava/lang/String;ZLjava/nio/ByteBuffer;Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;)I",
        arguments);
}

} // namespace

DataProtector::Result AndroidKeyStore::keyStatus(const QString& keyId)
{
    if (keyId.isEmpty()) {
        return Result::InvalidData;
    }
    if (!supportsKeystoreAes()) {
        return Result::Unsupported;
    }

    QAndroidJniEnvironment env;
    const auto alias = QAndroidJniObject::fromString(keyId);
    if (clearException(env) || !alias.isValid()) {
        return Result::BackendUnavailable;
    }

    jvalue argument{};
    argument.l = alias.object();
    return callBridgeMethod(env, "keyStatus", "(Ljava/lang/String;)I", &argument);
}

DataProtector::Result AndroidKeyStore::initializeKey(const QString& keyId)
{
    if (keyId.isEmpty()) {
        return Result::InvalidData;
    }
    if (!supportsKeystoreAes()) {
        return Result::Unsupported;
    }

    QAndroidJniEnvironment env;
    const auto alias = QAndroidJniObject::fromString(keyId);
    if (clearException(env) || !alias.isValid()) {
        return Result::BackendUnavailable;
    }

    jvalue argument{};
    argument.l = alias.object();
    return callBridgeMethod(env, "initializeKey", "(Ljava/lang/String;)I", &argument);
}

DataProtector::Result DataProtector::protect(
    const SensitiveBuffer &plaintext,
    const QByteArray &context,
    QByteArray &ciphertext) const
{
    if (_keyId.isEmpty() || context.isEmpty() || plaintext.size() == 0
        || plaintext.size() > std::numeric_limits<int>::max() - overhead) {
        return Result::InvalidData;
    }
    if (!supportsKeystoreAes()) {
        return Result::Unsupported;
    }

    QByteArray candidate(plaintext.size() + overhead, '\0');
    const auto result = callBridge(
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
    if (!supportsKeystoreAes()) {
        return Result::Unsupported;
    }

    SensitiveBuffer candidate(ciphertext.size() - overhead);
    const auto result = callBridge(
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
