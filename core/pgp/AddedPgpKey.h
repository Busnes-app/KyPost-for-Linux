#pragma once

#include <QString>
#include <QStringList>

// A private key this app put into GnuPG, by exact primary fingerprint and the
// keygrips of the secret keys it brought. Unpair may offer to remove these.
struct AddedPgpKey
{
    QString fingerprint;
    QStringList keygrips;
    bool keepCertificate = false; // its public certificate was there before: only the private keys go
};
