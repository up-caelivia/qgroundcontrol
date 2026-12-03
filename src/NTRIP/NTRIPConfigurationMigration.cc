/****************************************************************************
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

#include "NTRIPConfigurationMigration.h"

#include "NTRIPConfiguration.h"
#include "NTRIPConfigurationValidation.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaType>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QUuid>

#include <limits>

namespace {

// Legacy keys previously stored in .ini file in plaintext
const QStringList legacyNtripKeys = {
    QStringLiteral("ntripServerConnectEnabled"),
    QStringLiteral("ntripServerHostAddress"),
    QStringLiteral("ntripServerPort"),
    QStringLiteral("ntripUsername"),
    QStringLiteral("ntripPassword"),
    QStringLiteral("ntripMountpoint"),
    QStringLiteral("ntripWhitelist"),
    QStringLiteral("ntripEnableVRS"),
    QStringLiteral("ntripForceNtripV1")
};

bool fail(QString& error, const QString& message)
{
    error = message;
    return false;
}

bool readSavedValues(QSettings& settings, QVariantMap& values, QString& error)
{
#ifdef QGC_HAS_CONFIGURATION_ENCRYPTION
    settings.setFallbacksEnabled(false);
    settings.sync();
#endif
    settings.beginGroup(QStringLiteral("NTRIP"));
    for (const QString& key : legacyNtripKeys) {
        if (settings.contains(key)) {
            values.insert(key, settings.value(key));
        }
    }
    settings.endGroup();

    return settings.status() == QSettings::NoError
        || fail(error, QObject::tr("Cannot read previous NTRIP settings."));
}

QString fingerprintOf(const QVariantMap& values)
{
    QJsonArray fields;
    for (const QString& key : legacyNtripKeys) {
        const auto it = values.constFind(key);
        if (it != values.cend()) {
            // INI scalar values can be returned as strings after a restart.
            fields.append(QJsonArray{key, it.value().toString()});
        }
    }

    const QByteArray bytes = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool readBoolean(const QVariant& value, bool& result)
{
    if (value.userType() == QMetaType::Bool) {
        result = value.toBool();
        return true;
    }

    if (value.userType() != QMetaType::QString) {
        return false;
    }

    const QString text = value.toString().trimmed();

    if (text.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0
        || text == QStringLiteral("1")) {
        result = true;
        return true;
    }

    if (text.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0
        || text == QStringLiteral("0")) {
        result = false;
        return true;
    }

    return false;
}

} // namespace

namespace NTRIPConfigurationMigration {

bool removeLegacy(const QString& fingerprint, QString& error)
{
    error.clear();

    QSettings settings;
    QVariantMap saved;
    if (!readSavedValues(settings, saved, error)) {
        return false;
    }
    if (saved.isEmpty()) {
        return true;
    }
    if (fingerprint.isEmpty() || fingerprintOf(saved) != fingerprint) {
        return fail(error, QObject::tr("Previous NTRIP settings differ from the saved profile and were kept."));
    }

    settings.beginGroup(QStringLiteral("NTRIP"));
    for (auto it = saved.cbegin(); it != saved.cend(); ++it) {
        settings.remove(it.key());
    }
    settings.endGroup();
    settings.sync();

    return settings.status() == QSettings::NoError
        || fail(error, QObject::tr("Cannot remove previous NTRIP settings."));
}

bool readLegacy(
    NTRIPProfileDocument& profileDocument,
    QString& error,
    QString* fingerprint)
{
    error.clear();

    QSettings settings;
    QVariantMap saved;
    if (!readSavedValues(settings, saved, error)) {
        return false;
    }
    if (fingerprint) {
        *fingerprint = saved.isEmpty() ? QString{} : fingerprintOf(saved);
    }
    if (saved.isEmpty()) {
        profileDocument = {};
        return true;
    }

    QFile metadataFile(
        QStringLiteral(":/json/NTRIP.SettingsGroup.json"));

    if (!metadataFile.open(QIODevice::ReadOnly)) {
        return fail(error, QObject::tr("Cannot read previous NTRIP defaults."));
    }

    const QByteArray bytes = metadataFile.readAll();

    if (metadataFile.error() != QFileDevice::NoError) {
        return fail(error, QObject::tr("Cannot read previous NTRIP defaults."));
    }

    QJsonParseError parseError;
    const QJsonDocument metadata =
        QJsonDocument::fromJson(bytes, &parseError);

    if (parseError.error != QJsonParseError::NoError
        || !metadata.isObject()) {
        return fail(error, QObject::tr("Previous NTRIP defaults are invalid."));
    }

    const QJsonValue factsValue =
        metadata.object().value(QStringLiteral("QGC.MetaData.Facts"));

    if (!factsValue.isArray()) {
        return fail(error, QObject::tr("Previous NTRIP defaults are invalid."));
    }

    QVariantMap defaults;

    for (const QJsonValue& value : factsValue.toArray()) {
        const QJsonObject fact = value.toObject();

        if (fact.contains(QStringLiteral("default"))) {
            defaults.insert(
                fact.value(QStringLiteral("name")).toString(),
                fact.value(QStringLiteral("default")).toVariant());
        }
    }

    QVariantMap previous;

    for (const QString& key : legacyNtripKeys) {
        if (!defaults.contains(key)) {
            return fail(error, QObject::tr("A previous NTRIP default is missing."));
        }

        previous.insert(key, saved.value(key, defaults.value(key)));
    }

    NTRIPConfiguration configuration;

    configuration.id =
        QUuid::createUuid().toString(QUuid::WithoutBraces);
    configuration.name = QObject::tr("Imported NTRIP connection");
    configuration.hostAddress =
        previous.value(QStringLiteral("ntripServerHostAddress"))
            .toString().trimmed();
    configuration.username =
        previous.value(QStringLiteral("ntripUsername")).toString();
    configuration.password =
        previous.value(QStringLiteral("ntripPassword")).toString();
    configuration.mountpoint =
        previous.value(QStringLiteral("ntripMountpoint")).toString();

    bool portOk = false;
    const uint port =
        previous.value(QStringLiteral("ntripServerPort"))
            .toString().trimmed().toUInt(&portOk, 10);

    if (!portOk || port > std::numeric_limits<quint16>::max()) {
        return fail(error, QObject::tr("The previous NTRIP port is invalid."));
    }

    configuration.port = static_cast<quint16>(port);

    if (!readBoolean(
            previous.value(QStringLiteral("ntripEnableVRS")),
            configuration.enableVRS)
        || !readBoolean(
            previous.value(QStringLiteral("ntripForceNtripV1")),
            configuration.forceNtripV1)) {
        return fail(error, QObject::tr("A previous NTRIP option is invalid."));
    }

    const QString whitelist =
        previous.value(QStringLiteral("ntripWhitelist")).toString().trimmed();

    if (whitelist.size() > 32768) {
        return fail(error, QObject::tr("The previous RTCM whitelist is too large."));
    }

    if (!whitelist.isEmpty()) {
        const QStringList entries = whitelist.split(',');

        if (entries.size()
            > NTRIPConfigurationValidation::MaxWhitelistEntries) {
            return fail(
                error,
                QObject::tr("The previous RTCM whitelist is too large."));
        }

        for (const QString& entry : entries) {
            bool ok = false;
            const int id = entry.trimmed().toInt(&ok, 10);

            if (!ok) {
                return fail(
                    error,
                    QObject::tr("A previous RTCM message ID is invalid."));
            }

            configuration.whitelist.insert(id);
        }
    }

    NTRIPProfileDocument candidate;
    candidate.profiles.insert(configuration.id, configuration);

    if (!NTRIPConfigurationValidation::validate(candidate.profiles, error)) {
        return false;
    }

    bool connectAtStartup = false;
    if (!readBoolean(previous.value(QStringLiteral("ntripServerConnectEnabled")), connectAtStartup)) {
        return fail(error, QObject::tr("The previous NTRIP startup option is invalid."));
    }
    if (connectAtStartup) {
        candidate.startupProfileId = configuration.id;
    }

    profileDocument = candidate;
    return true;
}

} // namespace NTRIPConfigurationMigration
