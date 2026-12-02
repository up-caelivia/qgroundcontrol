/****************************************************************************
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/

#pragma once

#include "NTRIPConfiguration.h"

namespace NTRIPConfigurationMigration {

// Remove recognized legacy settings only if they still match the imported source.
// Succeeds if those settings are already absent.
bool removeLegacy(const QString& fingerprint, QString& error);

// Reads legacy settings without changing them.
// Returns an empty profile document when no previous values were saved.
bool readLegacy(
    NTRIPProfileDocument& profileDocument,
    QString& error,
    QString* fingerprint = nullptr);

} // namespace NTRIPConfigurationMigration
