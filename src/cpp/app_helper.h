#pragma once

// Umbrella C++ header registered with CxxQtBuilder.
// Holds NotificationActionWatcher (which requires Qt moc processing) and
// includes the modular C++ subsystems in src/cpp/.

#include <QDBusObjectPath>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace librelinkup {

class NotificationActionWatcher : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.russellmilliner.LibreLinkUpDesktop.KWinBridge")
public:
    explicit NotificationActionWatcher(QObject* parent = nullptr) : QObject(parent) {}

public Q_SLOTS:
    void onActionInvoked(uint id, const QString& actionKey);
    void onNotificationClosed(uint id, uint reason);
    void onGlobalShortcutPressed(const QString& componentUnique, const QString& shortcutUnique, qlonglong timestamp);
    void onKWinScreenSaverActiveChanged(bool active);
    void onFdoScreenSaverActiveChanged(bool active);
    void onPortalInhibitStateChanged(const QDBusObjectPath& sessionHandle, const QVariantMap& state);
    void onLogin1PrepareForSleep(bool goingToSleep);
    void onPowerDevilAboutToSuspend();
    void onPowerDevilResumingFromSuspend();
    void onLogin1SessionPropertiesChanged(
        const QString& iface,
        const QVariantMap& changed,
        const QStringList& invalidated
    );
    Q_SCRIPTABLE void invokeGlobalAction(const QString& actionId);
    Q_SCRIPTABLE void onKWinOverlayGeometry(const QString& screenName, int globalX, int globalY, int width, int height);
    Q_SCRIPTABLE void onKWinMainWindowGeometry(const QString& screenName, int globalX, int globalY, int width, int height);
    Q_SCRIPTABLE QString getDesiredOverlaySync();
    Q_SCRIPTABLE QString getDesiredMainSync();
};

} // namespace librelinkup

#include "icon_renderer.h"
#include "window_manager.h"
#include "tray_manager.h"
#include "audio_portal.h"
#include "desktop_activity.h"
#include "ui_tests.h"
