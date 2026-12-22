#include "general/GeneralController.h"

#include "stores/SettingsStore.h"

GeneralController::GeneralController(SettingsStore& settingsStore, bool isDesktopMode, QObject* parent)
    : QObject(parent)
    , m_settingsStore(settingsStore)
    , m_isDesktopMode(isDesktopMode)
{
}

bool GeneralController::startsInMobileMode(const QString& preferredMode, const QString& controlsMobile,
                                           const QString& currentDesktop)
{
    if (preferredMode == QLatin1String("mobile"))
        return true;
    if (preferredMode == QLatin1String("desktop"))
        return false;
    return controlsMobile == QLatin1String("1") || controlsMobile.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0
        || currentDesktop.split(QLatin1Char(':')).contains(QLatin1String("Phosh"), Qt::CaseInsensitive);
}

QString GeneralController::preferredMode() const
{
    return m_settingsStore.preferredMode();
}

void GeneralController::setPreferredMode(const QString& mode)
{
    if (mode == preferredMode())
        return;
    if (!m_settingsStore.setPreferredMode(mode))
        return;
    emit preferredModeChanged();
    emit relaunchRequired();
}

bool GeneralController::isDesktopMode() const
{
    return m_isDesktopMode;
}

bool GeneralController::trayIconEnabled() const
{
    return m_settingsStore.trayIconEnabled();
}

void GeneralController::setTrayIconEnabled(bool enabled)
{
    if (enabled == trayIconEnabled())
        return;
    m_settingsStore.setTrayIconEnabled(enabled);
    emit trayIconEnabledChanged(enabled);
}

bool GeneralController::minimizeToTrayOnClose() const
{
    return m_settingsStore.minimizeToTrayOnClose();
}

void GeneralController::setMinimizeToTrayOnClose(bool enabled)
{
    if (enabled == minimizeToTrayOnClose())
        return;
    m_settingsStore.setMinimizeToTrayOnClose(enabled);
    emit minimizeToTrayOnCloseChanged(enabled);
}
