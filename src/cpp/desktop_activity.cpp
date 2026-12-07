#include "desktop_activity.h"
#include "app_helper.h"
#include "window_manager.h"

#include <KIdleTime>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QMetaObject>
#include <QPointer>
#include <QRandomGenerator>
#include <QWindow>
#include <algorithm>
#include <unistd.h>

namespace librelinkup {

namespace {

bool is_offscreen_platform() {
    return qEnvironmentVariable("QT_QPA_PLATFORM") == QStringLiteral("offscreen");
}

QPointer<NotificationActionWatcher>& activity_watcher_ref() {
    static QPointer<NotificationActionWatcher> s_watcher;
    return s_watcher;
}

NotificationActionWatcher* ensure_activity_watcher() {
    if (!QCoreApplication::instance()) {
        return nullptr;
    }
    if (!activity_watcher_ref()) {
        activity_watcher_ref() = new NotificationActionWatcher(QCoreApplication::instance());
    }
    return activity_watcher_ref().data();
}

} // namespace

DesktopActivityMonitor& DesktopActivityMonitor::instance() {
    static DesktopActivityMonitor inst;
    return inst;
}

void DesktopActivityMonitor::configure(bool enabled, int idleMinutes) {
    const int clampedMinutes = std::clamp(idleMinutes, 0, 240);
    const bool configChanged = (m_enabled != enabled) || (m_idleMinutes != clampedMinutes);
    m_enabled = enabled;
    m_idleMinutes = clampedMinutes;

    if (is_offscreen_platform() || !QCoreApplication::instance()) {
        if (!m_enabled || m_idleMinutes <= 0) {
            m_userIdle = false;
        }
        evaluateTransitionAndNotify();
        return;
    }

    ensureWatchersInitialized();
    if (configChanged || (m_enabled && m_idleMinutes > 0 && m_idleTimeoutId == 0)) {
        reconfigureIdleTimeout();
    }
    refreshScreenSaverActiveAsync(true);
    evaluateTransitionAndNotify();
}

bool DesktopActivityMonitor::computeRawActive() const {
    if (m_kwinLocked || m_fdoLocked || m_portalInactive || m_sleeping || m_login1Inactive || m_login1Locked) {
        return false;
    }
    if (m_enabled && m_idleMinutes > 0 && m_userIdle) {
        return false;
    }
    return true;
}

bool DesktopActivityMonitor::effectiveActiveState() const {
    if (m_testOverride.has_value()) {
        return *m_testOverride;
    }
    if (is_offscreen_platform() || !QCoreApplication::instance()) {
        return true;
    }
    return computeRawActive();
}

bool DesktopActivityMonitor::isDesktopActive() {
    if (m_testOverride.has_value()) {
        return *m_testOverride;
    }
    if (is_offscreen_platform() || !QCoreApplication::instance()) {
        return true;
    }
    ensureWatchersInitialized();
    refreshScreenSaverActiveAsync(false);
    const bool active = computeRawActive();
    m_lastReportedActive = active;
    return active;
}

void DesktopActivityMonitor::setTestOverride(std::optional<bool> activeOverride) {
    m_testOverride = activeOverride;
    m_lastReportedActive = effectiveActiveState();
}

void DesktopActivityMonitor::ensureWatchersInitialized() {
    if (m_initialized || is_offscreen_platform() || !QCoreApplication::instance()) {
        return;
    }
    NotificationActionWatcher* watcher = ensure_activity_watcher();
    if (!watcher) {
        return;
    }
    m_initialized = true;

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        // 1. KWin ScreenSaver (reachable inside Flatpak via --talk-name=org.kde.KWin and on KDE host)
        bus.connect(
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/ScreenSaver"),
            QStringLiteral("org.freedesktop.ScreenSaver"),
            QStringLiteral("ActiveChanged"),
            watcher,
            SLOT(onKWinScreenSaverActiveChanged(bool))
        );

        // 2. Freedesktop ScreenSaver fallback (host / non-KDE environments)
        bus.connect(
            QStringLiteral("org.freedesktop.ScreenSaver"),
            QStringLiteral("/org/freedesktop/ScreenSaver"),
            QStringLiteral("org.freedesktop.ScreenSaver"),
            QStringLiteral("ActiveChanged"),
            watcher,
            SLOT(onFdoScreenSaverActiveChanged(bool))
        );

        // 3. XDG Desktop Portal Inhibit monitoring (works inside any Flatpak without extra permissions)
        bus.connect(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Inhibit"),
            QStringLiteral("StateChanged"),
            watcher,
            SLOT(onPortalInhibitStateChanged(QDBusObjectPath,QVariantMap))
        );

        const quint32 r1 = QRandomGenerator::global()->generate();
        const quint32 r2 = QRandomGenerator::global()->generate();
        const QString handleToken = QStringLiteral("librelinkup_mon_req_%1").arg(r1);
        m_portalSessionToken = QStringLiteral("librelinkup_mon_sess_%1_%2")
            .arg(static_cast<qint64>(::getpid()))
            .arg(r2);
        QVariantMap options;
        options.insert(QStringLiteral("handle_token"), handleToken);
        options.insert(QStringLiteral("session_handle_token"), m_portalSessionToken);

        QDBusMessage portalMsg = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.portal.Desktop"),
            QStringLiteral("/org/freedesktop/portal/desktop"),
            QStringLiteral("org.freedesktop.portal.Inhibit"),
            QStringLiteral("CreateMonitor")
        );
        portalMsg << QString() << options;
        auto* portalWatcher = new QDBusPendingCallWatcher(bus.asyncCall(portalMsg), watcher);
        QObject::connect(
            portalWatcher,
            &QDBusPendingCallWatcher::finished,
            watcher,
            [](QDBusPendingCallWatcher* w) {
                QDBusPendingReply<QDBusObjectPath> reply = *w;
                if (reply.isError()) {
                    // Portal Inhibit monitor unavailable on this session; KWin/logind/KIdleTime remain active.
                }
                w->deleteLater();
            }
        );

        // 4. PowerDevil suspend / resume transitions
        bus.connect(
            QStringLiteral("org.kde.Solid.PowerManagement"),
            QStringLiteral("/org/kde/Solid/PowerManagement/Actions/SuspendSession"),
            QStringLiteral("org.kde.Solid.PowerManagement.Actions.SuspendSession"),
            QStringLiteral("aboutToSuspend"),
            watcher,
            SLOT(onPowerDevilAboutToSuspend())
        );
        bus.connect(
            QStringLiteral("org.kde.Solid.PowerManagement"),
            QStringLiteral("/org/kde/Solid/PowerManagement/Actions/SuspendSession"),
            QStringLiteral("org.kde.Solid.PowerManagement.Actions.SuspendSession"),
            QStringLiteral("resumingFromSuspend"),
            watcher,
            SLOT(onPowerDevilResumingFromSuspend())
        );
    }

    setupLogin1SessionMonitor();
    refreshScreenSaverActiveAsync(true);
}

void DesktopActivityMonitor::setupLogin1SessionMonitor() {
    NotificationActionWatcher* watcher = ensure_activity_watcher();
    if (!watcher) {
        return;
    }
    QDBusConnection sysBus = QDBusConnection::systemBus();
    if (!sysBus.isConnected()) {
        return;
    }

    sysBus.connect(
        QStringLiteral("org.freedesktop.login1"),
        QStringLiteral("/org/freedesktop/login1"),
        QStringLiteral("org.freedesktop.login1.Manager"),
        QStringLiteral("PrepareForSleep"),
        watcher,
        SLOT(onLogin1PrepareForSleep(bool))
    );

    const QString xdgSessionId = qEnvironmentVariable("XDG_SESSION_ID").trimmed();
    QDBusMessage msg = !xdgSessionId.isEmpty()
        ? QDBusMessage::createMethodCall(
              QStringLiteral("org.freedesktop.login1"),
              QStringLiteral("/org/freedesktop/login1"),
              QStringLiteral("org.freedesktop.login1.Manager"),
              QStringLiteral("GetSession")
          )
        : QDBusMessage::createMethodCall(
              QStringLiteral("org.freedesktop.login1"),
              QStringLiteral("/org/freedesktop/login1"),
              QStringLiteral("org.freedesktop.login1.Manager"),
              QStringLiteral("GetSessionByPID")
          );
    if (!xdgSessionId.isEmpty()) {
        msg << xdgSessionId;
    } else {
        msg << static_cast<quint32>(::getpid());
    }

    auto* sessWatcher = new QDBusPendingCallWatcher(sysBus.asyncCall(msg), watcher);
    QObject::connect(
        sessWatcher,
        &QDBusPendingCallWatcher::finished,
        watcher,
        [this, watcher, triedAutoFallback = (xdgSessionId == QStringLiteral("auto"))](QDBusPendingCallWatcher* w) {
            QDBusPendingReply<QDBusObjectPath> reply = *w;
            w->deleteLater();
            if (!reply.isError()) {
                watchLogin1SessionPath(reply.value().path());
                return;
            }
            if (triedAutoFallback) {
                return;
            }
            QDBusConnection sys = QDBusConnection::systemBus();
            if (!sys.isConnected()) {
                return;
            }
            QDBusMessage autoMsg = QDBusMessage::createMethodCall(
                QStringLiteral("org.freedesktop.login1"),
                QStringLiteral("/org/freedesktop/login1"),
                QStringLiteral("org.freedesktop.login1.Manager"),
                QStringLiteral("GetSession")
            );
            autoMsg << QStringLiteral("auto");
            auto* autoWatcher = new QDBusPendingCallWatcher(sys.asyncCall(autoMsg), watcher);
            QObject::connect(
                autoWatcher,
                &QDBusPendingCallWatcher::finished,
                watcher,
                [this](QDBusPendingCallWatcher* aw) {
                    QDBusPendingReply<QDBusObjectPath> autoReply = *aw;
                    aw->deleteLater();
                    if (!autoReply.isError()) {
                        watchLogin1SessionPath(autoReply.value().path());
                    }
                }
            );
        }
    );
}

void DesktopActivityMonitor::watchLogin1SessionPath(const QString& sessionPath) {
    if (sessionPath.isEmpty() || sessionPath == m_login1SessionPath) {
        return;
    }
    NotificationActionWatcher* watcher = ensure_activity_watcher();
    if (!watcher) {
        return;
    }
    QDBusConnection sysBus = QDBusConnection::systemBus();
    if (!sysBus.isConnected()) {
        return;
    }

    m_login1SessionPath = sessionPath;
    sysBus.connect(
        QStringLiteral("org.freedesktop.login1"),
        sessionPath,
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("PropertiesChanged"),
        watcher,
        SLOT(onLogin1SessionPropertiesChanged(QString,QVariantMap,QStringList))
    );

    QDBusMessage propsMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.login1"),
        sessionPath,
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("GetAll")
    );
    propsMsg << QStringLiteral("org.freedesktop.login1.Session");
    auto* propsWatcher = new QDBusPendingCallWatcher(sysBus.asyncCall(propsMsg), watcher);
    QObject::connect(
        propsWatcher,
        &QDBusPendingCallWatcher::finished,
        watcher,
        [this](QDBusPendingCallWatcher* w) {
            QDBusPendingReply<QVariantMap> reply = *w;
            w->deleteLater();
            if (!reply.isError()) {
                onLogin1SessionPropertiesChanged(
                    QStringLiteral("org.freedesktop.login1.Session"),
                    reply.value()
                );
            }
        }
    );
}

void DesktopActivityMonitor::refreshScreenSaverActiveAsync(bool force) {
    if (is_offscreen_platform() || !QCoreApplication::instance()) {
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!force && (nowMs - m_lastPollMs) < 30000) {
        return;
    }
    m_lastPollMs = nowMs;

    NotificationActionWatcher* watcher = ensure_activity_watcher();
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!watcher || !bus.isConnected()) {
        return;
    }

    QDBusMessage kwinMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"),
        QStringLiteral("/ScreenSaver"),
        QStringLiteral("org.freedesktop.ScreenSaver"),
        QStringLiteral("GetActive")
    );
    auto* kwinWatcher = new QDBusPendingCallWatcher(bus.asyncCall(kwinMsg), watcher);
    QObject::connect(
        kwinWatcher,
        &QDBusPendingCallWatcher::finished,
        watcher,
        [this](QDBusPendingCallWatcher* w) {
            QDBusPendingReply<bool> reply = *w;
            w->deleteLater();
            if (!reply.isError()) {
                onKWinScreenSaverActiveChanged(reply.value());
            }
        }
    );

    QDBusMessage fdoMsg = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.ScreenSaver"),
        QStringLiteral("/org/freedesktop/ScreenSaver"),
        QStringLiteral("org.freedesktop.ScreenSaver"),
        QStringLiteral("GetActive")
    );
    auto* fdoWatcher = new QDBusPendingCallWatcher(bus.asyncCall(fdoMsg), watcher);
    QObject::connect(
        fdoWatcher,
        &QDBusPendingCallWatcher::finished,
        watcher,
        [this](QDBusPendingCallWatcher* w) {
            QDBusPendingReply<bool> reply = *w;
            w->deleteLater();
            if (!reply.isError()) {
                onFdoScreenSaverActiveChanged(reply.value());
            }
        }
    );
}

void DesktopActivityMonitor::reconfigureIdleTimeout() {
    if (is_offscreen_platform() || !QCoreApplication::instance()) {
        return;
    }
    KIdleTime* idle = KIdleTime::instance();
    if (!idle) {
        return;
    }

    if (!m_idleSignalsConnected) {
        m_idleSignalsConnected = true;
        QObject::connect(
            idle,
            qOverload<int, int>(&KIdleTime::timeoutReached),
            QCoreApplication::instance(),
            [this](int id, int /*msec*/) {
                if (m_idleTimeoutId > 0 && id == m_idleTimeoutId && m_enabled && m_idleMinutes > 0) {
                    m_userIdle = true;
                    if (KIdleTime* k = KIdleTime::instance()) {
                        k->catchNextResumeEvent();
                    }
                    evaluateTransitionAndNotify();
                }
            }
        );
        QObject::connect(
            idle,
            &KIdleTime::resumingFromIdle,
            QCoreApplication::instance(),
            [this]() {
                if (m_userIdle) {
                    m_userIdle = false;
                    evaluateTransitionAndNotify();
                }
            }
        );
    }

    if (m_idleTimeoutId > 0) {
        idle->removeIdleTimeout(m_idleTimeoutId);
        m_idleTimeoutId = 0;
        idle->stopCatchingResumeEvent();
    }

    m_userIdle = false;
    if (!m_enabled || m_idleMinutes <= 0) {
        return;
    }

    const int timeoutMs = std::clamp(m_idleMinutes, 1, 240) * 60 * 1000;
    m_idleTimeoutId = idle->addIdleTimeout(timeoutMs);
}

void DesktopActivityMonitor::evaluateTransitionAndNotify() {
    const bool nowActive = effectiveActiveState();
    if (nowActive == m_lastReportedActive) {
        return;
    }
    m_lastReportedActive = nowActive;
    if (is_offscreen_platform()) {
        return;
    }
    if (QWindow* mainWin = find_main_window()) {
        if (QObject* ctrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupAppController"))) {
            QMetaObject::invokeMethod(ctrl, "tick", Qt::QueuedConnection);
        }
    }
}

void DesktopActivityMonitor::onKWinScreenSaverActiveChanged(bool active) {
    const bool wasLocked = m_kwinLocked;
    m_kwinLocked = active;
    if (wasLocked && !active && m_userIdle) {
        // Re-arm clean idle tracking after unlock in case a resume signal happened while locked.
        m_userIdle = false;
        reconfigureIdleTimeout();
    }
    evaluateTransitionAndNotify();
}

void DesktopActivityMonitor::onFdoScreenSaverActiveChanged(bool active) {
    const bool wasLocked = m_fdoLocked;
    m_fdoLocked = active;
    if (wasLocked && !active && m_userIdle) {
        m_userIdle = false;
        reconfigureIdleTimeout();
    }
    evaluateTransitionAndNotify();
}

void DesktopActivityMonitor::onPortalInhibitStateChanged(
    const QDBusObjectPath& sessionHandle,
    const QVariantMap& state
) {
    const QString path = sessionHandle.path();
    if (m_portalSessionPath.isEmpty()) {
        if (m_portalSessionToken.isEmpty()
            || !path.endsWith(QLatin1Char('/') + m_portalSessionToken)) {
            return;
        }
        m_portalSessionPath = path;
    } else if (path != m_portalSessionPath) {
        return;
    }

    const bool ssActive = state.value(QStringLiteral("screensaver-active"), false).toBool();
    const uint sessState = state.value(QStringLiteral("session-state"), 1u).toUInt();
    if (sessState == 2u && !path.isEmpty()) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (bus.isConnected()) {
            QDBusMessage ack = QDBusMessage::createMethodCall(
                QStringLiteral("org.freedesktop.portal.Desktop"),
                QStringLiteral("/org/freedesktop/portal/desktop"),
                QStringLiteral("org.freedesktop.portal.Inhibit"),
                QStringLiteral("QueryEndResponse")
            );
            ack << sessionHandle;
            bus.asyncCall(ack);
        }
    }

    const bool wasInactive = m_portalInactive;
    m_portalInactive = ssActive || (state.contains(QStringLiteral("session-state")) && sessState != 1u);
    if (wasInactive && !m_portalInactive && m_userIdle) {
        m_userIdle = false;
        reconfigureIdleTimeout();
    }
    evaluateTransitionAndNotify();
}

void DesktopActivityMonitor::onLogin1PrepareForSleep(bool goingToSleep) {
    m_sleeping = goingToSleep;
    if (!goingToSleep) {
        m_userIdle = false;
        reconfigureIdleTimeout();
        refreshScreenSaverActiveAsync(true);
    }
    evaluateTransitionAndNotify();
}

void DesktopActivityMonitor::onPowerDevilAboutToSuspend() {
    m_sleeping = true;
    evaluateTransitionAndNotify();
}

void DesktopActivityMonitor::onPowerDevilResumingFromSuspend() {
    m_sleeping = false;
    m_userIdle = false;
    reconfigureIdleTimeout();
    refreshScreenSaverActiveAsync(true);
    evaluateTransitionAndNotify();
}

void DesktopActivityMonitor::onLogin1SessionPropertiesChanged(
    const QString& iface,
    const QVariantMap& changed
) {
    if (iface != QStringLiteral("org.freedesktop.login1.Session")) {
        return;
    }
    if (changed.contains(QStringLiteral("Active"))) {
        m_login1Inactive = !changed.value(QStringLiteral("Active")).toBool();
    }
    if (changed.contains(QStringLiteral("LockedHint"))) {
        const bool locked = changed.value(QStringLiteral("LockedHint")).toBool();
        const bool wasLocked = m_login1Locked;
        m_login1Locked = locked;
        if (wasLocked && !locked && m_userIdle) {
            m_userIdle = false;
            reconfigureIdleTimeout();
        }
    }
    evaluateTransitionAndNotify();
}

void NotificationActionWatcher::onKWinScreenSaverActiveChanged(bool active) {
    DesktopActivityMonitor::instance().onKWinScreenSaverActiveChanged(active);
}

void NotificationActionWatcher::onFdoScreenSaverActiveChanged(bool active) {
    DesktopActivityMonitor::instance().onFdoScreenSaverActiveChanged(active);
}

void NotificationActionWatcher::onPortalInhibitStateChanged(
    const QDBusObjectPath& sessionHandle,
    const QVariantMap& state
) {
    DesktopActivityMonitor::instance().onPortalInhibitStateChanged(sessionHandle, state);
}

void NotificationActionWatcher::onLogin1PrepareForSleep(bool goingToSleep) {
    DesktopActivityMonitor::instance().onLogin1PrepareForSleep(goingToSleep);
}

void NotificationActionWatcher::onPowerDevilAboutToSuspend() {
    DesktopActivityMonitor::instance().onPowerDevilAboutToSuspend();
}

void NotificationActionWatcher::onPowerDevilResumingFromSuspend() {
    DesktopActivityMonitor::instance().onPowerDevilResumingFromSuspend();
}

void NotificationActionWatcher::onLogin1SessionPropertiesChanged(
    const QString& iface,
    const QVariantMap& changed,
    const QStringList& invalidated
) {
    Q_UNUSED(invalidated);
    DesktopActivityMonitor::instance().onLogin1SessionPropertiesChanged(iface, changed);
}

} // namespace librelinkup

void librelinkup_configure_desktop_activity_monitor(bool enabled, std::int32_t idle_minutes) {
    librelinkup::DesktopActivityMonitor::instance().configure(enabled, idle_minutes);
}

bool librelinkup_is_desktop_active() {
    return librelinkup::DesktopActivityMonitor::instance().isDesktopActive();
}
