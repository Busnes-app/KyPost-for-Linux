#pragma once

#include "pgp/AppKeyFolder.h"

#include <KLocalizedString>

// Why gnupgMayTakeKeys() refused. Said where a key was about to be imported.
inline QString keyFolderOpenText()
{
    return i18n("No key was added: other users of this computer may be able to read the folder %1, where the app keeps "
                "mail keys, and the app could not close it. Make it a normal folder that belongs to you and that only "
                "you can open (chmod 700), then try again.", appKeyFolderInUse());
}
