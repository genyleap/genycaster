// Independent desktop-session receiver. Never loads QML, account cookies or social clients.
// Linux uses Qt Core/DBus; macOS/Windows use a windowless Qt Widgets tray adapter.
#include "desktop_session_state.hpp"
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#else
#include <QApplication>
#include <QSystemTrayIcon>
#include <QIcon>
#include <QStyle>
#endif
#include <QFileSystemWatcher>
#include <QTextStream>
#include <QSslSocket>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QTimer>
#include <algorithm>

namespace genycaster::push {
namespace {
#if defined(Q_OS_LINUX)
constexpr auto service="org.freedesktop.Notifications";
constexpr auto objectPath="/org/freedesktop/Notifications";
constexpr auto interfaceName="org.freedesktop.Notifications";
#endif

// Explicit operator diagnostics: never read a binding, create a subscription,
// use the network, or write an activation receipt. A successful local display
// request is not evidence that the OS rendered a banner.
int diagnostics(bool display)
{
    const bool storage=!session::directory().isEmpty();
    const bool tls=QSslSocket::supportsSsl();
#if defined(Q_OS_LINUX)
    const auto bus=QDBusConnection::sessionBus();
    QDBusInterface notifications(QString::fromLatin1(service),QString::fromLatin1(objectPath),
        QString::fromLatin1(interfaceName),bus);
    notifications.setTimeout(3000);
    const bool presentation=bus.isConnected()&&notifications.isValid();
#else
    const bool presentation=QSystemTrayIcon::isSystemTrayAvailable()&&QSystemTrayIcon::supportsMessages();
#endif
    const QJsonObject result{{QStringLiteral("privateStorage"),storage},
        {QStringLiteral("tls"),tls},{QStringLiteral("localPresentationAvailable"),presentation},
        {QStringLiteral("mode"),display?QStringLiteral("local-notification-test"):QStringLiteral("check")}};
    QTextStream out(stdout);
    out<<QJsonDocument(result).toJson(QJsonDocument::Compact)<<Qt::endl;
    if(!display)return storage&&tls&&presentation?0:2;
    if(!presentation)return 2;
#if defined(Q_OS_LINUX)
    const auto reply=notifications.call(QStringLiteral("Notify"),QStringLiteral("Genycaster"),
        uint(0),QStringLiteral("genycaster"),QStringLiteral("Genycaster"),
        QStringLiteral("Local notification test — no server connection."),QStringList{},
        QVariantMap{},5000);
    const bool accepted=reply.type()==QDBusMessage::ReplyMessage&&!reply.arguments().isEmpty()
        &&reply.arguments().first().toUInt()!=0;
    out<<(accepted?"display-request-accepted":"display-request-failed")<<Qt::endl;
    return accepted?0:3;
#else
    QSystemTrayIcon tray(QIcon(QStringLiteral(":/notify/genycaster.png")));
    if(tray.icon().isNull())tray.setIcon(QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation));
    tray.setToolTip(QStringLiteral("Genycaster local notification test"));
    tray.show();
    QTimer::singleShot(750,&tray,[&tray]{
        tray.showMessage(QStringLiteral("Genycaster"),QStringLiteral("Local notification test — no server connection."),
            QSystemTrayIcon::Information,5000);
    });
    QTimer::singleShot(12000,QCoreApplication::instance(),&QCoreApplication::quit);
    out<<"display-request-scheduled; verify the banner visually"<<Qt::endl;
    return QCoreApplication::exec();
#endif
}

class SessionReceiver final : public QObject {
    Q_OBJECT
public:
    SessionReceiver()
#if defined(Q_OS_LINUX)
        : m_bus(QDBusConnection::sessionBus()),
          m_notifications(QString::fromLatin1(service),QString::fromLatin1(objectPath),
                          QString::fromLatin1(interfaceName),m_bus)
#endif
    {
#if defined(Q_OS_LINUX)
        m_notifications.setTimeout(3000);
#else
        m_tray.setIcon(QIcon(QStringLiteral(":/notify/genycaster.png")));
        if(m_tray.icon().isNull())m_tray.setIcon(QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation));
        m_tray.setToolTip(QStringLiteral("Genycaster"));
        m_tray.show();
        connect(&m_tray,&QSystemTrayIcon::messageClicked,this,[this]{openReceipt();});
        connect(&m_tray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason){
            if(reason==QSystemTrayIcon::Trigger)openReceipt();
        });
#endif
        m_timer.setSingleShot(true);
        connect(&m_timer,&QTimer::timeout,this,&SessionReceiver::poll);
        connect(&m_watcher,&QFileSystemWatcher::directoryChanged,this,[this]{checkBinding();});
        m_watcher.addPath(session::directory());
#if defined(Q_OS_LINUX)
        m_bus.connect(QString::fromLatin1(service),QString::fromLatin1(objectPath),
            QString::fromLatin1(interfaceName),QStringLiteral("ActionInvoked"),this,SLOT(action(uint,QString)));
        m_bus.connect(QString::fromLatin1(service),QString::fromLatin1(objectPath),
            QString::fromLatin1(interfaceName),QStringLiteral("NotificationClosed"),this,SLOT(closed(uint,uint)));
#endif
        m_binding=session::read(QStringLiteral("binding"));
        QTimer::singleShot(0,this,&SessionReceiver::poll);
    }
#if defined(Q_OS_LINUX)
private slots:
    void action(uint id,const QString& name)
    {
        if(name!=QStringLiteral("default")||id==0||id!=m_notification||!sameBinding()||m_receipt.isEmpty())return;
        openReceipt();
    }
    void closed(uint id,uint)
    {
        if(id==m_notification){m_notification=0;m_receipt={};}
    }
#endif
private:
    void openReceipt()
    {
        if(!sameBinding()||m_receipt.isEmpty())return;
        const auto launcher=m_binding.value(QStringLiteral("launcher")).toString();
        const QFileInfo info(launcher);
        if(!info.isAbsolute()||!info.isExecutable())return;
        if(!session::write(QStringLiteral("activation"),m_receipt))return;
        static_cast<void>(QProcess::startDetached(launcher,{}));
    }
    bool sameBinding() const
    {
        return session::valid(m_binding)&&session::read(QStringLiteral("binding"))==m_binding;
    }
    void closeNotification()
    {
#if defined(Q_OS_LINUX)
        if(m_notification)m_notifications.asyncCall(QStringLiteral("CloseNotification"),m_notification);
        m_notification=0;
#else
        m_tray.hide();
#endif
        m_receipt={};
    }
    void stop()
    {
        m_stopping=true;
        m_timer.stop();
        if(m_reply)m_reply->abort();
        closeNotification();
        QCoreApplication::quit();
    }
    void checkBinding()
    {
        if(m_stopping)return;
        if(!sameBinding()){
            // Retire this process on account/endpoint change. The app starts
            // another receiver after obtaining the lock, or on next refresh.
            stop();
        }
    }
    void schedule(bool fast=false)
    {
        if(m_stopping)return;
        const int delay=fast?1000:std::min(60000,15000*(1<<std::min(2,m_failures)));
        m_timer.start(delay+static_cast<int>(QRandomGenerator::global()->bounded(3000U)));
    }
    void poll()
    {
        if(m_stopping)return;
        if(!sameBinding()){stop();return;}
#if defined(Q_OS_LINUX)
        if(!m_bus.isConnected()){stop();return;}
#else
        if(!QSystemTrayIcon::isSystemTrayAvailable()||!QSystemTrayIcon::supportsMessages()){stop();return;}
#endif
        if(m_reply)return;
        QUrl url(m_binding.value(QStringLiteral("origin")).toString(),QUrl::StrictMode);
        url.setPath(QStringLiteral("/api/v1/cloud/push/session/poll"));
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
        request.setTransferTimeout(10000);
        request.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));
        request.setRawHeader("Authorization","GenycasterSession "+m_binding.value(QStringLiteral("capability")).toString().toLatin1());
        request.setRawHeader("Accept","application/json");
        const QJsonObject body=m_ack.isEmpty()?QJsonObject{}:QJsonObject{{QStringLiteral("ack"),m_ack}};
        auto* reply=m_network.post(request,QJsonDocument(body).toJson(QJsonDocument::Compact));
        m_reply=reply;
        reply->setReadBufferSize(8193);
        connect(reply,&QNetworkReply::readyRead,this,[reply]{
            if(reply->bytesAvailable()>8192)reply->abort();
        });
        connect(reply,&QNetworkReply::finished,this,[this,reply]{
            m_reply=nullptr;
            const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto bytes=reply->isReadable()?reply->read(8193):QByteArray{};
            reply->deleteLater();
            if(m_stopping)return;
            if(!sameBinding()||status==401){stop();return;}
            if(status!=200||bytes.size()>8192){m_failures=std::min(2,m_failures+1);schedule();return;}
            const auto result=QJsonDocument::fromJson(bytes).object();
            const auto binding=m_binding.value(QStringLiteral("id")).toString();
            if(result.value(QStringLiteral("subscriptionId")).toString()!=binding){m_failures=std::min(2,m_failures+1);schedule();return;}
            m_failures=0;m_ack={};
            if(result.value(QStringLiteral("wake")).isNull()){schedule();return;}
            const auto wake=result.value(QStringLiteral("wake")).toObject();
            const auto id=wake.value(QStringLiteral("subscriptionId")).toString();
            const auto event=wake.value(QStringLiteral("eventId")).toString();
            const auto lease=result.value(QStringLiteral("leaseId")).toString();
            if(wake.value(QStringLiteral("version")).toInt()!=2||
                wake.value(QStringLiteral("kind")).toString()!=QStringLiteral("inbox-wake")||
                !eventId(event.toStdString())||!activationAllowed(id.toStdString(),event.toStdString(),binding.toStdString())||
                !subscriptionId(lease.toStdString())){schedule();return;}
            const QJsonObject receipt{{QStringLiteral("subscriptionId"),id},{QStringLiteral("eventId"),event}};
            const QJsonObject ack{{QStringLiteral("eventId"),event},{QStringLiteral("leaseId"),lease}};
            if(session::read(QStringLiteral("last-event"))==receipt){m_ack=ack;schedule(true);return;}
            show(receipt,ack);
        });
    }
    void show(const QJsonObject& receipt,const QJsonObject& ack)
    {
        if(!sameBinding()){stop();return;}
        // The notification daemon can be started after the session agent.
        // An invalid proxy is not a permanent rejection; asyncCall reports errors.

#if defined(Q_OS_LINUX)
        const QStringList actions{QStringLiteral("default"),tr("Open Genycaster")};
        const QVariantMap hints{{QStringLiteral("desktop-entry"),QStringLiteral("genycaster")}};
        auto* watcher=new QDBusPendingCallWatcher(m_notifications.asyncCall(
            QStringLiteral("Notify"),QStringLiteral("Genycaster"),m_notification,
            QStringLiteral("genycaster"),QStringLiteral("Genycaster"),tr("You have new activity."),
            actions,hints,static_cast<int>(-1)),this);
        connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher,receipt,ack]{
            const QDBusPendingReply<uint> response=*watcher;
            watcher->deleteLater();
            if(response.isError()||response.value()==0){m_failures=std::min(2,m_failures+1);schedule();return;}
            m_notification=response.value();
            if(!sameBinding()){stop();return;}
            m_receipt=receipt;
            // Acknowledge only after the desktop service accepts the alert.
            // A failed deduplication write must not hide an undelivered event.
            if(session::write(QStringLiteral("last-event"),receipt))m_ack=ack;
            schedule(true);
        });
#else
        // The Qt tray API does not report OS acceptance or user visibility.
        // Settle only as a best-effort local presentation attempt.
        m_receipt=receipt;
        m_tray.showMessage(QStringLiteral("Genycaster"),tr("You have new activity."),
            QSystemTrayIcon::Information,5000);
        if(session::write(QStringLiteral("last-event"),receipt))m_ack=ack;
        schedule(true);
#endif
    }
#if defined(Q_OS_LINUX)
    QDBusConnection m_bus;
    QDBusInterface m_notifications;
    uint m_notification{};
#else
    QSystemTrayIcon m_tray;
#endif
    QFileSystemWatcher m_watcher;
    QNetworkAccessManager m_network;
    QTimer m_timer;
    QNetworkReply* m_reply{};
    QJsonObject m_binding,m_ack,m_receipt;
    int m_failures{};
    bool m_stopping{};
};
} // namespace
} // namespace genycaster::push

int main(int argc,char** argv)
{
#if defined(Q_OS_LINUX)
    QCoreApplication application(argc,argv);
#else
    QApplication application(argc,argv);
    application.setQuitOnLastWindowClosed(false);
#endif
    QCoreApplication::setApplicationName(QStringLiteral("GenycasterNotify"));
    const auto arguments=QCoreApplication::arguments();
    if(arguments.size()==2&&arguments.at(1)==QStringLiteral("--check"))
        return genycaster::push::diagnostics(false);
    if(arguments.size()==2&&arguments.at(1)==QStringLiteral("--test-notification"))
        return genycaster::push::diagnostics(true);
    if(arguments.size()!=1)return 64;
    const auto lockPath=genycaster::push::session::path(QStringLiteral("receiver.lock"));
    if(lockPath.isEmpty())return 1;
#if defined(Q_OS_LINUX)
    if(!QDBusConnection::sessionBus().isConnected())return 1;
#else
    if(!QSystemTrayIcon::isSystemTrayAvailable()||!QSystemTrayIcon::supportsMessages())return 1;
#endif
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    if(!lock.tryLock(3000))return 0;
    if(!genycaster::push::session::valid(genycaster::push::session::read(QStringLiteral("binding"))))return 0;
    genycaster::push::SessionReceiver receiver;
    return application.exec();
}
#include "desktop_session_receiver.moc"
