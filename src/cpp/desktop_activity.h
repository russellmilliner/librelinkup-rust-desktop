#pragma once

#include <QDBusObjectPath>
#include <QString>
#include <QVariantMap>
#include <cstdint>
#include <optional>

namespace librelinkup {

class DesktopActivityMonitor {
public:
    static DesktopActivityMonitor& instance();

    void configure(bool enabled, int idleMinutes);
    bool isDesktopActive();
    void setTestOverride(std::optional<bool> activeOverride);

    void onKWinScreenSaverActiveChanged(bool active);
    void onFdoScreenSaverActiveChanged(bool active);
    void onPortalInhibitStateChanged(const QDBusObjectPath& sessionHandle, const QVariantMap& state);
    void onLogin1PrepareForSleep(bool goingToSleep);
    void onPowerDevilAboutToSuspend();
    void onPowerDevilResumingFromSuspend();
    void onLogin1SessionPropertiesChanged(const QString& iface, const QVariantMap& changed);

private:
    DesktopActivityMonitor() = default;
    void ensureWatchersInitialized();
    void setupLogin1SessionMonitor();
    void watchLogin1SessionPath(const QString& sessionPath);
    void refreshScreenSaverActiveAsync(bool force);
    void reconfigureIdleTimeout();
    void evaluateTransitionAndNotify();
    bool computeRawActive() const;
    bool effectiveActiveState() const;

    bool m_initialized = false;
    bool m_idleSignalsConnected = false;
    bool m_enabled = true;
    int m_idleMinutes = 10;
    bool m_kwinLocked = false;
    bool m_fdoLocked = false;
    bool m_portalInactive = false;
    bool m_sleeping = false;
    bool m_login1Inactive = false;
    bool m_login1Locked = false;
    bool m_userIdle = false;
    bool m_lastReportedActive = true;
    int m_idleTimeoutId = 0;
    qint64 m_lastPollMs = 0;
    QString m_portalSessionToken;
    QString m_portalSessionPath;
    QString m_login1SessionPath;
    std::optional<bool> m_testOverride;
};

} // namespace librelinkup

void librelinkup_configure_desktop_activity_monitor(bool enabled, std::int32_t idle_minutes);
bool librelinkup_is_desktop_active();
