#pragma once

#include "pgp/AppKeyFolder.h"

#include <KLocalizedString>

// Why gnupgMayTakeKeys() refused. Said where a key was about to be imported.
inline QString keyFolderOpenText()
{
    return i18n("No key was added: the folder %1, where the app keeps mail keys, is reached through a link or a mount, is not the one GnuPG uses, or "
                "other users of this computer may be able to read it and the app could not close it. Make it a normal folder that "
                "belongs to you and that only you can open (chmod 700), with no link or mount in its path and nothing mounted in it. If you gave the app access to your whole home folder (--filesystem=home), take that back. Then try again.",
                appKeyFolderInUse());
}
