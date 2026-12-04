#include "DataProtector.h"

DataProtector::Result DataProtector::protect(
    const SensitiveBuffer&,
    const QByteArray&,
    QByteArray&) const
{
    return Result::Unsupported;
}

DataProtector::Result DataProtector::unprotect(
    const QByteArray&,
    const QByteArray&,
    SensitiveBuffer&) const
{
    return Result::Unsupported;
}
