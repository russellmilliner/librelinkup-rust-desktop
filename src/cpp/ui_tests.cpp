#include "ui_tests.h"
#include "app_helper.h"

#include <QAccessible>
#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFont>
#include <QIcon>
#include <QImage>
#include <QJSEngine>
#include <QJSValue>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QList>
#include <QLoggingCategory>
#include <QMetaMethod>
#include <QMetaObject>
#include <QObject>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRect>
#include <QRectF>
#include <QScreen>
#include <QSize>
#include <QStringList>
#include <QThread>
#include <QUrl>
#include <QVariant>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>

#include "icon_renderer.h"
#include "tray_manager.h"
#include "window_manager.h"

namespace librelinkup_uitest {

bool is_visible_in_hierarchy(QQuickItem* item) {
    for (QQuickItem* cur = item; cur != nullptr; cur = cur->parentItem()) {
        if (!cur->isVisible() || cur->opacity() <= 0.01) {
            return false;
        }
    }
    return true;
}

void inspect_item_tree(
    QQuickItem* item,
    QQuickWindow* win,
    const QString& contextLabel,
    QStringList& violations
) {
    if (!item || !is_visible_in_hierarchy(item)) {
        return;
    }

    const QString objName = item->objectName();
    const QString className = QString::fromLatin1(item->metaObject()->className());
    const QString label = objName.isEmpty() ? className : QStringLiteral("%1(%2)").arg(objName, className);

    // 1. Check horizontal & vertical Layout implicit size overflows and RowLayout sibling overlaps
    if (className.contains(QStringLiteral("QQuickRowLayout")) ||
        className.contains(QStringLiteral("QQuickColumnLayout")) ||
        className.contains(QStringLiteral("QQuickGridLayout"))) {
        if (item->width() > 1.0 && item->implicitWidth() > item->width() + 2.0) {
            violations.append(
                QStringLiteral("[%1] Layout '%2' implicitWidth (%3) overflows allocated width (%4)")
                    .arg(contextLabel, label)
                    .arg(item->implicitWidth(), 0, 'f', 1)
                    .arg(item->width(), 0, 'f', 1)
            );
        }
        if (item->height() > 1.0 && item->implicitHeight() > item->height() + 2.0) {
            violations.append(
                QStringLiteral("[%1] Layout '%2' implicitHeight (%3) overflows allocated height (%4)")
                    .arg(contextLabel, label)
                    .arg(item->implicitHeight(), 0, 'f', 1)
                    .arg(item->height(), 0, 'f', 1)
            );
        }
        if (className.contains(QStringLiteral("QQuickRowLayout"))) {
            QVector<QQuickItem*> rowChildren;
            for (QQuickItem* child : item->childItems()) {
                if (child && child->isVisible() && child->opacity() > 0.01 && child->width() > 0.5 && child->height() > 0.5) {
                    const QString cClass = QString::fromLatin1(child->metaObject()->className());
                    if (!cClass.contains(QStringLiteral("MouseArea")) && !cClass.contains(QStringLiteral("HoverHandler"))) {
                        rowChildren.append(child);
                    }
                }
            }
            std::sort(rowChildren.begin(), rowChildren.end(), [](QQuickItem* a, QQuickItem* b) {
                return a->x() < b->x();
            });
            for (int i = 0; i + 1 < rowChildren.size(); ++i) {
                QQuickItem* leftItem = rowChildren[i];
                QQuickItem* rightItem = rowChildren[i + 1];
                const qreal leftContentW = leftItem->property("contentWidth").toReal();
                const int leftElide = leftItem->property("elide").toInt();
                const qreal effectiveLeftWidth = (leftElide == 0 && leftContentW > leftItem->width())
                    ? leftContentW
                    : leftItem->width();
                const qreal leftRightEdge = leftItem->x() + effectiveLeftWidth;
                if (leftRightEdge > rightItem->x() + 1.5) {
                    const QString leftDesc = leftItem->objectName().isEmpty()
                        ? leftItem->property("text").toString()
                        : leftItem->objectName();
                    const QString rightDesc = rightItem->objectName().isEmpty()
                        ? QString::fromLatin1(rightItem->metaObject()->className())
                        : rightItem->objectName();
                    violations.append(
                        QStringLiteral("[%1] RowLayout '%2' child '%3' (right=%4) overlaps sibling '%5' (x=%6)")
                            .arg(contextLabel, label, leftDesc)
                            .arg(leftRightEdge, 0, 'f', 1)
                            .arg(rightDesc)
                            .arg(rightItem->x(), 0, 'f', 1)
                    );
                }
            }
        }
    }

    // 2. Check named card containers to ensure their inner content column fits inside the card height & width
    static const QStringList cardNames = {
        QStringLiteral("loginCard"),
        QStringLiteral("heroCard"),
        QStringLiteral("detailsCard"),
        QStringLiteral("graphCard"),
        QStringLiteral("ea1cAnalyticsCard"),
        QStringLiteral("medicationsScheduleCard"),
        QStringLiteral("addMedicationCard"),
        QStringLiteral("doseHistoryCard"),
        QStringLiteral("traySettingsCard"),
        QStringLiteral("displaySettingsCard"),
        QStringLiteral("alertsSettingsCard"),
        QStringLiteral("accountSecurityCard"),
        QStringLiteral("logListCard"),
        QStringLiteral("aboutHeaderCard"),
        QStringLiteral("aboutLinksCard"),
        QStringLiteral("overlayPill"),
        QStringLiteral("mainHeaderToolBar"),
        QStringLiteral("mainFooterBar")
    };
    if (cardNames.contains(objName)) {
        const qreal cardW = item->width();
        const qreal cardH = item->height();
        for (QQuickItem* child : item->childItems()) {
            if (!child || !child->isVisible() || child->width() <= 0.0 || child->height() <= 0.0) {
                continue;
            }
            const QString childClass = QString::fromLatin1(child->metaObject()->className());
            if (childClass.contains(QStringLiteral("MouseArea"))) {
                continue;
            }
            const qreal rightEdge = child->x() + child->width();
            const qreal bottomEdge = child->y() + child->height();
            const qreal childImpW = child->implicitWidth();
            const qreal childImpH = child->implicitHeight();

            if (rightEdge > cardW + 2.0 || childImpW > cardW + 2.0) {
                violations.append(
                    QStringLiteral("[%1] Child '%2' (right=%3, impW=%4) overflows card '%5' width (%6)")
                        .arg(contextLabel, child->objectName().isEmpty() ? childClass : child->objectName())
                        .arg(rightEdge, 0, 'f', 1)
                        .arg(childImpW, 0, 'f', 1)
                        .arg(objName)
                        .arg(cardW, 0, 'f', 1)
                );
            }
            if (bottomEdge > cardH + 2.0 || childImpH > cardH + 2.0) {
                violations.append(
                    QStringLiteral("[%1] Child '%2' (bottom=%3, impH=%4) overflows card '%5' height (%6)")
                        .arg(contextLabel, child->objectName().isEmpty() ? childClass : child->objectName())
                        .arg(bottomEdge, 0, 'f', 1)
                        .arg(childImpH, 0, 'f', 1)
                        .arg(objName)
                        .arg(cardH, 0, 'f', 1)
                );
            }
        }
    }

    // 3. Check that visible controls/cards do not overflow the window's horizontal bounds
    if (!objName.isEmpty() && item->width() > 1.0 && win) {
        const QPointF topLeft = item->mapToScene(QPointF(0, 0));
        const qreal rightInWin = topLeft.x() + item->width();
        if (topLeft.x() < -2.0 || rightInWin > win->width() + 2.0) {
            const QString parentInfo = item->parentItem()
                ? QStringLiteral("%1(%2)")
                      .arg(item->parentItem()->objectName(), QString::fromLatin1(item->parentItem()->metaObject()->className()))
                : QStringLiteral("none");
            const QString txtProp = item->property("text").toString();
            violations.append(
                QStringLiteral("[%1] Item '%2' parent='%3' text='%4' [x=%5..%6] overflows window width (%7)")
                    .arg(contextLabel, label, parentInfo, txtProp)
                    .arg(topLeft.x(), 0, 'f', 1)
                    .arg(rightInWin, 0, 'f', 1)
                    .arg(win->width())
            );
        }
    }

    for (QQuickItem* child : item->childItems()) {
        inspect_item_tree(child, win, contextLabel, violations);
    }
}

void flush_window_polish(QQuickWindow* win, int passes = 2) {
    if (!win || !win->isVisible()) {
        return;
    }
    for (int pass = 0; pass < passes; ++pass) {
        bool synced = false;
        const QMetaObject::Connection conn = QObject::connect(
            win,
            &QQuickWindow::beforeSynchronizing,
            win,
            [&synced]() { synced = true; },
            Qt::QueuedConnection
        );
        win->update();
        QElapsedTimer timer;
        timer.start();
        while (!synced && timer.elapsed() < 150) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            if (!synced) {
                QThread::msleep(2);
            }
        }
        QObject::disconnect(conn);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

void inspect_window_tree(
    QQuickWindow* win,
    const QString& contextLabel,
    QStringList& violations
) {
    if (!win) {
        return;
    }
    flush_window_polish(win);
    if (QQuickItem* headerItem = qobject_cast<QQuickItem*>(win->property("header").value<QObject*>())) {
        inspect_item_tree(headerItem, win, contextLabel, violations);
    }
    inspect_item_tree(win->contentItem(), win, contextLabel, violations);
}

void pump_events(int ms = 40) {
    QElapsedTimer elapsed;
    elapsed.start();
    QCoreApplication::processEvents(QEventLoop::AllEvents, ms);
    const int minWaitMs = std::clamp(ms, 20, 40);
    while (elapsed.elapsed() < minWaitMs) {
        QThread::msleep(5);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
}

} // namespace librelinkup_uitest

QString librelinkup_run_ui_overflow_tests() {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QLoggingCategory::setFilterRules(QStringLiteral("union.*=false\nqt.core.qobject.connect=false"));
    if (!std::getenv("QT_QUICK_CONTROLS_STYLE")) {
        qputenv("QT_QUICK_CONTROLS_STYLE", "org.kde.breeze");
    }

    static int argc = 1;
    static char arg0[] = "librelinkup-ui-test";
    static char* argv[] = {arg0, nullptr};

    QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    std::unique_ptr<QApplication> ownedApp;
    if (!app) {
        ownedApp.reset(new QApplication(argc, argv));
        app = ownedApp.get();
    }
    librelinkup::install_wheel_scroll_filter();

    // Surface the actual QML diagnostics: a silent "failed to load" is undebuggable in CI.
    QQmlApplicationEngine engine;
    QStringList qmlErrors;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine,
        [&qmlErrors](const QList<QQmlError>& warnings) {
            for (const QQmlError& e : warnings) {
                qmlErrors.append(e.toString());
                qWarning("librelinkup-uitest: %s", qPrintable(e.toString()));
            }
        });
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/io/github/librelinkup/src/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return QStringLiteral("FAIL: Failed to load Main.qml in QQmlApplicationEngine\n")
            + qmlErrors.join(QLatin1Char('\n'));
    }

    QQuickWindow* mainWin = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (!mainWin) {
        return QStringLiteral("FAIL: Root object is not a QQuickWindow");
    }

    QObject* ctrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupAppController"));
    if (!ctrl) {
        return QStringLiteral("FAIL: Could not find librelinkupAppController (TelemetryController)");
    }
    QObject* settingsCtrl =
        mainWin->findChild<QObject*>(QStringLiteral("librelinkupSettingsController"));
    if (!settingsCtrl) {
        return QStringLiteral("FAIL: Could not find librelinkupSettingsController");
    }
    QObject* medsCtrl =
        mainWin->findChild<QObject*>(QStringLiteral("librelinkupMedicationsController"));
    if (!medsCtrl) {
        return QStringLiteral("FAIL: Could not find librelinkupMedicationsController");
    }
    // The QML UI is pull-based: a 250 ms timer runs `telemetry.tick()` and `sync()` on the
    // other two controllers. The headless harness must drive that explicitly instead of
    // sleeping long enough for the timer to fire.
    auto sync_all = [ctrl, settingsCtrl, medsCtrl]() {
        QMetaObject::invokeMethod(ctrl, "tick", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "sync", Qt::DirectConnection);
        QMetaObject::invokeMethod(medsCtrl, "sync", Qt::DirectConnection);
    };

    QStringList violations;
    const QList<QSize> testSizes = {
        QSize(780, 540),  // Minimum window size
        QSize(980, 680),  // Default window size
        QSize(1280, 800)  // Large desktop size
    };
    const QStringList tabs = {
        QStringLiteral("dashboard"),
        QStringLiteral("medications"),
        QStringLiteral("general"),
        QStringLiteral("alerts"),
        QStringLiteral("account"),
        QStringLiteral("logs"),
        QStringLiteral("about")
    };

    mainWin->show();
    librelinkup_uitest::pump_events(60);

    // State A: Logged out (Login form on dashboard) + all tabs across all sizes
    QMetaObject::invokeMethod(ctrl, "logout", Qt::DirectConnection);
    sync_all();
    librelinkup_uitest::pump_events(40);

    for (const QSize& sz : testSizes) {
        mainWin->resize(sz);
        librelinkup_uitest::pump_events(50);
        for (const QString& tab : tabs) {
            mainWin->setProperty("activeTab", tab);
            librelinkup_uitest::pump_events(40);
            const QString ctx = QStringLiteral("LoggedOut %1x%2 tab=%3")
                .arg(sz.width())
                .arg(sz.height())
                .arg(tab);
            librelinkup_uitest::inspect_window_tree(mainWin, ctx, violations);
        }
    }

    // State B: Logged in (Demo sample data loaded -> Hero Card, Details Card, 12-Hour Graph)
    // across both Dark and Light themes and all sizes/tabs
    QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
    sync_all();
    librelinkup_uitest::pump_events(50);

    for (const QString& theme : {QStringLiteral("dark"), QStringLiteral("light")}) {
        QMetaObject::invokeMethod(
            settingsCtrl,
            "updateThemeMode",
            Qt::DirectConnection,
            Q_ARG(QString, theme)
        );
        sync_all();
        librelinkup_uitest::pump_events(40);

        for (const QSize& sz : testSizes) {
            mainWin->resize(sz);
            librelinkup_uitest::pump_events(50);
            for (const QString& tab : tabs) {
                mainWin->setProperty("activeTab", tab);
                librelinkup_uitest::pump_events(40);
                const QString ctx = QStringLiteral("LoggedIn(%1) %2x%3 tab=%4")
                    .arg(theme)
                    .arg(sz.width())
                    .arg(sz.height())
                    .arg(tab);
                librelinkup_uitest::inspect_window_tree(mainWin, ctx, violations);

                if (tab == QStringLiteral("medications")) {
                    if (QQuickItem* schedCombo = mainWin->findChild<QQuickItem*>(QStringLiteral("medScheduleCombo"))) {
                        schedCombo->setProperty("currentIndex", 2); // Weekly -> shows medWeekdayCombo
                        mainWin->setProperty("editingMedId", QStringLiteral("demo-med-1"));
                        librelinkup_uitest::pump_events(25);
                        librelinkup_uitest::inspect_item_tree(
                            mainWin->contentItem(),
                            mainWin,
                            ctx + QStringLiteral(" weeklySchedule+editing"),
                            violations
                        );
                        mainWin->setProperty("editingMedId", QStringLiteral(""));
                        schedCombo->setProperty("currentIndex", 0);
                    }
                }

                if (tab == QStringLiteral("dashboard")) {
                    if (QQuickItem* canvas = mainWin->findChild<QQuickItem*>(QStringLiteral("glucoseCanvas"))) {
                        const qreal cw = canvas->width();
                        const qreal ch = canvas->height();
                        for (const qreal rx : {qreal(52.0), cw * 0.5, cw - 24.0}) {
                            QMetaObject::invokeMethod(
                                canvas,
                                "updateHoverAt",
                                Qt::DirectConnection,
                                Q_ARG(QVariant, QVariant(rx)),
                                Q_ARG(QVariant, QVariant(ch * 0.5))
                            );
                            librelinkup_uitest::pump_events(25);
                            const int hIdx = canvas->property("hoveredIndex").toInt();
                            const QString hVal = canvas->property("hoveredValueText").toString();
                            const QString hTime = canvas->property("hoveredTimeText").toString();
                            if (hIdx < 0 || hVal.isEmpty() || hTime.isEmpty()) {
                                violations.append(
                                    QStringLiteral("[%1] Graph hover at x=%2 failed to resolve point data (idx=%3, val='%4', time='%5')")
                                        .arg(ctx)
                                        .arg(rx, 0, 'f', 1)
                                        .arg(hIdx)
                                        .arg(hVal, hTime)
                                );
                            }
                            if (QQuickItem* tip = mainWin->findChild<QQuickItem*>(QStringLiteral("graphHoverTooltip"))) {
                                if (!tip->isVisible()) {
                                    violations.append(QStringLiteral("[%1] graphHoverTooltip is not visible when hovering point %2").arg(ctx).arg(hIdx));
                                } else if (tip->x() < 0.0 || tip->y() < 0.0 ||
                                           tip->x() + tip->width() > cw + 2.0 ||
                                           tip->y() + tip->height() > ch + 2.0) {
                                    violations.append(
                                        QStringLiteral("[%1] graphHoverTooltip (%2,%3 %4x%5) overflows glucoseCanvas (%6x%7)")
                                            .arg(ctx)
                                            .arg(tip->x(), 0, 'f', 1)
                                            .arg(tip->y(), 0, 'f', 1)
                                            .arg(tip->width(), 0, 'f', 1)
                                            .arg(tip->height(), 0, 'f', 1)
                                            .arg(cw, 0, 'f', 1)
                                            .arg(ch, 0, 'f', 1)
                                    );
                                }
                            }
                            librelinkup_uitest::inspect_item_tree(
                                mainWin->contentItem(),
                                mainWin,
                                ctx + QStringLiteral(" hoverX=%1").arg(rx, 0, 'f', 0),
                                violations
                            );
                        }
                        QMetaObject::invokeMethod(canvas, "clearHover", Qt::DirectConnection);
                    }
                }
            }
        }
    }

    // State C: Verify openLogViewer() and openAboutDialog() switch inline activeTab
    // and never spawn separate top-level windows
    QMetaObject::invokeMethod(mainWin, "openLogViewer", Qt::DirectConnection);
    librelinkup_uitest::pump_events(30);
    if (mainWin->property("activeTab").toString() != QStringLiteral("logs")) {
        violations.append(QStringLiteral("openLogViewer() did not switch activeTab to 'logs'"));
    }
    if (librelinkup::find_log_viewer_window() != nullptr) {
        violations.append(QStringLiteral("Logs view should be an inline tab, not a separate top-level window"));
    }

    QMetaObject::invokeMethod(mainWin, "openAboutDialog", Qt::DirectConnection);
    librelinkup_uitest::pump_events(30);
    if (mainWin->property("activeTab").toString() != QStringLiteral("about")) {
        violations.append(QStringLiteral("openAboutDialog() did not switch activeTab to 'about'"));
    }
    if (librelinkup::find_about_window() != nullptr) {
        violations.append(QStringLiteral("About view should be an inline tab, not a separate top-level window"));
    }
    mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
    librelinkup_uitest::pump_events(20);

    // Verify interactive desktop reminder notification actions ("med_taken:<id>" and "med_skip:<id>")
    bool takenOk = false;
    QMetaObject::invokeMethod(
        ctrl,
        "handleNotificationAction",
        Qt::DirectConnection,
        Q_RETURN_ARG(bool, takenOk),
        Q_ARG(QString, QStringLiteral("med_taken:demo-med-1"))
    );
    if (!takenOk) {
        violations.append(QStringLiteral("handleNotificationAction('med_taken:demo-med-1') should return true"));
    }
    bool skipOk = false;
    QMetaObject::invokeMethod(
        ctrl,
        "handleNotificationAction",
        Qt::DirectConnection,
        Q_RETURN_ARG(bool, skipOk),
        Q_ARG(QString, QStringLiteral("med_skip:demo-med-2"))
    );
    if (!skipOk) {
        violations.append(QStringLiteral("handleNotificationAction('med_skip:demo-med-2') should return true"));
    }

    // State D: Inspect OverlayWidget (276x88 and minimum 240x80) across dark/color modes,
    // verify screen clamping, placement persistence, and tray icon hiding when only overlay is showing
    QMetaObject::invokeMethod(
        settingsCtrl,
        "updateOverlayVisible",
        Qt::DirectConnection,
        Q_ARG(bool, true)
    );
    librelinkup_uitest::pump_events(50);
    if (QQuickWindow* ovWin = qobject_cast<QQuickWindow*>(librelinkup::find_overlay_window())) {
        for (bool darkOv : {true, false}) {
            QMetaObject::invokeMethod(
                settingsCtrl,
                "updateOverlayDarkTheme",
                Qt::DirectConnection,
                Q_ARG(bool, darkOv)
            );
            QMetaObject::invokeMethod(
                settingsCtrl,
                "updateOverlayOpacityPercent",
                Qt::DirectConnection,
                Q_ARG(int, darkOv ? 65 : 90)
            );
            sync_all();
            for (const QSize& ovSz : {QSize(276, 88), QSize(240, 80)}) {
                ovWin->resize(ovSz);
                librelinkup_uitest::pump_events(40);
                librelinkup_uitest::inspect_item_tree(
                    ovWin->contentItem(),
                    ovWin,
                    QStringLiteral("OverlayWidget(dark=%1) %2x%3").arg(darkOv ? 1 : 0).arg(ovSz.width()).arg(ovSz.height()),
                    violations
                );
            }
        }

        // Verify screen bounds clamping prevents overlay window from overflowing the screen
        librelinkup::restore_overlay_placement(QStringLiteral(""), 99999, 99999, 276, 88);
        librelinkup_uitest::pump_events(30);
        if (QScreen* sc = ovWin->screen()) {
            const QRect avail = sc->availableGeometry().isValid() ? sc->availableGeometry() : sc->geometry();
            if (ovWin->x() + ovWin->width() > avail.right() + 2 ||
                ovWin->y() + ovWin->height() > avail.bottom() + 2 ||
                ovWin->x() < avail.left() - 2 ||
                ovWin->y() < avail.top() - 2) {
                violations.append(
                    QStringLiteral("OverlayWidget (%1,%2 %3x%4) overflowed screen availableGeometry (%5,%6 %7x%8)")
                        .arg(ovWin->x()).arg(ovWin->y()).arg(ovWin->width()).arg(ovWin->height())
                        .arg(avail.x()).arg(avail.y()).arg(avail.width()).arg(avail.height())
                );
            }
        }

        // Verify exact coordinate restoration on screen
        librelinkup::restore_overlay_placement(QStringLiteral(""), 140, 64, 276, 88);
        librelinkup_uitest::pump_events(30);
        if (!ovWin->property("placementReady").toBool()) {
            violations.append(QStringLiteral("OverlayWidget placementReady property must be true after restore_overlay_placement"));
        }
        if (QScreen* sc = ovWin->screen()) {
            const QRect scGeom = sc->geometry();
            if (std::abs((ovWin->x() - scGeom.x()) - 140) > 2 ||
                std::abs((ovWin->y() - scGeom.y()) - 64) > 2) {
                violations.append(
                    QStringLiteral("OverlayWidget failed to restore exact relative position (140,64); got (%1,%2)")
                        .arg(ovWin->x() - scGeom.x())
                        .arg(ovWin->y() - scGeom.y())
                );
            }

            // Verify KWin D-Bus geometry callback persists screen + relative coordinates to
            // SettingsController (QMetaObject::invokeMethod int32 signature) and survives hide -> restore.
            librelinkup::handle_kwin_overlay_geometry(
                sc->name(),
                scGeom.x() + 212,
                scGeom.y() + 118,
                276,
                88
            );
            sync_all();
            if (settingsCtrl->property("overlayX").toInt() != 212 ||
                settingsCtrl->property("overlayY").toInt() != 118 ||
                settingsCtrl->property("overlayScreenName").toString() != sc->name()) {
                violations.append(
                    QStringLiteral("handle_kwin_overlay_geometry failed to persist placement (%1, 212, 118); got (%2, %3, %4)")
                        .arg(sc->name())
                        .arg(settingsCtrl->property("overlayScreenName").toString())
                        .arg(settingsCtrl->property("overlayX").toInt())
                        .arg(settingsCtrl->property("overlayY").toInt())
                );
            }

            // Hide and restore OverlayWidget via SettingsController::updateOverlayVisible(false -> true)
            // and verify it restores to the exact saved position (212, 118) on the saved screen.
            QMetaObject::invokeMethod(
                settingsCtrl,
                "updateOverlayVisible",
                Qt::DirectConnection,
                Q_ARG(bool, false)
            );
            sync_all();
            if (ovWin->isVisible()) {
                violations.append(QStringLiteral("OverlayWidget remained visible after updateOverlayVisible(false)"));
            }
            QMetaObject::invokeMethod(
                settingsCtrl,
                "updateOverlayVisible",
                Qt::DirectConnection,
                Q_ARG(bool, true)
            );
            sync_all();
            if (!ovWin->isVisible()) {
                violations.append(QStringLiteral("OverlayWidget failed to become visible after updateOverlayVisible(true)"));
            }
            if (ovWin->screen() != sc ||
                std::abs((ovWin->x() - scGeom.x()) - 212) > 2 ||
                std::abs((ovWin->y() - scGeom.y()) - 118) > 2) {
                violations.append(
                    QStringLiteral("OverlayWidget hide->restore lost saved screen/position (%1, 212, 118); got (%2, %3, %4)")
                        .arg(sc->name())
                        .arg(ovWin->screen() ? ovWin->screen()->name() : QStringLiteral("<null>"))
                        .arg(ovWin->x() - scGeom.x())
                        .arg(ovWin->y() - scGeom.y())
                );
            }
        }
        if (librelinkup::kwin_dbus_interface_name() != QStringLiteral("io.github.russellmilliner.LibreLinkUpDesktop.KWinBridge")) {
            violations.append(QStringLiteral("Unexpected KWin D-Bus interface name"));
        }

        // Verify overlay window uses Qt::Tool + Qt::BypassWindowManagerHint and has no transientParent
        // so it never creates a KDE Plasma Task Manager entry
        if ((ovWin->flags() & Qt::Tool) != Qt::Tool ||
            (ovWin->flags() & Qt::BypassWindowManagerHint) != Qt::BypassWindowManagerHint) {
            violations.append(QStringLiteral("OverlayWidget must have Qt::Tool and Qt::BypassWindowManagerHint flags so it never shows an icon in the KDE Plasma Task Manager"));
        }
        if (ovWin->transientParent() != nullptr) {
            violations.append(QStringLiteral("OverlayWidget must have null transientParent so it stays independent of MainWindow"));
        }

        // Verify external overlay tooltip window (`librelinkupOverlayTooltipWindow`):
        // hovering each of the 5 overlay buttons must show a child tooltip popup outside `ovWin`
        // that never gets cropped, never blocks the buttons, and uses `ovWin` as transientParent
        // so Wayland creates a non-activating xdg_popup rather than a focus-stealing xdg_toplevel.
        QQuickWindow* ovTooltipWin = ovWin->findChild<QQuickWindow*>(QStringLiteral("librelinkupOverlayTooltipWindow"));
        if (!ovTooltipWin) {
            violations.append(QStringLiteral("Missing librelinkupOverlayTooltipWindow on OverlayWidget"));
        } else {
            if (ovTooltipWin->transientParent() != ovWin) {
                violations.append(QStringLiteral("librelinkupOverlayTooltipWindow must have ovWin as transientParent"));
            }
            const QStringList overlayButtons = {
                QStringLiteral("overlayThemeToggleBtn"),
                QStringLiteral("overlayAllDesktopsBtn"),
                QStringLiteral("overlayRestoreBtn"),
                QStringLiteral("overlayMenuBtn"),
                QStringLiteral("overlayCloseBtn")
            };
            for (const QString& btnName : overlayButtons) {
                QQuickItem* btn = ovWin->findChild<QQuickItem*>(btnName);
                if (!btn) {
                    violations.append(QStringLiteral("Missing overlay button '%1'").arg(btnName));
                    continue;
                }
                const QPointF centerScene = btn->mapToScene(QPointF(btn->width() * 0.5, btn->height() * 0.5));
                const QPointF centerGlobal = ovWin->mapToGlobal(centerScene);
                QHoverEvent hoverMove(QEvent::HoverMove, centerScene, centerGlobal, QPointF(-10.0, -10.0));
                QCoreApplication::sendEvent(ovWin, &hoverMove);
                librelinkup_uitest::pump_events(20);

                if (!ovTooltipWin->isVisible()) {
                    violations.append(
                        QStringLiteral("Overlay tooltip window did not appear when hovering '%1'").arg(btnName)
                    );
                } else {
                    QQuickItem* tipLabel = ovTooltipWin->findChild<QQuickItem*>(QStringLiteral("overlayTooltipText"));
                    if (!tipLabel || tipLabel->property("text").toString().trimmed().isEmpty()) {
                        violations.append(
                            QStringLiteral("Overlay tooltip text is empty when hovering '%1'").arg(btnName)
                        );
                    } else if (ovTooltipWin->width() + 0.5 < tipLabel->implicitWidth() + 16.0 ||
                               ovTooltipWin->height() + 0.5 < tipLabel->implicitHeight() + 8.0) {
                        violations.append(
                            QStringLiteral("Overlay tooltip window (%1x%2) crops label implicit size (%3x%4) on '%5'")
                                .arg(ovTooltipWin->width())
                                .arg(ovTooltipWin->height())
                                .arg(tipLabel->implicitWidth(), 0, 'f', 1)
                                .arg(tipLabel->implicitHeight(), 0, 'f', 1)
                                .arg(btnName)
                        );
                    }
                    if (ovTooltipWin->geometry().intersects(ovWin->geometry())) {
                        violations.append(
                            QStringLiteral("Overlay tooltip window (%1,%2 %3x%4) overlaps OverlayWidget (%5,%6 %7x%8) when hovering '%9'")
                                .arg(ovTooltipWin->x()).arg(ovTooltipWin->y()).arg(ovTooltipWin->width()).arg(ovTooltipWin->height())
                                .arg(ovWin->x()).arg(ovWin->y()).arg(ovWin->width()).arg(ovWin->height())
                                .arg(btnName)
                        );
                    }
                }
            }
            QHoverEvent hoverLeave(QEvent::HoverLeave, QPointF(-50.0, -50.0), QPointF(-50.0, -50.0), QPointF(10.0, 10.0));
            QCoreApplication::sendEvent(ovWin, &hoverLeave);
            librelinkup_uitest::pump_events(20);
        }

        // Verify On All Desktops toggle updates window flags and title
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOnAllDesktops", Qt::DirectConnection, Q_ARG(bool, false));
        sync_all();
        librelinkup_uitest::pump_events(30);
        if (settingsCtrl->property("overlayOnAllDesktops").toBool()) {
            violations.append(QStringLiteral("overlayOnAllDesktops should be false after updateOverlayOnAllDesktops(false)"));
        }
        if ((ovWin->flags() & Qt::BypassWindowManagerHint) != 0) {
            violations.append(QStringLiteral("OverlayWidget should clear Qt::BypassWindowManagerHint when overlayOnAllDesktops is false"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOnAllDesktops", Qt::DirectConnection, Q_ARG(bool, true));
        sync_all();
        librelinkup_uitest::pump_events(30);
        if (!settingsCtrl->property("overlayOnAllDesktops").toBool() ||
            (ovWin->flags() & Qt::BypassWindowManagerHint) != Qt::BypassWindowManagerHint) {
            violations.append(QStringLiteral("OverlayWidget should restore Qt::BypassWindowManagerHint when overlayOnAllDesktops is true"));
        }

        // Verify when ONLY the overlay is showing (main window hidden + overlay visible):
        // - Main window is hidden (no Task Manager icon)
        // - Overlay remains visible on screen (with Qt::Tool, so no Task Manager icon)
        // - System tray icon ALWAYS remains visible
        QMetaObject::invokeMethod(ctrl, "hideMainWindow", Qt::DirectConnection);
        sync_all();
        librelinkup_uitest::pump_events(40);
        if (mainWin->isVisible()) {
            violations.append(QStringLiteral("MainWindow should be hidden (not in Task Manager) when minimized/closed to tray"));
        }
        if (!ovWin->isVisible()) {
            violations.append(QStringLiteral("OverlayWidget should remain visible when MainWindow is hidden"));
        }
        if (!librelinkup::TrayManager::instance().isTrayIconVisible()) {
            violations.append(QStringLiteral("Tray icon must always remain visible when only the overlay is showing"));
        }
        // Verify glucose badge tray icon always renders the blood drop logo in the background
        {
            const QIcon badgeIcon = librelinkup::build_glucose_badge_icon(
                QStringLiteral("118"),
                QStringLiteral("→"),
                QStringLiteral("#22c55e")
            );
            const QImage img = badgeIcon.pixmap(64, 64).toImage();
            const QColor dropTipCol = img.pixelColor(32, 9);
            const QColor cornerBgCol = img.pixelColor(10, 9);
            if (dropTipCol.lightness() <= cornerBgCol.lightness() + 15) {
                violations.append(
                    QStringLiteral("Tray badge icon must render the blood drop logo in the background (dropTip lightness=%1, bg lightness=%2)")
                        .arg(dropTipCol.lightness())
                        .arg(cornerBgCol.lightness())
                );
            }
        }
        if (!settingsCtrl->property("overlayOnlyMode").toBool()) {
            violations.append(QStringLiteral("overlayOnlyMode should be true when main window is hidden while overlay is visible"));
        }
        // Regression guard: ensure overlay-only mode does not re-queue updateOverlayOnlyMode -> tick() -> sync_tray() in an event loop
        const int invokeBefore = librelinkup::TrayManager::instance().overlayOnlyModeInvokeCount();
        for (int i = 0; i < 5; ++i) {
            QMetaObject::invokeMethod(ctrl, "tick", Qt::DirectConnection);
            QCoreApplication::processEvents();
        }
        const int invokeAfter = librelinkup::TrayManager::instance().overlayOnlyModeInvokeCount();
        if (invokeAfter != invokeBefore) {
            violations.append(
                QStringLiteral("Infinite overlayOnlyMode event loop detected: updateOverlayOnlyMode re-invoked %1 times while idle in overlay-only mode")
                    .arg(invokeAfter - invokeBefore)
            );
        }

        // Verify tray icon remains visible when main window is shown again
        QMetaObject::invokeMethod(ctrl, "showMainWindow", Qt::DirectConnection);
        librelinkup_uitest::pump_events(40);
        if (!librelinkup::TrayManager::instance().isTrayIconVisible()) {
            violations.append(QStringLiteral("Tray icon should be visible when main window is shown"));
        }

        // Verify main window placement:
        // 1) When no saved screen position exists (relX=-1, relY=-1), main window centers on primary screen.
        librelinkup::restore_main_window_placement(QStringLiteral(""), -1, -1, 980, 680);
        librelinkup_uitest::pump_events(30);
        if (QScreen* prim = QGuiApplication::primaryScreen()) {
            const QRect avail = prim->availableGeometry().isValid() ? prim->availableGeometry() : prim->geometry();
            const int expectedX = avail.left() + (avail.width() - mainWin->width()) / 2;
            const int expectedY = avail.top() + (avail.height() - mainWin->height()) / 2;
            if (std::abs(mainWin->x() - expectedX) > 2 || std::abs(mainWin->y() - expectedY) > 2) {
                violations.append(
                    QStringLiteral("MainWindow with no saved position should center on primary screen at (%1,%2); got (%3,%4)")
                        .arg(expectedX).arg(expectedY).arg(mainWin->x()).arg(mainWin->y())
                );
            }
        }

        // 2) When a saved screen position exists, main window restores to that position (clamped to screen bounds).
        librelinkup::restore_main_window_placement(QStringLiteral(""), 14, 40, 780, 540);
        librelinkup_uitest::pump_events(30);
        if (QScreen* sc = mainWin->screen()) {
            const QRect scGeom = sc->geometry();
            if (std::abs((mainWin->x() - scGeom.x()) - 14) > 2 ||
                std::abs((mainWin->y() - scGeom.y()) - 40) > 2) {
                violations.append(
                    QStringLiteral("MainWindow failed to restore saved position (14,40); got (%1,%2)")
                        .arg(mainWin->x() - scGeom.x()).arg(mainWin->y() - scGeom.y())
                );
            }
        }

        // 3) Verify rightmost header button (buttonRefreshNow) never overflows mainHeaderToolBar or mainWin
        // when restored from tray across minimum, default, and large window sizes.
        for (const QSize& restoreSz : testSizes) {
            mainWin->resize(restoreSz);
            librelinkup_uitest::pump_events(30);
            QMetaObject::invokeMethod(settingsCtrl, "hideMainWindow", Qt::DirectConnection);
            librelinkup_uitest::pump_events(30);
            QMetaObject::invokeMethod(settingsCtrl, "showMainWindow", Qt::DirectConnection);
            librelinkup_uitest::pump_events(60);

            QQuickItem* btnRefresh = mainWin->findChild<QQuickItem*>(QStringLiteral("buttonRefreshNow"));
            if (!btnRefresh || !btnRefresh->isVisible()) {
                violations.append(
                    QStringLiteral("[RestoreFromTray %1x%2] buttonRefreshNow is missing or not visible")
                        .arg(restoreSz.width()).arg(restoreSz.height())
                );
            } else {
                const QPointF topLeft = btnRefresh->mapToScene(QPointF(0, 0));
                const qreal rightEdge = topLeft.x() + btnRefresh->width();
                if (topLeft.x() < 0.0 || rightEdge > mainWin->width() + 1.0) {
                    violations.append(
                        QStringLiteral("[RestoreFromTray %1x%2] buttonRefreshNow [x=%3..%4] overflows window width (%5)")
                            .arg(restoreSz.width())
                            .arg(restoreSz.height())
                            .arg(topLeft.x(), 0, 'f', 1)
                            .arg(rightEdge, 0, 'f', 1)
                            .arg(mainWin->width())
                    );
                }
            }
            librelinkup_uitest::inspect_window_tree(
                mainWin,
                QStringLiteral("RestoreFromTray %1x%2").arg(restoreSz.width()).arg(restoreSz.height()),
                violations
            );
        }

        ovWin->hide();
    }

    // State E: Verify desktop alert notification snooze actions ("snooze_30", "snooze_60", "snooze_120")
    for (const QString& actKey : {
             QStringLiteral("snooze_30"),
             QStringLiteral("snooze_60"),
             QStringLiteral("snooze_120")}) {
        QMetaObject::invokeMethod(ctrl, "snoozeAlerts", Qt::DirectConnection, Q_ARG(int, 0));
        librelinkup_uitest::pump_events(20);
        if (ctrl->property("alertsSnoozed").toBool()) {
            violations.append(QStringLiteral("alertsSnoozed should be false after snoozeAlerts(0)"));
        }
        bool handled = false;
        QMetaObject::invokeMethod(
            ctrl,
            "handleNotificationAction",
            Qt::DirectConnection,
            Q_RETURN_ARG(bool, handled),
            Q_ARG(QString, actKey)
        );
        librelinkup_uitest::pump_events(20);
        if (!handled) {
            violations.append(
                QStringLiteral("handleNotificationAction('%1') returned false").arg(actKey)
            );
        }
        if (!ctrl->property("alertsSnoozed").toBool() ||
            ctrl->property("snoozeUntilDisplay").toString().isEmpty()) {
            violations.append(
                QStringLiteral("alertsSnoozed/snoozeUntilDisplay not updated after '%1'").arg(actKey)
            );
        }
    }
    QMetaObject::invokeMethod(ctrl, "snoozeAlerts", Qt::DirectConnection, Q_ARG(int, 0));
    librelinkup_uitest::pump_events(20);

    // State F: Verify Wide High-Contrast Scrollbars & Ploopy High-Resolution Wheel Scrolling
    {
        mainWin->resize(780, 540);
        mainWin->show();
        librelinkup_uitest::pump_events(40);

        const QStringList scrollBarNames = {
            QStringLiteral("loginVerticalScrollBar"),
            QStringLiteral("medicationsVerticalScrollBar"),
            QStringLiteral("generalVerticalScrollBar"),
            QStringLiteral("alertsVerticalScrollBar"),
            QStringLiteral("accountVerticalScrollBar"),
            QStringLiteral("logVerticalScrollBar"),
            QStringLiteral("aboutVerticalScrollBar")
        };
        for (const QString& sbName : scrollBarNames) {
            QQuickItem* sb = mainWin->findChild<QQuickItem*>(sbName);
            if (!sb) {
                violations.append(QStringLiteral("Missing HighContrastScrollBar '%1'").arg(sbName));
                continue;
            }
            if (sb->implicitWidth() < 11.5) {
                violations.append(
                    QStringLiteral("HighContrastScrollBar '%1' implicitWidth (%2) should be >= 12px")
                        .arg(sbName).arg(sb->implicitWidth(), 0, 'f', 1)
                );
            }
            if (sb->property("minimumSize").toReal() < 0.13) {
                violations.append(
                    QStringLiteral("HighContrastScrollBar '%1' minimumSize (%2) should be >= 0.14")
                        .arg(sbName).arg(sb->property("minimumSize").toReal(), 0, 'f', 2)
                );
            }
        }

        // Test 1: Ploopy micro-step wheel scrolling & visible scrollbar on medicationsScrollView (780x540)
        mainWin->setProperty("activeTab", QStringLiteral("medications"));
        sync_all();
        librelinkup_uitest::pump_events(40);
        if (QQuickItem* medScroll = mainWin->findChild<QQuickItem*>(QStringLiteral("medicationsScrollView"))) {
            QQuickItem* medFlick = medScroll->inherits("QQuickFlickable")
                ? medScroll
                : qobject_cast<QQuickItem*>(medScroll->property("contentItem").value<QObject*>());
            if (!medFlick) {
                violations.append(QStringLiteral("medicationsScrollView is not a QQuickFlickable"));
            } else {
                if (QQuickItem* medSb = mainWin->findChild<QQuickItem*>(QStringLiteral("medicationsVerticalScrollBar"))) {
                    const qreal sbSize = medSb->property("size").toReal();
                    QQuickItem* sbBg = qobject_cast<QQuickItem*>(medSb->property("background").value<QObject*>());
                    QQuickItem* sbThumb = qobject_cast<QQuickItem*>(medSb->property("contentItem").value<QObject*>());
                    if (!medSb->isVisible() || medSb->width() < 11.5 || medSb->height() < 100.0 || sbSize >= 1.0) {
                        violations.append(
                            QStringLiteral("medicationsVerticalScrollBar must be visible with width>=12, height>=100, size<1.0 (got vis=%1, w=%2, h=%3, size=%4)")
                                .arg(medSb->isVisible() ? 1 : 0)
                                .arg(medSb->width(), 0, 'f', 1)
                                .arg(medSb->height(), 0, 'f', 1)
                                .arg(sbSize, 0, 'f', 3)
                        );
                    }
                    if (!sbBg || !sbBg->isVisible() || !sbThumb || !sbThumb->isVisible()) {
                        violations.append(QStringLiteral("medicationsVerticalScrollBar track and thumb must be visible when content overflows"));
                    }
                }
                medFlick->setProperty("contentY", 0.0);
                librelinkup_uitest::pump_events(20);
                const QPointF centerScene = medScroll->mapToScene(QPointF(medScroll->width() * 0.5, medScroll->height() * 0.5));
                const QPointF globalPt = mainWin->mapToGlobal(centerScene.toPoint());
                // Simulate single Ploopy hi-res micro-step down: angleDelta.y = -12 -> +6.0px contentY
                QWheelEvent microDown(
                    centerScene,
                    globalPt,
                    QPoint(0, 0),
                    QPoint(0, -12),
                    Qt::NoButton,
                    Qt::NoModifier,
                    Qt::NoScrollPhase,
                    false
                );
                QCoreApplication::sendEvent(mainWin, &microDown);
                librelinkup_uitest::pump_events(15);
                const qreal afterDownY = medFlick->property("contentY").toReal();
                if (std::abs(afterDownY - 6.0) > 0.5) {
                    violations.append(
                        QStringLiteral("Ploopy micro-step wheel down on medicationsScrollView expected contentY=6.0, got %1")
                            .arg(afterDownY, 0, 'f', 2)
                    );
                }
            }
        }

        // Test 2: Ploopy micro-step wheel scrolling on logListView (logs tab) + scroll preservation on refresh
        // Generate enough log entries by toggling demo / refresh logs so logListView is scrollable at 780x540
        for (int i = 0; i < 18; ++i) {
            QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
        }
        mainWin->setProperty("activeTab", QStringLiteral("logs"));
        sync_all();
        librelinkup_uitest::pump_events(50);

        if (QQuickItem* logList = mainWin->findChild<QQuickItem*>(QStringLiteral("logListView"))) {
            const qreal contentH = logList->property("contentHeight").toReal();
            const qreal viewH = logList->height();
            if (contentH <= viewH + 10.0) {
                violations.append(
                    QStringLiteral("logListView should be scrollable in test (contentHeight=%1, height=%2)")
                        .arg(contentH, 0, 'f', 1).arg(viewH, 0, 'f', 1)
                );
            } else {
                const qreal initialBottomY = logList->property("contentY").toReal();
                const QPointF centerScene = logList->mapToScene(QPointF(logList->width() * 0.5, logList->height() * 0.5));
                const QPointF globalPt = mainWin->mapToGlobal(centerScene.toPoint());
                // Simulate Ploopy hi-res micro-step up: angleDelta.y = +16 -> -8.0px contentY
                QWheelEvent microUp(
                    centerScene,
                    globalPt,
                    QPoint(0, 0),
                    QPoint(0, 16),
                    Qt::NoButton,
                    Qt::NoModifier,
                    Qt::NoScrollPhase,
                    false
                );
                QCoreApplication::sendEvent(mainWin, &microUp);
                librelinkup_uitest::pump_events(15);
                const qreal afterUpY = logList->property("contentY").toReal();
                if (std::abs((initialBottomY - afterUpY) - 8.0) > 0.5) {
                    violations.append(
                        QStringLiteral("Ploopy micro-step wheel up on logListView expected delta=-8.0, got %1 -> %2")
                            .arg(initialBottomY, 0, 'f', 2).arg(afterUpY, 0, 'f', 2)
                    );
                }

                // Scroll up to top (contentY = 0) and verify background log event does NOT reset scroll to bottom
                logList->setProperty("contentY", 0.0);
                librelinkup_uitest::pump_events(15);
                QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
                QMetaObject::invokeMethod(settingsCtrl, "refreshEventLogs", Qt::DirectConnection);
                sync_all();
                librelinkup_uitest::pump_events(30);
                const qreal afterRefreshY = logList->property("contentY").toReal();
                if (afterRefreshY > 5.0) {
                    violations.append(
                        QStringLiteral("logListView scroll position was yanked from 0.0 to %1 on background log update")
                            .arg(afterRefreshY, 0, 'f', 1)
                    );
                }
            }
        }
        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        librelinkup_uitest::pump_events(25);
    }

    // State G: Accessibility, Screen-Reader Semantics, Keyboard Navigation & Multi-Zoom Layout Verification
    {
        QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "resetZoom", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "updateHighContrastMode", Qt::DirectConnection, Q_ARG(bool, false));
        sync_all();
        mainWin->resize(960, 660);
        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        librelinkup_uitest::pump_events(35);

        // 1. Verify live screen-reader glucose announcement (accessibleSummary) & sensor countdown
        const QString accSummary = ctrl->property("accessibleSummary").toString();
        if (accSummary.isEmpty() || !accSummary.contains(QStringLiteral("112")) || !accSummary.contains(QStringLiteral("In Range"))) {
            violations.append(
                QStringLiteral("Expected accessibleSummary to include demo glucose reading and range status, got '%1'")
                    .arg(accSummary)
            );
        }
        const QString sensorStatus = ctrl->property("sensorStatusDisplay").toString();
        if (!sensorStatus.contains(QStringLiteral("40TUAM8CTE0")) || !sensorStatus.contains(QStringLiteral("remaining"))) {
            violations.append(
                QStringLiteral("Expected demo sensorStatusDisplay to include serial '40TUAM8CTE0' and countdown, got '%1'")
                    .arg(sensorStatus)
            );
        }

        // Verify Home Assistant sync & sensor expiry threshold invokables
        QMetaObject::invokeMethod(settingsCtrl, "updateHaSyncMedications", Qt::DirectConnection, Q_ARG(bool, false));
        QMetaObject::invokeMethod(settingsCtrl, "updateHaSyncSnooze", Qt::DirectConnection, Q_ARG(bool, false));
        QMetaObject::invokeMethod(settingsCtrl, "updateSensorExpiryAlertHours", Qt::DirectConnection, Q_ARG(qint32, 36));
        sync_all();
        if (settingsCtrl->property("haSyncMedications").toBool() ||
            settingsCtrl->property("haSyncSnooze").toBool() ||
            settingsCtrl->property("sensorExpiryAlertHours").toInt() != 36) {
            violations.append(QStringLiteral("Failed to update haSyncMedications / haSyncSnooze / sensorExpiryAlertHours"));
        }

        // Verify KDE System Tray "Only relevant when out of range" (KStatusNotifierItem Passive vs Active)
        // Demo sample data is 112 mg/dL (In Range).
        // When trayOnlyRelevantOutOfRange is false (default), KStatusNotifierItem status is Active (2).
        if (librelinkup::TrayManager::instance().statusNotifierStatus() != 2) {
            violations.append(
                QStringLiteral("Expected default KStatusNotifierItem status to be Active (2), got %1")
                    .arg(librelinkup::TrayManager::instance().statusNotifierStatus())
            );
        }
        // Enable trayOnlyRelevantOutOfRange while glucose is 112 mg/dL (In Range) -> status becomes Passive (1).
        QMetaObject::invokeMethod(settingsCtrl, "updateTrayOnlyRelevantOutOfRange", Qt::DirectConnection, Q_ARG(bool, true));
        sync_all();
        if (!settingsCtrl->property("trayOnlyRelevantOutOfRange").toBool() ||
            librelinkup::TrayManager::instance().statusNotifierStatus() != 1) {
            violations.append(
                QStringLiteral("Expected KStatusNotifierItem status to be Passive (1) when In Range (112 mg/dL) with trayOnlyRelevantOutOfRange=true, got %1")
                    .arg(librelinkup::TrayManager::instance().statusNotifierStatus())
            );
        }
        // Override target high to 100 mg/dL so 112 mg/dL is High (Out of Range) -> status becomes Active (2).
        QMetaObject::invokeMethod(
            settingsCtrl,
            "saveAlertSettings",
            Qt::DirectConnection,
            Q_ARG(bool, false),
            Q_ARG(bool, true),
            Q_ARG(bool, true),
            Q_ARG(bool, false),
            Q_ARG(QString, QString()),
            Q_ARG(bool, true),
            Q_ARG(double, 70.0),
            Q_ARG(double, 100.0)
        );
        QMetaObject::invokeMethod(ctrl, "tick", Qt::DirectConnection);
        sync_all();
        if (librelinkup::TrayManager::instance().statusNotifierStatus() != 2) {
            violations.append(
                QStringLiteral("Expected KStatusNotifierItem status to promote to Active (2) when Out of Range, got %1")
                    .arg(librelinkup::TrayManager::instance().statusNotifierStatus())
            );
        }
        // Restore default threshold & trayOnlyRelevantOutOfRange=false
        QMetaObject::invokeMethod(
            settingsCtrl,
            "saveAlertSettings",
            Qt::DirectConnection,
            Q_ARG(bool, false),
            Q_ARG(bool, true),
            Q_ARG(bool, true),
            Q_ARG(bool, false),
            Q_ARG(QString, QString()),
            Q_ARG(bool, false),
            Q_ARG(double, 70.0),
            Q_ARG(double, 180.0)
        );
        QMetaObject::invokeMethod(settingsCtrl, "updateTrayOnlyRelevantOutOfRange", Qt::DirectConnection, Q_ARG(bool, false));
        sync_all();
        QMetaObject::invokeMethod(settingsCtrl, "updateHaSyncMedications", Qt::DirectConnection, Q_ARG(bool, true));
        QMetaObject::invokeMethod(settingsCtrl, "updateHaSyncSnooze", Qt::DirectConnection, Q_ARG(bool, true));
        QMetaObject::invokeMethod(settingsCtrl, "updateSensorExpiryAlertHours", Qt::DirectConnection, Q_ARG(qint32, 24));

        // Verify inactive-desktop alert suppression toggle + idle timeout clamping + monitor state sync
        if (!settingsCtrl->property("pauseAlertsWhenDesktopInactive").toBool() ||
            settingsCtrl->property("desktopIdleMinutes").toInt() != 10 ||
            !ctrl->property("desktopActive").toBool() ||
            ctrl->property("alertsPausedInactive").toBool()) {
            violations.append(QStringLiteral("Unexpected default desktop inactivity alert state"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updateDesktopIdleMinutes", Qt::DirectConnection, Q_ARG(qint32, 999));
        sync_all();
        if (settingsCtrl->property("desktopIdleMinutes").toInt() != 240) {
            violations.append(QStringLiteral("Expected desktopIdleMinutes=999 to clamp to 240"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updateDesktopIdleMinutes", Qt::DirectConnection, Q_ARG(qint32, -5));
        sync_all();
        if (settingsCtrl->property("desktopIdleMinutes").toInt() != 0) {
            violations.append(QStringLiteral("Expected desktopIdleMinutes=-5 to clamp to 0"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updateDesktopIdleMinutes", Qt::DirectConnection, Q_ARG(qint32, 25));
        librelinkup::DesktopActivityMonitor::instance().setTestOverride(false);
        sync_all();
        if (ctrl->property("desktopActive").toBool() ||
            !ctrl->property("alertsPausedInactive").toBool() ||
            settingsCtrl->property("desktopIdleMinutes").toInt() != 25) {
            violations.append(QStringLiteral("Expected inactive desktop override to pause alerts when enabled"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updatePauseAlertsWhenDesktopInactive", Qt::DirectConnection, Q_ARG(bool, false));
        sync_all();
        if (ctrl->property("desktopActive").toBool() ||
            ctrl->property("alertsPausedInactive").toBool() ||
            settingsCtrl->property("pauseAlertsWhenDesktopInactive").toBool()) {
            violations.append(QStringLiteral("Disabling pauseAlertsWhenDesktopInactive should stop pausing alerts"));
        }
        librelinkup::DesktopActivityMonitor::instance().setTestOverride(std::nullopt);
        QMetaObject::invokeMethod(settingsCtrl, "updatePauseAlertsWhenDesktopInactive", Qt::DirectConnection, Q_ARG(bool, true));
        QMetaObject::invokeMethod(settingsCtrl, "updateDesktopIdleMinutes", Qt::DirectConnection, Q_ARG(qint32, 10));
        sync_all();
        if (!ctrl->property("desktopActive").toBool() || ctrl->property("alertsPausedInactive").toBool()) {
            violations.append(QStringLiteral("Clearing desktop override failed to restore active alert state"));
        }

        QMetaObject::invokeMethod(ctrl, "selectHaPatient", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("sensor.sam_patient_measurement")));
        sync_all();
        if (settingsCtrl->property("haSensorEntityId").toString() != QStringLiteral("sensor.sam_patient_measurement")) {
            violations.append(QStringLiteral("Expected selectHaPatient to set haSensorEntityId='sensor.sam_patient_measurement'"));
        }
        QMetaObject::invokeMethod(ctrl, "selectHaPatient", Qt::DirectConnection, Q_ARG(QString, QString()));
        sync_all();

        if (mainWin->findChild<QQuickItem*>(QStringLiteral("buttonToTray"))) {
            violations.append(QStringLiteral("buttonToTray should be removed from main window header"));
        }

        // 2. Verify QAccessible interface names on key controls & cards
        const QStringList requiredAccessibleObjects = {
            QStringLiteral("heroCard"),
            QStringLiteral("detailsCard"),
            QStringLiteral("sensorStatusValueLabel"),
            QStringLiteral("graphCard"),
            QStringLiteral("glucoseCanvas"),
            QStringLiteral("headerKofiBadge"),
            QStringLiteral("buttonRefreshNow"),
            QStringLiteral("mainFooterBar"),
            QStringLiteral("footerConnectionBadge"),
            QStringLiteral("footerStatusLabel"),
            QStringLiteral("footerHighContrastButton"),
            QStringLiteral("zoomOutButton"),
            QStringLiteral("zoomResetButton"),
            QStringLiteral("zoomInButton"),
            QStringLiteral("trayOnlyRelevantSwitch"),
            QStringLiteral("settingsHaPatientCombo"),
            QStringLiteral("haSyncMedicationsSwitch"),
            QStringLiteral("haSyncSnoozeSwitch"),
            QStringLiteral("sensorExpiryAlertSpin"),
            QStringLiteral("pauseInactiveDesktopSwitch"),
            QStringLiteral("desktopIdleMinutesSpin")
        };
        for (const QString& objName : requiredAccessibleObjects) {
            QQuickItem* item = mainWin->findChild<QQuickItem*>(objName);
            if (!item) {
                violations.append(QStringLiteral("Missing expected accessible QQuickItem '%1'").arg(objName));
                continue;
            }
            QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(item);
            const QString accName = iface ? iface->text(QAccessible::Name).trimmed() : QString();
            if (accName.isEmpty()) {
                violations.append(QStringLiteral("Accessible.name is empty on QQuickItem '%1'").arg(objName));
            }
        }
        if (QQuickWindow* ovWin = mainWin->findChild<QQuickWindow*>(QStringLiteral("librelinkupOverlayWindow"))) {
            const QStringList overlayAccessibleObjects = {
                QStringLiteral("overlayPill"),
                QStringLiteral("overlayThemeToggleBtn"),
                QStringLiteral("overlayAllDesktopsBtn"),
                QStringLiteral("overlayRestoreBtn"),
                QStringLiteral("overlayMenuBtn"),
                QStringLiteral("overlayCloseBtn")
            };
            for (const QString& objName : overlayAccessibleObjects) {
                QQuickItem* item = ovWin->findChild<QQuickItem*>(objName);
                if (!item) {
                    violations.append(QStringLiteral("Missing expected accessible overlay QQuickItem '%1'").arg(objName));
                    continue;
                }
                QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(item);
                const QString accName = iface ? iface->text(QAccessible::Name).trimmed() : QString();
                if (accName.isEmpty()) {
                    violations.append(QStringLiteral("Accessible.name is empty on overlay QQuickItem '%1'").arg(objName));
                }
            }

            // Verify that overlayOpacityPercent scales the entire overlayPill opacity (not just its border)
            if (QQuickItem* pill = ovWin->findChild<QQuickItem*>(QStringLiteral("overlayPill"))) {
                QMetaObject::invokeMethod(
                    settingsCtrl,
                    "updateOverlayOpacityPercent",
                    Qt::DirectConnection,
                    Q_ARG(int, 40)
                );
                sync_all();
                librelinkup_uitest::pump_events(15);
                if (std::abs(pill->opacity() - 0.40) > 0.02) {
                    violations.append(
                        QStringLiteral("Expected overlayPill.opacity=0.40 when overlayOpacityPercent=40, got %1")
                            .arg(pill->opacity(), 0, 'f', 2)
                    );
                }
                QMetaObject::invokeMethod(
                    settingsCtrl,
                    "updateOverlayOpacityPercent",
                    Qt::DirectConnection,
                    Q_ARG(int, 88)
                );
                sync_all();
                librelinkup_uitest::pump_events(15);
                if (std::abs(pill->opacity() - 0.88) > 0.02) {
                    violations.append(
                        QStringLiteral("Expected overlayPill.opacity=0.88 when overlayOpacityPercent=88, got %1")
                            .arg(pill->opacity(), 0, 'f', 2)
                    );
                }
            }
        }
        if (QQuickItem* connLbl = mainWin->findChild<QQuickItem*>(QStringLiteral("footerConnectionLabel"))) {
            const QString connTxt = connLbl->property("text").toString();
            if (!connTxt.contains(QStringLiteral("Connected")) || !connTxt.contains(QStringLiteral("Sample Data"))) {
                violations.append(
                    QStringLiteral("Expected footerConnectionLabel to show 'Connected' and source 'Sample Data', got '%1'")
                        .arg(connTxt)
                );
            }
        }

        // 3. Verify keyboard zoom shortcuts (Ctrl++, Ctrl+-, Ctrl+0, and Ctrl+Wheel)
        QKeyEvent zoomInKey(QEvent::KeyPress, Qt::Key_Plus, Qt::ControlModifier);
        QCoreApplication::sendEvent(mainWin, &zoomInKey);
        sync_all();
        librelinkup_uitest::pump_events(15);
        if (settingsCtrl->property("uiZoomPercent").toInt() != 110) {
            violations.append(
                QStringLiteral("Expected Ctrl++ to set uiZoomPercent=110, got %1")
                    .arg(settingsCtrl->property("uiZoomPercent").toInt())
            );
        }

        const QPointF centerPt(mainWin->width() * 0.5, mainWin->height() * 0.5);
        QWheelEvent ctrlWheelIn(
            centerPt,
            mainWin->mapToGlobal(centerPt.toPoint()),
            QPoint(0, 0),
            QPoint(0, 120),
            Qt::NoButton,
            Qt::ControlModifier,
            Qt::NoScrollPhase,
            false
        );
        QCoreApplication::sendEvent(mainWin, &ctrlWheelIn);
        sync_all();
        librelinkup_uitest::pump_events(15);
        if (settingsCtrl->property("uiZoomPercent").toInt() != 120) {
            violations.append(
                QStringLiteral("Expected Ctrl+Wheel up to set uiZoomPercent=120, got %1")
                    .arg(settingsCtrl->property("uiZoomPercent").toInt())
            );
        }

        QKeyEvent zoomOutKey(QEvent::KeyPress, Qt::Key_Minus, Qt::ControlModifier);
        QCoreApplication::sendEvent(mainWin, &zoomOutKey);
        sync_all();
        librelinkup_uitest::pump_events(15);
        if (settingsCtrl->property("uiZoomPercent").toInt() != 110) {
            violations.append(
                QStringLiteral("Expected Ctrl+- to set uiZoomPercent=110, got %1")
                    .arg(settingsCtrl->property("uiZoomPercent").toInt())
            );
        }

        QKeyEvent zoomResetKey(QEvent::KeyPress, Qt::Key_0, Qt::ControlModifier);
        QCoreApplication::sendEvent(mainWin, &zoomResetKey);
        sync_all();
        librelinkup_uitest::pump_events(15);
        if (settingsCtrl->property("uiZoomPercent").toInt() != 100) {
            violations.append(
                QStringLiteral("Expected Ctrl+0 to reset uiZoomPercent=100, got %1")
                    .arg(settingsCtrl->property("uiZoomPercent").toInt())
            );
        }

        // 4. Verify Alt+1..Alt+7 tab keyboard navigation
        const QList<QPair<Qt::Key, QString>> tabHotkeys = {
            {Qt::Key_2, QStringLiteral("medications")},
            {Qt::Key_3, QStringLiteral("general")},
            {Qt::Key_4, QStringLiteral("alerts")},
            {Qt::Key_5, QStringLiteral("account")},
            {Qt::Key_6, QStringLiteral("logs")},
            {Qt::Key_7, QStringLiteral("about")},
            {Qt::Key_1, QStringLiteral("dashboard")}
        };
        for (const auto& pair : tabHotkeys) {
            QKeyEvent tabKey(QEvent::KeyPress, pair.first, Qt::AltModifier);
            QCoreApplication::sendEvent(mainWin, &tabKey);
            librelinkup_uitest::pump_events(15);
            const QString currentTab = mainWin->property("activeTab").toString();
            if (currentTab != pair.second) {
                violations.append(
                    QStringLiteral("Expected Alt+%1 to switch activeTab to '%2', got '%3'")
                        .arg(int(pair.first - Qt::Key_0))
                        .arg(pair.second, currentTab)
                );
            }
        }

        // 5. Verify keyboard point inspection on glucoseCanvas (selectPointByIndex / Home / Right / Left / End / Escape)
        if (QQuickItem* canvas = mainWin->findChild<QQuickItem*>(QStringLiteral("glucoseCanvas"))) {
            QMetaObject::invokeMethod(canvas, "selectPointByIndex", Qt::DirectConnection, Q_ARG(QVariant, QVariant(0)));
            librelinkup_uitest::pump_events(15);
            if (canvas->property("hoveredIndex").toInt() != 0 || canvas->property("hoveredValueText").toString().isEmpty()) {
                violations.append(QStringLiteral("glucoseCanvas selectPointByIndex(0) did not populate hoveredIndex/hoveredValueText"));
            }
            QMetaObject::invokeMethod(canvas, "selectPointByIndex", Qt::DirectConnection, Q_ARG(QVariant, QVariant(5)));
            librelinkup_uitest::pump_events(15);
            if (canvas->property("hoveredIndex").toInt() != 5) {
                violations.append(
                    QStringLiteral("Expected glucoseCanvas hoveredIndex=5 after selectPointByIndex(5), got %1")
                        .arg(canvas->property("hoveredIndex").toInt())
                );
            }
            QMetaObject::invokeMethod(canvas, "clearHover", Qt::DirectConnection);
            librelinkup_uitest::pump_events(15);
            if (canvas->property("hoveredIndex").toInt() != -1) {
                violations.append(QStringLiteral("Expected glucoseCanvas clearHover() to reset hoveredIndex=-1"));
            }
        }

        // 6. Verify that UI zoom (100% -> 130%) scales typography across Dashboard, Settings, and Status Bar
        //    and produces zero card/window/sibling layout overflows across zoom scales (80%, 100%, 130%)
        QMetaObject::invokeMethod(settingsCtrl, "updateUiZoomPercent", Qt::DirectConnection, Q_ARG(qint32, 100));
        sync_all();
        librelinkup_uitest::pump_events(25);

        auto read_item_font_pt = [mainWin](const QString& objName) -> double {
            if (QQuickItem* it = mainWin->findChild<QQuickItem*>(objName)) {
                const QFont f = it->property("font").value<QFont>();
                return f.pointSizeF();
            }
            return -1.0;
        };

        const double heroPt100 = read_item_font_pt(QStringLiteral("heroGlucoseValueLabel"));
        const double sensorPt100 = read_item_font_pt(QStringLiteral("sensorStatusValueLabel"));
        const double opacityLabelPt100 = read_item_font_pt(QStringLiteral("overlayOpacityLabel"));
        const double footerPt100 = read_item_font_pt(QStringLiteral("footerStatusLabel"));

        QMetaObject::invokeMethod(settingsCtrl, "updateUiZoomPercent", Qt::DirectConnection, Q_ARG(qint32, 130));
        sync_all();
        librelinkup_uitest::pump_events(25);

        const double heroPt130 = read_item_font_pt(QStringLiteral("heroGlucoseValueLabel"));
        const double sensorPt130 = read_item_font_pt(QStringLiteral("sensorStatusValueLabel"));
        const double opacityLabelPt130 = read_item_font_pt(QStringLiteral("overlayOpacityLabel"));
        const double footerPt130 = read_item_font_pt(QStringLiteral("footerStatusLabel"));

        if (heroPt100 <= 0.0 || heroPt130 < heroPt100 * 1.22) {
            violations.append(
                QStringLiteral("Expected heroGlucoseValueLabel font.pointSize to scale with 130% zoom (%1 -> %2)")
                    .arg(heroPt100, 0, 'f', 2)
                    .arg(heroPt130, 0, 'f', 2)
            );
        }
        if (sensorPt100 <= 0.0 || sensorPt130 < sensorPt100 * 1.22) {
            violations.append(
                QStringLiteral("Expected sensorStatusValueLabel font.pointSize to scale with 130% zoom (%1 -> %2)")
                    .arg(sensorPt100, 0, 'f', 2)
                    .arg(sensorPt130, 0, 'f', 2)
            );
        }
        if (opacityLabelPt100 <= 0.0 || opacityLabelPt130 < opacityLabelPt100 * 1.22) {
            violations.append(
                QStringLiteral("Expected overlayOpacityLabel font.pointSize to scale with 130% zoom (%1 -> %2)")
                    .arg(opacityLabelPt100, 0, 'f', 2)
                    .arg(opacityLabelPt130, 0, 'f', 2)
            );
        }
        if (footerPt100 <= 0.0 || footerPt130 < footerPt100 * 1.22) {
            violations.append(
                QStringLiteral("Expected footerStatusLabel font.pointSize to scale with 130% zoom (%1 -> %2)")
                    .arg(footerPt100, 0, 'f', 2)
                    .arg(footerPt130, 0, 'f', 2)
            );
        }

        const QVector<int> zoomLevels = {80, 100, 130};
        for (const QString& theme : {QStringLiteral("dark"), QStringLiteral("light")}) {
            QMetaObject::invokeMethod(settingsCtrl, "updateThemeMode", Qt::DirectConnection, Q_ARG(QString, theme));
            QMetaObject::invokeMethod(settingsCtrl, "updateHighContrastMode", Qt::DirectConnection, Q_ARG(bool, true));
            for (int zoomPct : zoomLevels) {
                QMetaObject::invokeMethod(settingsCtrl, "updateUiZoomPercent", Qt::DirectConnection, Q_ARG(qint32, zoomPct));
                sync_all();
                mainWin->resize(980, 720);
                for (const QString& tab : tabs) {
                    mainWin->setProperty("activeTab", tab);
                    librelinkup_uitest::pump_events(25);
                    librelinkup_uitest::inspect_window_tree(
                        mainWin,
                        QStringLiteral("A11y/Theme=%1/HC=true/Zoom=%2%/Tab=%3").arg(theme).arg(zoomPct).arg(tab),
                        violations
                    );
                }
            }
        }

        // Restore default zoom (100%) and High Contrast Mode (false)
        QMetaObject::invokeMethod(settingsCtrl, "resetZoom", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "updateHighContrastMode", Qt::DirectConnection, Q_ARG(bool, false));
        QMetaObject::invokeMethod(settingsCtrl, "updateThemeMode", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("dark")));
        sync_all();
        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        librelinkup_uitest::pump_events(25);
    }

    // State H: Verify KDE Notification Event IDs, .notifyrc Popup Filter & Global Shortcut Dispatch
    {
        struct EventMappingCase {
            QString title;
            bool critical;
            bool withSnooze;
            QString medKey;
            QString expectedEventId;
        };
        const QList<EventMappingCase> cases = {
            {QStringLiteral("Urgent Low Glucose: 52 mg/dL"), true, true, QString(), QStringLiteral("urgentLowGlucose")},
            {QStringLiteral("Low Glucose Alert: 64 mg/dL"), true, true, QString(), QStringLiteral("lowGlucose")},
            {QStringLiteral("High Glucose Alert: 215 mg/dL"), false, true, QString(), QStringLiteral("highGlucose")},
            {QStringLiteral("Stale Glucose Alert"), false, true, QString(), QStringLiteral("staleReading")},
            {QStringLiteral("Medication Reminder: Metformin ER"), false, false, QStringLiteral("med-1"), QStringLiteral("medicationDue")},
            {QStringLiteral("CGM Sensor Expiring Soon"), false, true, QString(), QStringLiteral("sensorExpiring")},
            {QStringLiteral("Blood Sugar: 112 mg/dL →"), false, false, QString(), QStringLiteral("glucoseStatusSummary")},
            {QStringLiteral("LibreLinkUp Update Available"), false, false, QString(), QStringLiteral("updateAvailable")},
            {QStringLiteral("LibreLinkUp Alert Test"), false, true, QString(), QStringLiteral("alertTest")},
        };
        for (const auto& c : cases) {
            const QString got = librelinkup::TrayManager::resolveNotificationEventId(
                c.title, c.critical, c.withSnooze, c.medKey
            );
            if (got != c.expectedEventId) {
                violations.append(
                    QStringLiteral("resolveNotificationEventId('%1') expected '%2', got '%3'")
                        .arg(c.title, c.expectedEventId, got)
                );
            }
        }

        // Verify .notifyrc Popup toggle reading via explicit configDirOverride
        {
            const QString tmpCfgDir = qEnvironmentVariable("LIBRELINKUP_CONFIG_DIR").trimmed();
            if (!tmpCfgDir.isEmpty()) {
                const QString overridePath = QDir(tmpCfgDir).filePath(
                    QStringLiteral("io.github.russellmilliner.LibreLinkUpDesktop.notifyrc")
                );
                QFile f(overridePath);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                    f.write(
                        "[Event/glucoseStatusSummary]\n"
                        "Action=\n\n"
                        "[Event/highGlucose]\n"
                        "Action=Popup|Sound\n\n"
                        "[Event/medicationDue]\n"
                        "Action=Sound\n"
                    );
                    f.close();
                    if (librelinkup::TrayManager::instance().isKdeNotificationEventPopupEnabled(
                            QStringLiteral("glucoseStatusSummary"), tmpCfgDir)) {
                        violations.append(QStringLiteral("isKdeNotificationEventPopupEnabled should return false when Action= is empty"));
                    }
                    if (!librelinkup::TrayManager::instance().isKdeNotificationEventPopupEnabled(
                            QStringLiteral("highGlucose"), tmpCfgDir)) {
                        violations.append(QStringLiteral("isKdeNotificationEventPopupEnabled should return true when Action=Popup|Sound"));
                    }
                    if (librelinkup::TrayManager::instance().isKdeNotificationEventPopupEnabled(
                            QStringLiteral("medicationDue"), tmpCfgDir)) {
                        violations.append(QStringLiteral("isKdeNotificationEventPopupEnabled should return false when Action=Sound omits Popup"));
                    }
                    if (!librelinkup::TrayManager::instance().isKdeNotificationEventPopupEnabled(
                            QStringLiteral("lowGlucose"), tmpCfgDir)) {
                        violations.append(QStringLiteral("isKdeNotificationEventPopupEnabled should default to true when event is absent"));
                    }
                    QFile::remove(overridePath);
                }
            }
        }

        // Verify Global Shortcut Actions dispatch cleanly via TrayManager -> TelemetryController
        QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
        sync_all();
        const bool initialOv = settingsCtrl->property("overlayVisible").toBool();
        const bool initialAllDesk = settingsCtrl->property("overlayOnAllDesktops").toBool();
        const bool initialHC = settingsCtrl->property("highContrastMode").toBool();

        const bool toggleOvOk = librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ToggleOverlay"));
        sync_all();
        if (!toggleOvOk || settingsCtrl->property("overlayVisible").toBool() == initialOv) {
            violations.append(QStringLiteral("Global shortcut ToggleOverlay did not toggle overlayVisible"));
        }
        librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ToggleOverlay"));
        sync_all();

        const bool toggleAllDeskOk = librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ToggleOverlayAllDesktops"));
        sync_all();
        if (!toggleAllDeskOk || settingsCtrl->property("overlayOnAllDesktops").toBool() == initialAllDesk) {
            violations.append(QStringLiteral("Global shortcut ToggleOverlayAllDesktops did not toggle overlayOnAllDesktops"));
        }
        librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ToggleOverlayAllDesktops"));
        sync_all();

        const bool snoozeOk = librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("SnoozeAlerts30m"));
        sync_all();
        if (!snoozeOk || !ctrl->property("alertsSnoozed").toBool()) {
            violations.append(QStringLiteral("Global shortcut SnoozeAlerts30m did not enable alertsSnoozed"));
        }
        const bool cancelSnoozeOk = librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("CancelAlertSnooze"));
        sync_all();
        if (!cancelSnoozeOk || ctrl->property("alertsSnoozed").toBool()) {
            violations.append(QStringLiteral("Global shortcut CancelAlertSnooze did not clear alertsSnoozed"));
        }

        const bool toggleHcOk = librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ToggleHighContrast"));
        if (!toggleHcOk || settingsCtrl->property("highContrastMode").toBool() == initialHC) {
            violations.append(QStringLiteral("Global shortcut ToggleHighContrast did not immediately sync SettingsController::highContrastMode"));
        }
        librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ToggleHighContrast"));
        if (settingsCtrl->property("highContrastMode").toBool() != initialHC) {
            violations.append(QStringLiteral("Second ToggleHighContrast did not immediately restore SettingsController::highContrastMode"));
        }
        sync_all();

        // Verify /LibreLinkUpKWin D-Bus Scriptable slot surface
        const QMetaObject& kwinMeta = librelinkup::NotificationActionWatcher::staticMetaObject;
        auto checkScriptable = [&](const char* signature, bool expectedScriptable) {
            const int idx = kwinMeta.indexOfMethod(signature);
            if (idx < 0) {
                violations.append(
                    QStringLiteral("NotificationActionWatcher missing expected method '%1'")
                        .arg(QString::fromLatin1(signature))
                );
                return;
            }
            const bool isScriptable = (kwinMeta.method(idx).attributes() & QMetaMethod::Scriptable) != 0;
            if (isScriptable != expectedScriptable) {
                violations.append(
                    QStringLiteral("NotificationActionWatcher method '%1' expected Scriptable=%2, got %3")
                        .arg(QString::fromLatin1(signature))
                        .arg(expectedScriptable ? QStringLiteral("true") : QStringLiteral("false"))
                        .arg(isScriptable ? QStringLiteral("true") : QStringLiteral("false"))
                );
            }
        };
        checkScriptable("invokeGlobalAction(QString)", true);
        checkScriptable("onKWinOverlayGeometry(QString,int,int,int,int)", true);
        checkScriptable("onKWinMainWindowGeometry(QString,int,int,int,int)", true);
        checkScriptable("getDesiredOverlaySync()", true);
        checkScriptable("getDesiredMainSync()", true);
        checkScriptable("onActionInvoked(uint,QString)", false);
        checkScriptable("onNotificationClosed(uint,uint)", false);
        checkScriptable("onGlobalShortcutPressed(QString,QString,qlonglong)", false);
        checkScriptable("deleteLater()", false);

        if (!librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("ShowPopupSummary"))) {
            violations.append(QStringLiteral("Global shortcut ShowPopupSummary returned false"));
        }
        if (!librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("MarkDueMedicationsTaken"))) {
            violations.append(QStringLiteral("Global shortcut MarkDueMedicationsTaken returned false"));
        }
        if (!librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("OpenMedicationsTab"))
            || mainWin->property("activeTab").toString() != QStringLiteral("medications")) {
            violations.append(QStringLiteral("Global shortcut OpenMedicationsTab did not switch to medications tab"));
        }
        if (librelinkup::TrayManager::instance().handleGlobalShortcutAction(QStringLiteral("UnknownNonexistentAction"))) {
            violations.append(QStringLiteral("Unknown global shortcut action should return false"));
        }

        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        sync_all();
        librelinkup_uitest::pump_events(25);
    }

    const QString screenshotDir = qEnvironmentVariable("LLU_EXPORT_SCREENSHOTS_DIR").trimmed();
    if (!screenshotDir.isEmpty()) {
        QDir dir(screenshotDir);
        dir.mkpath(QStringLiteral("."));

        // 1. Main Window - Dashboard (Dark theme, 980x680, with interactive graph point hover & HA multi-patient selector active)
        QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "updateDataSource", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("home_assistant")));
        QMetaObject::invokeMethod(ctrl, "selectHaPatient", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("sensor.alex_patient_measurement")));
        QMetaObject::invokeMethod(settingsCtrl, "updateThemeMode", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("dark")));
        sync_all();
        mainWin->resize(980, 680);
        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        mainWin->show();
        librelinkup_uitest::pump_events(80);
        if (QQuickItem* canvas = mainWin->findChild<QQuickItem*>(QStringLiteral("glucoseCanvas"))) {
            QMetaObject::invokeMethod(canvas, "requestPaint", Qt::DirectConnection);
            QMetaObject::invokeMethod(
                canvas,
                "updateHoverAt",
                Qt::DirectConnection,
                Q_ARG(QVariant, QVariant(canvas->width() * 0.58)),
                Q_ARG(QVariant, QVariant(canvas->height() * 0.45))
            );
            librelinkup_uitest::pump_events(60);
        }
        QImage dashImg = mainWin->grabWindow();
        dashImg.save(dir.filePath(QStringLiteral("app-dashboard.png")));

        // 2. Main Window - Medications & Glycemic Analytics (Dark theme, 980x880 to showcase full tab)
        mainWin->resize(980, 880);
        mainWin->setProperty("activeTab", QStringLiteral("medications"));
        sync_all();
        librelinkup_uitest::pump_events(80);
        QImage medsImg = mainWin->grabWindow();
        medsImg.save(dir.filePath(QStringLiteral("app-medications.png")));
        mainWin->resize(980, 680);

        // 3. Main Window - General, Tray & Overlay Settings (Dark theme, 980x680)
        mainWin->setProperty("activeTab", QStringLiteral("general"));
        sync_all();
        if (QQuickItem* genFlick = mainWin->findChild<QQuickItem*>(QStringLiteral("generalScrollView"))) {
            genFlick->setProperty("contentY", 0.0);
        }
        librelinkup_uitest::pump_events(60);
        QImage settingsImg = mainWin->grabWindow();
        settingsImg.save(dir.filePath(QStringLiteral("app-settings.png")));

        // 4. Main Window - Home Assistant LibreLink Integration & Multi-Patient Settings (Dark theme, 980x680)
        if (QQuickItem* genFlick = mainWin->findChild<QQuickItem*>(QStringLiteral("generalScrollView"))) {
            const qreal maxScroll = std::max<qreal>(
                0.0,
                genFlick->property("contentHeight").toReal() - genFlick->height()
            );
            genFlick->setProperty("contentY", maxScroll);
        }
        sync_all();
        librelinkup_uitest::pump_events(60);
        QImage haSettingsImg = mainWin->grabWindow();
        haSettingsImg.save(dir.filePath(QStringLiteral("app-home-assistant.png")));
        QMetaObject::invokeMethod(ctrl, "selectHaPatient", Qt::DirectConnection, Q_ARG(QString, QString()));
        QMetaObject::invokeMethod(settingsCtrl, "updateDataSource", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("librelinkup")));
        sync_all();

        // 4. Desktop Overlay Widget (Dark Slate Theme & Classic Status-Color Theme side-by-side)
        if (QQuickWindow* ovWin = qobject_cast<QQuickWindow*>(librelinkup::find_overlay_window())) {
            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOnAllDesktops", Qt::DirectConnection, Q_ARG(bool, true));
            ovWin->resize(276, 88);

            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayDarkTheme", Qt::DirectConnection, Q_ARG(bool, true));
            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOpacityPercent", Qt::DirectConnection, Q_ARG(int, 92));
            sync_all();
            librelinkup_uitest::pump_events(60);
            QImage ovDarkImg = ovWin->grabWindow();

            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayDarkTheme", Qt::DirectConnection, Q_ARG(bool, false));
            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOpacityPercent", Qt::DirectConnection, Q_ARG(int, 95));
            sync_all();
            librelinkup_uitest::pump_events(60);
            QImage ovColorImg = ovWin->grabWindow();

            QImage ovComposite(620, 148, QImage::Format_ARGB32_Premultiplied);
            ovComposite.fill(QColor(15, 23, 42));
            {
                QPainter p(&ovComposite);
                p.setRenderHint(QPainter::Antialiasing, true);
                p.setRenderHint(QPainter::TextAntialiasing, true);

                QFont labelFont = p.font();
                labelFont.setPixelSize(12);
                labelFont.setBold(true);
                p.setFont(labelFont);
                p.setPen(QColor(203, 213, 225));
                p.drawText(QRect(24, 10, 276, 20), Qt::AlignCenter, QStringLiteral("Overlay — Dark Slate Theme"));
                p.drawText(QRect(320, 10, 276, 20), Qt::AlignCenter, QStringLiteral("Overlay — Status Color Theme"));

                p.drawImage(24, 38, ovDarkImg.scaled(276, 88, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
                p.drawImage(320, 38, ovColorImg.scaled(276, 88, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
            }
            ovComposite.save(dir.filePath(QStringLiteral("overlay-widget.png")));
            ovWin->hide();
        }

        // 4. System Tray Icons Showcase (Default SVG Drop Icons + Dynamic Glucose Value Badges)
        {
            QImage trayComposite(660, 152, QImage::Format_ARGB32_Premultiplied);
            trayComposite.fill(QColor(15, 23, 42));
            QPainter p(&trayComposite);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);

            struct TraySample {
                QIcon icon;
                QString label;
                QColor panelBg;
            };
            const QList<TraySample> samples = {
                {
                    librelinkup::build_multisize_svg_icon(QStringLiteral(":/qt/qml/io/github/librelinkup/src/qml/icons/tray-icon-dark.svg")),
                    QStringLiteral("Dark Panel Icon"),
                    QColor(30, 41, 59)
                },
                {
                    librelinkup::build_multisize_svg_icon(QStringLiteral(":/qt/qml/io/github/librelinkup/src/qml/icons/tray-icon-light.svg")),
                    QStringLiteral("Light Panel Icon"),
                    QColor(226, 232, 240)
                },
                {
                    librelinkup::build_glucose_badge_icon(QStringLiteral("118"), QStringLiteral("→"), QStringLiteral("#22c55e")),
                    QStringLiteral("In Range (118 →)"),
                    QColor(30, 41, 59)
                },
                {
                    librelinkup::build_glucose_badge_icon(QStringLiteral("214"), QStringLiteral("↑"), QStringLiteral("#f59e0b")),
                    QStringLiteral("High (214 ↑)"),
                    QColor(30, 41, 59)
                },
                {
                    librelinkup::build_glucose_badge_icon(QStringLiteral("62"), QStringLiteral("↓"), QStringLiteral("#ef4444")),
                    QStringLiteral("Low (62 ↓)"),
                    QColor(30, 41, 59)
                }
            };

            QFont f = p.font();
            f.setPixelSize(11);
            f.setBold(true);
            p.setFont(f);

            const int slotW = 124;
            const int startX = 20;
            for (int i = 0; i < samples.size(); ++i) {
                const int cx = startX + i * slotW;
                QRectF tileRect(cx + 22, 18, 80, 80);
                p.setPen(QPen(QColor(148, 163, 184, 70), 1.0));
                p.setBrush(samples[i].panelBg);
                p.drawRoundedRect(tileRect, 14, 14);

                QPixmap pm = samples[i].icon.pixmap(64, 64);
                p.drawPixmap(cx + 30, 26, 64, 64, pm);

                p.setPen(QColor(226, 232, 240));
                p.drawText(QRect(cx, 108, slotW, 28), Qt::AlignCenter, samples[i].label);
            }
            p.end();
            trayComposite.save(dir.filePath(QStringLiteral("tray-icons.png")));
        }
    }

    const QString videoFramesDir = qEnvironmentVariable("LLU_EXPORT_VIDEO_FRAMES_DIR").trimmed();
    if (!videoFramesDir.isEmpty()) {
        QDir vdir(videoFramesDir);
        vdir.mkpath(QStringLiteral("."));

        QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "updateThemeMode", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("dark")));
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayDarkTheme", Qt::DirectConnection, Q_ARG(bool, true));
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOpacityPercent", Qt::DirectConnection, Q_ARG(int, 92));

        mainWin->resize(980, 660);
        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        mainWin->show();
        librelinkup_uitest::pump_events(80);

        QQuickWindow* ovWin = qobject_cast<QQuickWindow*>(librelinkup::find_overlay_window());
        QQuickWindow* logWin = qobject_cast<QQuickWindow*>(librelinkup::find_log_viewer_window());
        QQuickWindow* aboutWin = qobject_cast<QQuickWindow*>(librelinkup::find_about_window());
        QQuickItem* canvas = mainWin->findChild<QQuickItem*>(QStringLiteral("glucoseCanvas"));

        // Capture key QML window snapshots
        QVector<QImage> hoverDashFrames;
        if (canvas) {
            QMetaObject::invokeMethod(canvas, "clearHover", Qt::DirectConnection);
            librelinkup_uitest::pump_events(30);
        }
        QImage dashBaseDark = mainWin->grabWindow().scaled(980, 660, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        const int hoverSteps = 15;
        for (int s = 0; s < hoverSteps; ++s) {
            if (canvas) {
                const qreal ratio = static_cast<qreal>(s) / static_cast<qreal>(hoverSteps - 1);
                const qreal rx = 56.0 + ratio * (canvas->width() - 84.0);
                QMetaObject::invokeMethod(
                    canvas,
                    "updateHoverAt",
                    Qt::DirectConnection,
                    Q_ARG(QVariant, QVariant(rx)),
                    Q_ARG(QVariant, QVariant(canvas->height() * 0.48))
                );
                librelinkup_uitest::pump_events(25);
            }
            hoverDashFrames.append(mainWin->grabWindow().scaled(980, 660, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        }
        if (canvas) {
            QMetaObject::invokeMethod(canvas, "clearHover", Qt::DirectConnection);
        }

        // Light mode dashboard snapshot
        QMetaObject::invokeMethod(settingsCtrl, "updateThemeMode", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("light")));
        librelinkup_uitest::pump_events(60);
        QImage dashLight = mainWin->grabWindow().scaled(980, 660, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        // Restore Dark mode for Settings, Alerts, Account, LogViewer, and About snapshots
        QMetaObject::invokeMethod(settingsCtrl, "updateThemeMode", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("dark")));
        librelinkup_uitest::pump_events(60);

        mainWin->setProperty("activeTab", QStringLiteral("general"));
        librelinkup_uitest::pump_events(50);
        QImage tabGeneralImg = mainWin->grabWindow().scaled(980, 660, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        mainWin->setProperty("activeTab", QStringLiteral("alerts"));
        librelinkup_uitest::pump_events(50);
        QImage tabAlertsImg = mainWin->grabWindow().scaled(980, 660, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        mainWin->setProperty("activeTab", QStringLiteral("account"));
        librelinkup_uitest::pump_events(50);
        QImage tabAccountImg = mainWin->grabWindow().scaled(980, 660, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

        mainWin->setProperty("activeTab", QStringLiteral("dashboard"));
        librelinkup_uitest::pump_events(40);

        QImage ovDarkImg(276, 88, QImage::Format_ARGB32_Premultiplied);
        QImage ovColorImg(276, 88, QImage::Format_ARGB32_Premultiplied);
        if (ovWin) {
            ovWin->resize(276, 88);
            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayDarkTheme", Qt::DirectConnection, Q_ARG(bool, true));
            librelinkup_uitest::pump_events(40);
            ovDarkImg = ovWin->grabWindow().scaled(276, 88, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayDarkTheme", Qt::DirectConnection, Q_ARG(bool, false));
            librelinkup_uitest::pump_events(40);
            ovColorImg = ovWin->grabWindow().scaled(276, 88, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

            QMetaObject::invokeMethod(settingsCtrl, "updateOverlayDarkTheme", Qt::DirectConnection, Q_ARG(bool, true));
            ovWin->hide();
        }

        QImage logDialogImg;
        if (logWin) {
            QMetaObject::invokeMethod(logWin, "openLogWindow", Qt::DirectConnection);
            logWin->resize(720, 460);
            librelinkup_uitest::pump_events(50);
            logDialogImg = logWin->grabWindow().scaled(720, 460, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            logWin->hide();
        }

        QImage aboutDialogImg;
        if (aboutWin) {
            QMetaObject::invokeMethod(aboutWin, "openAboutWindow", Qt::DirectConnection);
            aboutWin->resize(580, 500);
            librelinkup_uitest::pump_events(50);
            aboutDialogImg = aboutWin->grabWindow().scaled(580, 500, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            aboutWin->hide();
        }

        QPixmap trayBadgePm = librelinkup::build_glucose_badge_icon(
            QStringLiteral("112"),
            QStringLiteral("→"),
            QStringLiteral("#22c55e")
        ).pixmap(28, 28);
        QPixmap appIconPm = librelinkup::build_multisize_svg_icon(
            QStringLiteral(":/qt/qml/io/github/librelinkup/src/qml/icons/tray-icon-dark.svg")
        ).pixmap(24, 24);

        const int totalFrames = 360; // 12 seconds @ 30fps
        for (int f = 0; f < totalFrames; ++f) {
            QImage desktop(1280, 800, QImage::Format_RGB32);
            QPainter p(&desktop);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::TextAntialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);

            // KDE Plasma 6 desktop wallpaper gradient
            QLinearGradient bgGrad(0, 0, 1280, 756);
            bgGrad.setColorAt(0.0, QColor(15, 23, 42));
            bgGrad.setColorAt(0.5, QColor(23, 37, 84));
            bgGrad.setColorAt(1.0, QColor(15, 118, 110));
            p.fillRect(0, 0, 1280, 756, bgGrad);

            bool showMainWin = (f < 338);
            bool useColorOv = (f >= 100 && f < 135);
            QPoint ovPos(984, 24);
            if (f >= 105 && f < 135) {
                const double t = static_cast<double>(f - 105) / 29.0;
                const int dy = static_cast<int>(std::sin(t * 3.14159265) * 90.0);
                ovPos = QPoint(984 - dy / 2, 24 + dy);
            } else if (!showMainWin) {
                ovPos = QPoint(960, 36);
            }

            QPointF cursorPos(640, 400);
            QString bannerCaption;

            if (showMainWin) {
                // Window drop shadow & frame
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0, 0, 0, 110));
                p.drawRoundedRect(QRectF(42, 34, 988, 668), 12, 12);

                QImage currentMain = dashBaseDark;
                if (f < 15) {
                    currentMain = dashBaseDark;
                    cursorPos = QPointF(260 + f * 8, 220 + f * 12);
                    bannerCaption = QStringLiteral("Live Blood Glucose Dashboard & KDE System Tray Badge");
                } else if (f < 90) {
                    const int idx = std::clamp(((f - 15) * hoverSteps) / 75, 0, hoverSteps - 1);
                    currentMain = hoverDashFrames.value(idx, dashBaseDark);
                    const double ratio = static_cast<double>(f - 15) / 74.0;
                    cursorPos = QPointF(120.0 + ratio * 820.0, 485.0);
                    bannerCaption = QStringLiteral("12-Hour Interactive Glucose Graph — Point Hover Inspection");
                } else if (f < 135) {
                    currentMain = dashBaseDark;
                    cursorPos = QPointF(ovPos.x() + 140, ovPos.y() + 44);
                    bannerCaption = QStringLiteral("Floating Desktop Overlay — Dark Slate & Status Color Themes + Multi-Monitor Drag");
                } else if (f < 165) {
                    currentMain = dashLight;
                    cursorPos = QPointF(532, 270);
                    bannerCaption = QStringLiteral("Native KDE Plasma 6 Breeze Light & Breeze Dark Theme Support");
                } else if (f < 180) {
                    currentMain = dashBaseDark;
                    cursorPos = QPointF(480, 270);
                    bannerCaption = QStringLiteral("Native KDE Plasma 6 Breeze Light & Breeze Dark Theme Support");
                } else if (f < 225) {
                    currentMain = tabGeneralImg;
                    cursorPos = QPointF(492, 54);
                    bannerCaption = QStringLiteral("General, System Tray Badge & Floating Overlay Transparency Settings");
                } else if (f < 248) {
                    currentMain = tabAlertsImg;
                    cursorPos = QPointF(580, 54);
                    bannerCaption = QStringLiteral("Customizable High/Low Glucose Thresholds & Audio/Window Alerts");
                } else if (f < 270) {
                    currentMain = tabAccountImg;
                    cursorPos = QPointF(668, 54);
                    bannerCaption = QStringLiteral("AES-256-GCM + PBKDF2-HMAC-SHA256 Encrypted Credential Vault");
                } else {
                    currentMain = dashBaseDark;
                }

                p.drawImage(46, 30, currentMain);

                if (f >= 270 && f < 315 && !logDialogImg.isNull()) {
                    p.setBrush(QColor(0, 0, 0, 140));
                    p.drawRoundedRect(QRectF(172, 134, 728, 468), 12, 12);
                    p.drawImage(176, 130, logDialogImg);
                    cursorPos = QPointF(520, 260);
                    bannerCaption = QStringLiteral("Built-In Diagnostic Log Viewer — Category & Severity Filtering + Export");
                } else if (f >= 315 && f < 338 && !aboutDialogImg.isNull()) {
                    p.setBrush(QColor(0, 0, 0, 140));
                    p.drawRoundedRect(QRectF(242, 114, 588, 508), 12, 12);
                    p.drawImage(246, 110, aboutDialogImg);
                    cursorPos = QPointF(536, 320);
                    bannerCaption = QStringLiteral("About LibreLinkUp Rust Desktop v0.2.0 — Apache-2.0 License");
                }
            } else {
                cursorPos = QPointF(ovPos.x() + 120, ovPos.y() + 44);
                bannerCaption = QStringLiteral("Overlay-Only Mode — Floating Desktop Overlay + System Tray Badge (No Taskbar Clutter)");
            }

            // Draw Floating Desktop Overlay Widget
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 110));
            p.drawRoundedRect(QRectF(ovPos.x() - 2, ovPos.y() + 3, 280, 92), 16, 16);
            p.drawImage(ovPos.x(), ovPos.y(), useColorOv ? ovColorImg : ovDarkImg);

            // Draw KDE Plasma 6 Bottom Panel (y = 756..800)
            p.fillRect(0, 756, 1280, 44, QColor(15, 23, 42, 238));
            p.setPen(QColor(51, 65, 85));
            p.drawLine(0, 756, 1280, 756);

            // KDE Launcher icon on left of panel
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(29, 153, 243));
            p.drawRoundedRect(QRectF(12, 764, 28, 28), 6, 6);
            p.setPen(Qt::white);
            QFont kf = p.font();
            kf.setPixelSize(14);
            kf.setBold(true);
            p.setFont(kf);
            p.drawText(QRect(12, 764, 28, 28), Qt::AlignCenter, QStringLiteral("K"));

            // Task Manager entry ONLY when main window is open (never when only overlay is visible!)
            if (showMainWin) {
                p.setPen(QPen(QColor(56, 189, 248, 160), 1.0));
                p.setBrush(QColor(30, 41, 59));
                p.drawRoundedRect(QRectF(52, 762, 236, 32), 6, 6);
                p.drawPixmap(60, 766, 24, 24, appIconPm);
                QFont tf = p.font();
                tf.setPixelSize(12);
                tf.setBold(false);
                p.setFont(tf);
                p.setPen(QColor(226, 232, 240));
                p.drawText(QRect(92, 762, 188, 32), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("LibreLinkUp Rust Desktop"));
            }

            // System Tray area on right of panel (ALWAYS shows the live glucose badge icon!)
            p.setPen(QPen(QColor(71, 85, 105), 1.0));
            p.setBrush(QColor(30, 41, 59));
            p.drawRoundedRect(QRectF(1124, 762, 144, 32), 6, 6);
            p.drawPixmap(1134, 764, 28, 28, trayBadgePm);
            QFont cf = p.font();
            cf.setPixelSize(12);
            cf.setBold(true);
            p.setFont(cf);
            p.setPen(QColor(226, 232, 240));
            p.drawText(QRect(1170, 762, 90, 32), Qt::AlignCenter, QStringLiteral("10:05 AM"));

            // Caption pill at bottom-left above panel
            if (!bannerCaption.isEmpty()) {
                QFont bf = p.font();
                bf.setPixelSize(13);
                bf.setBold(true);
                p.setFont(bf);
                p.setPen(QPen(QColor(56, 189, 248, 180), 1.5));
                p.setBrush(QColor(15, 23, 42, 225));
                p.drawRoundedRect(QRectF(46, 708, 680, 36), 8, 8);
                p.setPen(QColor(248, 250, 252));
                p.drawText(QRect(62, 708, 650, 36), Qt::AlignVCenter | Qt::AlignLeft, bannerCaption);
            }

            // Draw animated cursor pointer
            QPainterPath cursorPath;
            cursorPath.moveTo(cursorPos);
            cursorPath.lineTo(cursorPos.x(), cursorPos.y() + 18);
            cursorPath.lineTo(cursorPos.x() + 5, cursorPos.y() + 14);
            cursorPath.lineTo(cursorPos.x() + 9, cursorPos.y() + 21);
            cursorPath.lineTo(cursorPos.x() + 12, cursorPos.y() + 19);
            cursorPath.lineTo(cursorPos.x() + 8, cursorPos.y() + 12);
            cursorPath.lineTo(cursorPos.x() + 14, cursorPos.y() + 12);
            cursorPath.closeSubpath();
            p.setPen(QPen(QColor(15, 23, 42), 1.5));
            p.setBrush(Qt::white);
            p.drawPath(cursorPath);

            p.end();
            const QString frameName = QStringLiteral("frame_%1.png").arg(f, 4, 10, QLatin1Char('0'));
            desktop.save(vdir.filePath(frameName));
        }
    }

    mainWin->hide();
    if (violations.isEmpty()) {
        return QStringLiteral("OK");
    }
    return violations.join(QStringLiteral("\n"));
}

namespace librelinkup_uitest {

QString kwin_mock_preamble_js() {
    return QStringLiteral(
        "var __dbusCalls = [];\n"
        "var __shortcuts = {};\n"
        "var __desiredOverlaySync = '2207,131,276,88,1';\n"
        "var __desiredMainSync = '5638,230,1175,865';\n"
        "function makeSignal() {\n"
        "  var cbs = [];\n"
        "  return {\n"
        "    connect: function(fn) { cbs.push(fn); },\n"
        "    emit: function() {\n"
        "      var args = Array.prototype.slice.call(arguments);\n"
        "      for (var i = 0; i < cbs.length; ++i) { cbs[i].apply(null, args); }\n"
        "    }\n"
        "  };\n"
        "}\n"
        "function makeWindow(opts) {\n"
        "  var w = {\n"
        "    internalId: opts.id || '{win-1}',\n"
        "    caption: opts.caption || '',\n"
        "    resourceClass: opts.resourceClass || 'io.github.russellmilliner.LibreLinkUpDesktop',\n"
        "    desktopFileName: opts.desktopFileName || 'io.github.russellmilliner.LibreLinkUpDesktop',\n"
        "    popupWindow: !!opts.popupWindow,\n"
        "    tooltip: !!opts.tooltip,\n"
        "    transient: !!opts.transient,\n"
        "    noBorder: false,\n"
        "    keepAbove: false,\n"
        "    skipTaskbar: false,\n"
        "    skipPager: false,\n"
        "    skipSwitcher: false,\n"
        "    onAllDesktops: false,\n"
        "    minimized: !!opts.minimized,\n"
        "    move: false,\n"
        "    resize: false,\n"
        "    output: { name: opts.outputName || 'DP-2' },\n"
        "    frameGeometry: {\n"
        "      x: opts.x !== undefined ? opts.x : 1142,\n"
        "      y: opts.y !== undefined ? opts.y : 676,\n"
        "      width: opts.width !== undefined ? opts.width : 276,\n"
        "      height: opts.height !== undefined ? opts.height : 88\n"
        "    },\n"
        "    captionChanged: makeSignal(),\n"
        "    closed: makeSignal(),\n"
        "    skipTaskbarChanged: makeSignal(),\n"
        "    skipPagerChanged: makeSignal(),\n"
        "    skipSwitcherChanged: makeSignal(),\n"
        "    keepAboveChanged: makeSignal(),\n"
        "    noBorderChanged: makeSignal(),\n"
        "    minimizedChanged: makeSignal(),\n"
        "    interactiveMoveResizeFinished: makeSignal(),\n"
        "    moveResizedChanged: makeSignal(),\n"
        "    frameGeometryChanged: makeSignal()\n"
        "  };\n"
        "  return w;\n"
        "}\n"
        "var workspace = {\n"
        "  stackingOrder: [],\n"
        "  activeWindow: null,\n"
        "  windowList: function() { return this.stackingOrder; },\n"
        "  windowAdded: makeSignal()\n"
        "};\n"
        "function registerShortcut(name, title, seq, cb) {\n"
        "  __shortcuts[name] = cb;\n"
        "}\n"
        "function callDBus(service, path, iface, method) {\n"
        "  var rest = Array.prototype.slice.call(arguments, 4);\n"
        "  var cb = (rest.length > 0 && typeof rest[rest.length - 1] === 'function') ? rest.pop() : null;\n"
        "  __dbusCalls.push({ service: service, path: path, iface: iface, method: method, args: rest });\n"
        "  if (method === 'getDesiredOverlaySync' && cb) { cb(__desiredOverlaySync); }\n"
        "  if (method === 'getDesiredMainSync' && cb) { cb(__desiredMainSync); }\n"
        "}\n"
    );
}

} // namespace librelinkup_uitest

QString librelinkup_run_desktop_widget_tests() {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QLoggingCategory::setFilterRules(QStringLiteral("union.*=false\nqt.core.qobject.connect=false"));
    if (!std::getenv("QT_QUICK_CONTROLS_STYLE")) {
        qputenv("QT_QUICK_CONTROLS_STYLE", "org.kde.breeze");
    }

    static int argc = 1;
    static char arg0[] = "librelinkup-widget-test";
    static char* argv[] = {arg0, nullptr};

    QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    std::unique_ptr<QApplication> ownedApp;
    if (!app) {
        ownedApp.reset(new QApplication(argc, argv));
        app = ownedApp.get();
    }
    librelinkup::install_wheel_scroll_filter();

    QQmlApplicationEngine engine;
    QStringList qmlErrors;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &engine,
        [&qmlErrors](const QList<QQmlError>& warnings) {
            for (const QQmlError& e : warnings) {
                qmlErrors.append(e.toString());
            }
        });
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/io/github/librelinkup/src/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return QStringLiteral("FAIL: Failed to load Main.qml\n") + qmlErrors.join(QLatin1Char('\n'));
    }

    QQuickWindow* mainWin = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (!mainWin) {
        return QStringLiteral("FAIL: Root object is not a QQuickWindow");
    }
    QObject* ctrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupAppController"));
    QObject* settingsCtrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupSettingsController"));
    QObject* medsCtrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupMedicationsController"));
    if (!ctrl || !settingsCtrl || !medsCtrl) {
        return QStringLiteral("FAIL: Missing core controllers on MainWindow");
    }

    auto sync_all = [ctrl, settingsCtrl, medsCtrl]() {
        QMetaObject::invokeMethod(ctrl, "tick", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "sync", Qt::DirectConnection);
        QMetaObject::invokeMethod(medsCtrl, "sync", Qt::DirectConnection);
        librelinkup_uitest::pump_events(30);
    };

    QStringList violations;
    QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
    sync_all();

    // 1. Show OverlayWidget and verify it instantiates, displays glucose data, and has zero layout overflows
    QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
    sync_all();

    QQuickWindow* ovWin = qobject_cast<QQuickWindow*>(librelinkup::find_overlay_window());
    if (!ovWin) {
        return QStringLiteral("FAIL: librelinkupOverlayWindow was not created");
    }
    if (!ovWin->isVisible()) {
        violations.append(QStringLiteral("OverlayWidget failed to become visible when overlayVisible=true"));
    }

    for (const QSize& sz : {QSize(276, 88), QSize(240, 80)}) {
        ovWin->resize(sz);
        librelinkup_uitest::pump_events(30);
        librelinkup_uitest::inspect_item_tree(
            ovWin->contentItem(),
            ovWin,
            QStringLiteral("WidgetTest %1x%2").arg(sz.width()).arg(sz.height()),
            violations
        );
    }
    ovWin->resize(QSize(276, 88));
    librelinkup_uitest::pump_events(20);

    // 2. Verify allDesktops toggle updates title ([SingleDesktop] vs standard) for KWin desktop pinning
    QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOnAllDesktops", Qt::DirectConnection, Q_ARG(bool, false));
    sync_all();
    if (!ovWin->title().contains(QStringLiteral("[SingleDesktop]"))) {
        violations.append(QStringLiteral("OverlayWidget title must include [SingleDesktop] when onAllDesktops=false"));
    }
    QMetaObject::invokeMethod(settingsCtrl, "updateOverlayOnAllDesktops", Qt::DirectConnection, Q_ARG(bool, true));
    sync_all();
    if (ovWin->title().contains(QStringLiteral("[SingleDesktop]"))) {
        violations.append(QStringLiteral("OverlayWidget title must not include [SingleDesktop] when onAllDesktops=true"));
    }

    // 3. Verify NotificationActionWatcher D-Bus bridge (`onKWinOverlayGeometry` + `getDesiredOverlaySync`)
    // and hide -> restore placement preservation across BOTH SettingsController and TelemetryController!
    librelinkup::NotificationActionWatcher watcher;
    if (QScreen* sc = ovWin->screen()) {
        const QRect scGeom = sc->geometry();
        const int targetGlobalX = scGeom.x() + 245;
        const int targetGlobalY = scGeom.y() + 152;
        watcher.onKWinOverlayGeometry(sc->name(), targetGlobalX, targetGlobalY, 276, 88);
        sync_all();

        const QString expectedSync = QStringLiteral("%1,%2,276,88,1").arg(targetGlobalX).arg(targetGlobalY);
        if (watcher.getDesiredOverlaySync() != expectedSync) {
            violations.append(
                QStringLiteral("getDesiredOverlaySync() mismatch: expected '%1', got '%2'")
                    .arg(expectedSync, watcher.getDesiredOverlaySync())
            );
        }
        if (settingsCtrl->property("overlayScreenName").toString() != sc->name() ||
            settingsCtrl->property("overlayX").toInt() != 245 ||
            settingsCtrl->property("overlayY").toInt() != 152) {
            violations.append(QStringLiteral("NotificationActionWatcher::onKWinOverlayGeometry failed to persist placement"));
        }

        // 3a. Hide -> Restore via SettingsController (Overlay 'X' button & MainWindow button path)
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, false));
        sync_all();
        if (ovWin->isVisible()) {
            violations.append(QStringLiteral("OverlayWidget stayed visible after SettingsController::updateOverlayVisible(false)"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
        sync_all();
        if (!ovWin->isVisible() ||
            ovWin->screen() != sc ||
            std::abs((ovWin->x() - scGeom.x()) - 245) > 2 ||
            std::abs((ovWin->y() - scGeom.y()) - 152) > 2) {
            violations.append(
                QStringLiteral("SettingsController hide->restore failed to restore (%1, 245, 152); got (%2, %3, %4)")
                    .arg(sc->name())
                    .arg(ovWin->screen() ? ovWin->screen()->name() : QStringLiteral("<null>"))
                    .arg(ovWin->x() - scGeom.x())
                    .arg(ovWin->y() - scGeom.y())
            );
        }

        // 3b. Move again, then Hide -> Restore via TelemetryController (System Tray menu action path)
        watcher.onKWinOverlayGeometry(sc->name(), scGeom.x() + 318, scGeom.y() + 194, 276, 88);
        sync_all();
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, false));
        sync_all();
        if (ovWin->isVisible()) {
            violations.append(QStringLiteral("OverlayWidget stayed visible after SettingsController::updateOverlayVisible(false)"));
        }
        QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
        sync_all();
        if (!ovWin->isVisible() ||
            ovWin->screen() != sc ||
            std::abs((ovWin->x() - scGeom.x()) - 318) > 2 ||
            std::abs((ovWin->y() - scGeom.y()) - 194) > 2 ||
            watcher.getDesiredOverlaySync() != QStringLiteral("%1,%2,276,88,1").arg(scGeom.x() + 318).arg(scGeom.y() + 194)) {
            violations.append(
                QStringLiteral("TelemetryController (tray) hide->restore failed to restore (%1, 318, 194); got (%2, %3, %4)")
                    .arg(sc->name())
                    .arg(ovWin->screen() ? ovWin->screen()->name() : QStringLiteral("<null>"))
                    .arg(ovWin->x() - scGeom.x())
                    .arg(ovWin->y() - scGeom.y())
            );
        }
    }

    // 4. Evaluate production KWin resident JS in QJSEngine to verify cross-monitor drag -> hide -> restore
    {
        QJSEngine js;
        const QString script = librelinkup_uitest::kwin_mock_preamble_js()
            + librelinkup::build_kwin_resident_script_js(
                QStringLiteral("io.github.russellmilliner.LibreLinkUpDesktop"),
                2207, 131, 276, 88,
                librelinkup::kwin_dbus_interface_name()
            )
            + QStringLiteral(
                "\n(function() {\n"
                "  var errs = [];\n"
                "  // Create initial Wayland overlay surface (empty caption on windowAdded, then captionChanged)\n"
                "  var w1 = makeWindow({ id: '{ov-1}', caption: '', x: 1142, y: 676, width: 276, height: 88, outputName: 'DP-2' });\n"
                "  workspace.stackingOrder = [w1];\n"
                "  workspace.windowAdded.emit(w1);\n"
                "  if (w1.frameGeometry.x !== 2207 || w1.frameGeometry.y !== 131) {\n"
                "    errs.push('Initial windowAdded failed to pre-snap overlay to (2207,131): got ' + JSON.stringify(w1.frameGeometry));\n"
                "  }\n"
                "  w1.caption = 'LibreLinkUp Rust Desktop Overlay — LibreLinkUp Rust Desktop';\n"
                "  w1.captionChanged.emit();\n"
                "  // Simulate dragging overlay from DP-2 to DP-3 (5600, 180)\n"
                "  w1.move = true;\n"
                "  w1.moveResizedChanged.emit();\n"
                "  w1.output = { name: 'DP-3' };\n"
                "  w1.frameGeometry = { x: 5600, y: 180, width: 276, height: 88 };\n"
                "  w1.move = false;\n"
                "  w1.interactiveMoveResizeFinished.emit();\n"
                "  var dragCalls = __dbusCalls.filter(function(c) { return c.method === 'onKWinOverlayGeometry'; });\n"
                "  if (dragCalls.length === 0) {\n"
                "    errs.push('Expected onKWinOverlayGeometry D-Bus callback after drag finish');\n"
                "  } else {\n"
                "    var last = dragCalls[dragCalls.length - 1];\n"
                "    if (last.service !== 'io.github.russellmilliner.LibreLinkUpDesktop' ||\n"
                "        last.iface !== 'io.github.russellmilliner.LibreLinkUpDesktop.KWinBridge' ||\n"
                "        last.args[0] !== 'DP-3' || last.args[1] !== 5600 || last.args[2] !== 180) {\n"
                "      errs.push('Unexpected onKWinOverlayGeometry payload: ' + JSON.stringify(last));\n"
                "    }\n"
                "  }\n"
                "  // Hide overlay (Wayland surface destroyed -> closed signal)\n"
                "  workspace.stackingOrder = [];\n"
                "  w1.closed.emit();\n"
                "  // Restore overlay: SyncOverlay runs + new Wayland window w2 maps with empty caption at default KWin coords\n"
                "  __desiredOverlaySync = '5600,180,276,88,1';\n"
                "  __shortcuts['LibreLinkUp SyncOverlay']();\n"
                "  var w2 = makeWindow({ id: '{ov-2}', caption: '', x: 2560, y: 0, width: 276, height: 88, outputName: 'HDMI-A-1' });\n"
                "  workspace.stackingOrder = [w2];\n"
                "  workspace.windowAdded.emit(w2);\n"
                "  w2.caption = 'LibreLinkUp Rust Desktop Overlay — LibreLinkUp Rust Desktop';\n"
                "  w2.captionChanged.emit();\n"
                "  if (w2.frameGeometry.x !== 5600 || w2.frameGeometry.y !== 180) {\n"
                "    errs.push('Restored Wayland overlay failed to snap back to DP-3 (5600,180): got ' + JSON.stringify(w2.frameGeometry));\n"
                "  }\n"
                "  return errs.join('\\n');\n"
                "})()\n"
            );
        const QJSValue res = js.evaluate(script);
        if (res.isError()) {
            violations.append(QStringLiteral("KWin JS evaluation error: %1").arg(res.toString()));
        } else if (!res.toString().isEmpty()) {
            violations.append(res.toString());
        }
    }

    mainWin->hide();
    return violations.isEmpty() ? QStringLiteral("OK") : violations.join(QStringLiteral("\n"));
}

QString librelinkup_run_task_manager_icon_tests() {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QLoggingCategory::setFilterRules(QStringLiteral("union.*=false\nqt.core.qobject.connect=false"));
    if (!std::getenv("QT_QUICK_CONTROLS_STYLE")) {
        qputenv("QT_QUICK_CONTROLS_STYLE", "org.kde.breeze");
    }

    static int argc = 1;
    static char arg0[] = "librelinkup-taskbar-test";
    static char* argv[] = {arg0, nullptr};

    QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    std::unique_ptr<QApplication> ownedApp;
    if (!app) {
        ownedApp.reset(new QApplication(argc, argv));
        app = ownedApp.get();
    }
    librelinkup::install_wheel_scroll_filter();

    QQmlApplicationEngine engine;
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/io/github/librelinkup/src/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        return QStringLiteral("FAIL: Failed to load Main.qml");
    }

    QQuickWindow* mainWin = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (!mainWin) {
        return QStringLiteral("FAIL: Root object is not a QQuickWindow");
    }
    QObject* ctrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupAppController"));
    QObject* settingsCtrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupSettingsController"));
    QObject* medsCtrl = mainWin->findChild<QObject*>(QStringLiteral("librelinkupMedicationsController"));
    if (!ctrl || !settingsCtrl || !medsCtrl) {
        return QStringLiteral("FAIL: Missing controllers");
    }

    auto sync_all = [ctrl, settingsCtrl, medsCtrl]() {
        QMetaObject::invokeMethod(ctrl, "tick", Qt::DirectConnection);
        QMetaObject::invokeMethod(settingsCtrl, "sync", Qt::DirectConnection);
        QMetaObject::invokeMethod(medsCtrl, "sync", Qt::DirectConnection);
        librelinkup_uitest::pump_events(30);
    };

    QStringList violations;
    QMetaObject::invokeMethod(ctrl, "loadDemoSampleData", Qt::DirectConnection);
    QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
    sync_all();

    QQuickWindow* ovWin = qobject_cast<QQuickWindow*>(librelinkup::find_overlay_window());
    if (!ovWin) {
        return QStringLiteral("FAIL: librelinkupOverlayWindow missing");
    }

    auto verify_overlay_no_taskbar_flags = [&violations](QQuickWindow* w, const QString& phase) {
        const Qt::WindowFlags fl = w->flags();
        if ((fl & Qt::Tool) != Qt::Tool ||
            (fl & Qt::FramelessWindowHint) != Qt::FramelessWindowHint ||
            (fl & Qt::WindowStaysOnTopHint) != Qt::WindowStaysOnTopHint ||
            (fl & Qt::BypassWindowManagerHint) != Qt::BypassWindowManagerHint) {
            violations.append(
                QStringLiteral("[%1] OverlayWidget missing taskbar-exclusion window flags (got 0x%2)")
                    .arg(phase)
                    .arg(static_cast<qulonglong>(fl), 0, 16)
            );
        }
        if (w->transientParent() != nullptr) {
            violations.append(QStringLiteral("[%1] OverlayWidget transientParent must be nullptr").arg(phase));
        }
    };

    // 1. Verify Qt window flags & transientParent guard across visible -> hidden -> restored transitions
    verify_overlay_no_taskbar_flags(ovWin, QStringLiteral("initial-visible"));
    ovWin->setTransientParent(mainWin);
    librelinkup_uitest::pump_events(15);
    if (ovWin->transientParent() != nullptr) {
        violations.append(QStringLiteral("OverlayWidget transientParentChanged hook failed to clear transientParent"));
    }

    QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, false));
    sync_all();
    verify_overlay_no_taskbar_flags(ovWin, QStringLiteral("hidden"));

    QMetaObject::invokeMethod(settingsCtrl, "updateOverlayVisible", Qt::DirectConnection, Q_ARG(bool, true));
    sync_all();
    verify_overlay_no_taskbar_flags(ovWin, QStringLiteral("restored-visible"));

    // 2. Verify external tooltip child window flags prevent any taskbar entry on button hover
    if (QQuickWindow* tipWin = ovWin->findChild<QQuickWindow*>(QStringLiteral("librelinkupOverlayTooltipWindow"))) {
        const Qt::WindowFlags tfl = tipWin->flags();
        if ((tfl & Qt::ToolTip) != Qt::ToolTip ||
            (tfl & Qt::WindowDoesNotAcceptFocus) != Qt::WindowDoesNotAcceptFocus ||
            (tfl & Qt::BypassWindowManagerHint) != Qt::BypassWindowManagerHint ||
            tipWin->transientParent() != ovWin) {
            violations.append(QStringLiteral("librelinkupOverlayTooltipWindow missing non-activating popup/taskbar-exclusion flags"));
        }
    } else {
        violations.append(QStringLiteral("Missing librelinkupOverlayTooltipWindow"));
    }

    // 3. Verify MainWindow minimize-to-tray hides window & clears WindowMinimized state so no minimized taskbar icon lingers
    mainWin->show();
    librelinkup_uitest::pump_events(30);
    librelinkup::hide_main_window_to_tray();
    librelinkup_uitest::pump_events(30);
    if (mainWin->isVisible() || (mainWin->windowStates() & Qt::WindowMinimized)) {
        violations.append(QStringLiteral("hide_main_window_to_tray must hide MainWindow and clear Qt::WindowMinimized"));
    }

    // 4. Evaluate production KWin resident JS in QJSEngine to verify strict KDE Plasma Task Manager exclusion:
    //    - Wayland empty-caption windowAdded race (0-frame skipTaskbar=true before set_title arrives)
    //    - Tamper resistance on skipTaskbarChanged / skipPagerChanged / skipSwitcherChanged / minimizedChanged
    //    - Tooltip/popup safety during empty-caption windowAdded
    //    - MainWindow skipTaskbar=false when shown vs skipTaskbar=true when minimized
    {
        QJSEngine js;
        const QString script = librelinkup_uitest::kwin_mock_preamble_js()
            + librelinkup::build_kwin_resident_script_js(
                QStringLiteral("io.github.russellmilliner.LibreLinkUpDesktop"),
                2207, 131, 276, 88,
                librelinkup::kwin_dbus_interface_name()
            )
            + QStringLiteral(
                "\n(function() {\n"
                "  var errs = [];\n"
                "  // A. Empty-caption Wayland surface creation (the exact hide->restore race on kwin_wayland)\n"
                "  var ov = makeWindow({ id: '{ov-race}', caption: '', x: 1142, y: 676, width: 276, height: 88 });\n"
                "  workspace.stackingOrder = [ov];\n"
                "  workspace.windowAdded.emit(ov);\n"
                "  if (!ov.skipTaskbar || !ov.skipPager || !ov.skipSwitcher || !ov.keepAbove || !ov.noBorder) {\n"
                "    errs.push('Empty-caption overlay failed immediate skipTaskbar/skipPager/skipSwitcher enforcement');\n"
                "  }\n"
                "  // B. Caption arrives ~1ms later -> verify onAllDesktops + tamper-proof signal hooks\n"
                "  ov.caption = 'LibreLinkUp Rust Desktop Overlay — LibreLinkUp Rust Desktop';\n"
                "  ov.captionChanged.emit();\n"
                "  if (!ov.skipTaskbar || !ov.onAllDesktops) {\n"
                "    errs.push('Captioned overlay missing skipTaskbar or onAllDesktops');\n"
                "  }\n"
                "  ov.skipTaskbar = false; ov.skipTaskbarChanged.emit();\n"
                "  ov.skipPager = false; ov.skipPagerChanged.emit();\n"
                "  ov.skipSwitcher = false; ov.skipSwitcherChanged.emit();\n"
                "  ov.minimized = true; ov.minimizedChanged.emit();\n"
                "  if (!ov.skipTaskbar || !ov.skipPager || !ov.skipSwitcher || ov.minimized) {\n"
                "    errs.push('Overlay tamper hooks failed to re-enforce skipTaskbar/skipPager/skipSwitcher/unminimized');\n"
                "  }\n"
                "  // C. SingleDesktop mode keeps skipTaskbar=true while toggling onAllDesktops=false\n"
                "  ov.caption = 'LibreLinkUp Rust Desktop Overlay [SingleDesktop]';\n"
                "  ov.captionChanged.emit();\n"
                "  if (!ov.skipTaskbar || ov.onAllDesktops !== false) {\n"
                "    errs.push('SingleDesktop overlay lost skipTaskbar or failed to set onAllDesktops=false');\n"
                "  }\n"
                "  // D. Tooltip/popup window with empty caption must NOT be treated as the 276x88 overlay\n"
                "  var tip = makeWindow({ id: '{tip-1}', caption: '', popupWindow: true, transient: true, x: 2250, y: 225, width: 240, height: 80 });\n"
                "  workspace.windowAdded.emit(tip);\n"
                "  if (tip.frameGeometry.x !== 2250 || tip.frameGeometry.y !== 225) {\n"
                "    errs.push('Tooltip/popup window geometry was erroneously overwritten by overlay rule');\n"
                "  }\n"
                "  // E. MainWindow shows in Task Manager when open, hides from Task Manager when minimized\n"
                "  var mw = makeWindow({ id: '{main-1}', caption: 'LibreLinkUp Rust Desktop v0.5.12 — KDE Plasma 6', x: 518, y: 230, width: 1175, height: 865, minimized: false });\n"
                "  workspace.stackingOrder.push(mw);\n"
                "  workspace.windowAdded.emit(mw);\n"
                "  if (mw.skipTaskbar !== false) {\n"
                "    errs.push('Visible MainWindow should have skipTaskbar=false');\n"
                "  }\n"
                "  mw.minimized = true;\n"
                "  mw.minimizedChanged.emit();\n"
                "  if (!mw.skipTaskbar || !mw.skipPager || !mw.skipSwitcher) {\n"
                "    errs.push('Minimized MainWindow failed to enforce skipTaskbar=true');\n"
                "  }\n"
                "  return errs.join('\\n');\n"
                "})()\n"
            );
        const QJSValue res = js.evaluate(script);
        if (res.isError()) {
            violations.append(QStringLiteral("KWin JS evaluation error: %1").arg(res.toString()));
        } else if (!res.toString().isEmpty()) {
            violations.append(res.toString());
        }
    }

    return violations.isEmpty() ? QStringLiteral("OK") : violations.join(QStringLiteral("\n"));
}
