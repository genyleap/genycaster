#include "desktop_background.hpp"
#include "notification_badge_icon.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QApplicationStateChangeEvent>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QMetaObject>
#include <QShortcut>
#include <QSystemTrayIcon>
#include <QTimer>

namespace genycaster::ui {
DesktopBackgroundController::DesktopBackgroundController(QApplication& application,
                                                         QWindow& window, bool externalTray)
    : m_application(application), m_window(&window),
      m_menu(std::make_unique<QMenu>()),
      m_tray(std::make_unique<QSystemTrayIcon>(QGuiApplication::windowIcon())),
      m_externalTray(externalTray),
      m_quitShortcut(new QShortcut(QKeySequence::Quit, &window))
{
    QApplication::setQuitOnLastWindowClosed(false);
    // Application filter also sees native Quit and application activation.
    // Only the main window's Close event is intercepted.
    m_application.installEventFilter(this);
    m_openAction = m_menu->addAction(QString{});
    connect(m_openAction, &QAction::triggered, this, &DesktopBackgroundController::showMainWindow);
    m_menu->addSeparator();
    m_quitAction = m_menu->addAction(QString{});
    retranslate();
    connect(m_quitAction, &QAction::triggered, this, [this]{
        if(m_trayQuitHandler)m_trayQuitHandler();
        quitApplication();
    });
    m_trayBaseIcon=QGuiApplication::windowIcon();
    m_tray->setToolTip(QStringLiteral("Genycaster"));
    m_tray->setContextMenu(m_menu.get());
    connect(m_tray.get(), &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            showMainWindow();
    });
    connect(m_tray.get(), &QSystemTrayIcon::messageClicked, this, [this] {
        showMainWindow();
        auto activation = std::move(m_notificationActivation);
        if (activation) activation();
    });
    // show() also allows Qt to register if a tray becomes available later.
    if(!m_externalTray)m_tray->show();
    if (m_quitShortcut->keys().isEmpty())
        m_quitShortcut->setKey(QKeySequence{Qt::CTRL | Qt::Key_Q});
    m_quitShortcut->setContext(Qt::ApplicationShortcut);
    connect(m_quitShortcut.data(), &QShortcut::activated,
            this, &DesktopBackgroundController::quitApplication);
    connect(&application, &QCoreApplication::aboutToQuit, this, [this] {
        m_quitting = true;
        m_shutdownStarted = true;
        m_tray->hide();
    });

}

DesktopBackgroundController::~DesktopBackgroundController()
{
    m_application.removeEventFilter(this);
    delete m_quitShortcut.data();
    m_tray->hide();
    m_tray->setContextMenu(nullptr);
}

void DesktopBackgroundController::showMainWindow()
{
    if (!m_window || m_quitting) return;
    m_closeQueued = false;
    if (m_window->visibility() == QWindow::Hidden ||
        m_window->visibility() == QWindow::Minimized) {
        const auto restore=m_restoreVisibility;
        if(restore==QWindow::Maximized)m_window->showMaximized();
        else if(restore==QWindow::FullScreen)m_window->showFullScreen();
        else m_window->showNormal();
    }
    m_window->raise();
    m_window->requestActivate();
}

bool DesktopBackgroundController::notificationAvailable() const
{
    return QSystemTrayIcon::isSystemTrayAvailable() && QSystemTrayIcon::supportsMessages();
}

bool DesktopBackgroundController::presentSessionNotification(const QString& title,const QString& message,
    const QIcon& icon,std::function<void()> activate)
{
    if(m_quitting||m_externalTray||!notificationAvailable())return false;
    m_notificationActivation=std::move(activate);
    if(icon.isNull())m_tray->showMessage(title,message,QSystemTrayIcon::NoIcon,5000);
    else m_tray->showMessage(title,message,icon,5000);
    return true; // Qt reports an attempt, not confirmed OS presentation.
}

void DesktopBackgroundController::setExternalTray(bool owned)
{
    if(m_externalTray==owned||m_quitting)return;
    m_externalTray=owned;
    m_tray->setVisible(!owned);
}

void DesktopBackgroundController::setUnreadCount(int count)
{
    count=std::clamp(count,0,100);
    if(m_unreadCount==count)return;
    m_unreadCount=count;
    m_application.setBadgeNumber(count);
    m_tray->setIcon(notificationBadgeIcon(m_trayBaseIcon,count));
}

void DesktopBackgroundController::observeNotificationActivity(
    qulonglong accountEpoch, qlonglong latestUnreadAt, bool enabled, std::function<void()> activate)
{
    if (accountEpoch != m_notificationAccountEpoch) {
        m_notificationAccountEpoch = accountEpoch;
        m_notificationBaselineKnown = false;
        m_latestNotificationAt = 0;
        m_notificationActivation = {};
    }
    if (!enabled) m_notificationActivation = {};
    if (!m_notificationBaselineKnown) {
        m_notificationBaselineKnown = true;
        m_latestNotificationAt = latestUnreadAt;
        return; // Do not alert for an old inbox on startup/account switch.
    }
    if (latestUnreadAt <= m_latestNotificationAt) return;
    m_latestNotificationAt = latestUnreadAt;
    if (!enabled || m_externalTray || !notificationAvailable() || !m_window || m_quitting) return;
    if (m_window->isVisible() && m_window->visibility() != QWindow::Minimized && m_window->isActive()) return;
    m_notificationActivation = std::move(activate);
    // Privacy-first fallback: never expose account, actor, cast or text.
    m_tray->showMessage(QStringLiteral("Genycaster"),
        qtTrId("genycaster.notifications.desktop_activity"), QSystemTrayIcon::Information);
}

void DesktopBackgroundController::quitApplication()
{
    // Qt owns the final shutdown/worker teardown, including update restarts.
    QCoreApplication::quit();
}

void DesktopBackgroundController::retranslate()
{
    const auto open = qtTrId("genycaster.desktop.open");
    const auto quit = qtTrId("genycaster.desktop.quit");
    m_openAction->setText(open == QStringLiteral("genycaster.desktop.open")
                         ? QStringLiteral("Open Genycaster") : open);
    m_quitAction->setText(quit == QStringLiteral("genycaster.desktop.quit")
                         ? QStringLiteral("Quit Genycaster") : quit);
}

bool DesktopBackgroundController::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::LanguageChange && watched == m_menu.get() &&
        m_openAction && m_quitAction)
        retranslate();
    // Native app reopen can be delivered even when the application is
    // already active (e.g. Finder/Dock activation with no visible window).
#if defined(Q_OS_MACOS)
    if (watched == &m_application && event->type() == QEvent::ApplicationStateChange
        && static_cast<QApplicationStateChangeEvent*>(event)->applicationState()==Qt::ApplicationActive) {
        if(m_window&&!m_window->isVisible()&&!m_closeQueued&&!m_quitting)
            QTimer::singleShot(0,this,[this]{
                if(m_window&&!m_window->isVisible()&&!m_closeQueued&&!m_quitting)showMainWindow();
            });
    }
#endif
    if (watched == &m_application && event->type() == QEvent::Quit) {
        m_quitting = true;
        // If another window rejects a quit request, do not permanently
        // disable close-to-background for subsequent user actions.
        QTimer::singleShot(0, this, [this] { if (!m_shutdownStarted) m_quitting = false; });
        return false;
    }
    if (watched != m_window || event->type() != QEvent::Close || m_quitting)
        return false;
#ifndef QT_NO_SESSIONMANAGER
    if (m_application.isSavingSession()) return false;
#endif
    event->ignore();
    if (!m_closeQueued) {
        m_closeQueued = true;
        if (m_window->visibility() != QWindow::Minimized &&
            m_window->visibility() != QWindow::Hidden)
            m_restoreVisibility = m_window->visibility();
        // Do not hide synchronously from a native Cocoa close event (GenyDL
        // established this reentrancy boundary). No tray: retain a reachable
        // taskbar/window-manager entry instead of stranding a hidden process.
        QMetaObject::invokeMethod(this, [this] {
            if (!m_closeQueued || m_quitting || !m_window) return;
            m_closeQueued = false;
            if (QSystemTrayIcon::isSystemTrayAvailable())
                m_window->hide();
            else
                m_window->showMinimized();
        }, Qt::QueuedConnection);
    }
    return true;
}
}
