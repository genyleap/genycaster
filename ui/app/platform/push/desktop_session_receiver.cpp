// Independent desktop-session receiver. Never loads QML, account cookies or social clients.
// Linux uses D-Bus, macOS uses UserNotifications, Windows uses the tray adapter.
#include "desktop_session_state.hpp"
#include "desktop_session_receiver.hpp"
#if defined(Q_OS_MACOS)
#include "macos_receiver_activation.hpp"
#include "macos_receiver_notifications.hpp"
#include <QTemporaryFile>
#include <QPointer>
#endif
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QTemporaryFile>
#else
#include <QApplication>
#include <QSystemTrayIcon>
#include <QIcon>
#include <QStyle>
#include <QMenu>
#include <QAction>
#include <QImageReader>
#include <QBuffer>
#include <QPixmap>
#include "../notification_badge_icon.hpp"
#endif
#include <QFileSystemWatcher>
#include <QDateTime>
#include <QLocale>
#include <QTextStream>
#include <QSslSocket>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#if defined(Q_OS_MACOS)
#include <QProcessEnvironment>
#endif
#include <QRandomGenerator>
#include <QTimer>
#include <algorithm>
#include <memory>

namespace genycaster::push {
namespace {
#if defined(Q_OS_LINUX)
constexpr auto service="org.freedesktop.Notifications";
constexpr auto objectPath="/org/freedesktop/Notifications";
constexpr auto interfaceName="org.freedesktop.Notifications";
#endif

// This public catalog contains no credentials or account data. Read the
// selected language on demand so a running headless receiver follows changes.
[[nodiscard]] QString notificationText(const QString& key)
{
    static const auto catalogs=[] {
        QFile file(QStringLiteral(":/notify/notification_catalog.json"));
        return file.open(QIODevice::ReadOnly)&&file.size()<=65536
            ?QJsonDocument::fromJson(file.readAll()).object():QJsonObject{};
    }();
    auto tag=session::read(QStringLiteral("locale")).value(QStringLiteral("language")).toString(QStringLiteral("en"));
    if(tag==QStringLiteral("system"))tag=QLocale::system().name().section(QLatin1Char('_'),0,0);
    const auto values=catalogs.value(tag).toObject();
    return values.value(key).toString(catalogs.value(QStringLiteral("en")).toObject().value(key).toString());
}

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
#elif defined(Q_OS_MACOS)
    const bool presentation=installMacReceiverNotifications({});
#else
    const bool presentation=QSystemTrayIcon::isSystemTrayAvailable()&&QSystemTrayIcon::supportsMessages();
#endif
    QJsonObject result{{QStringLiteral("privateStorage"),storage},
        {QStringLiteral("tls"),tls},{QStringLiteral("localPresentationAvailable"),presentation},
        {QStringLiteral("mode"),display?QStringLiteral("local-notification-test"):QStringLiteral("check")}};
#if defined(Q_OS_MACOS)
    result.insert(QStringLiteral("dockHidden"),macReceiverDockHidden());
#endif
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
#elif defined(Q_OS_MACOS)
    // Explicit test is allowed to ask for OS authorization. No account data.
    QTimer::singleShot(0,QCoreApplication::instance(),[]{
        const QJsonObject receipt{{QStringLiteral("eventId"),QStringLiteral("local-test")}};
        showMacReceiverNotification(receipt,QStringLiteral("Genycaster"),
            QStringLiteral("Local notification test — no server connection."),{},
            []{return true;},[](bool accepted){
                QTextStream(stdout)<<(accepted?"display-request-accepted":"display-request-failed")<<Qt::endl;
                QCoreApplication::exit(accepted?0:3);
            });
    });
    QTimer::singleShot(30000,QCoreApplication::instance(),[]{QCoreApplication::exit(3);});
    const int status=QCoreApplication::exec();
    removeMacReceiverNotifications();
    return status;
#else
    QSystemTrayIcon tray(QIcon(QStringLiteral(":/notify/genycaster.png")));
    if(tray.icon().isNull())tray.setIcon(QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation));
    tray.setToolTip(QStringLiteral("Genycaster local notification test"));
    tray.show();
    QTimer::singleShot(750,&tray,[&tray]{
        tray.showMessage(QStringLiteral("Genycaster"),QStringLiteral("Local notification test — no server connection."),
            QSystemTrayIcon::NoIcon,5000);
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
#endif
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        // Crash leftovers are private to this receiver directory; never
        // retain preview raster files longer than the companion lifetime.
        const QDir directory(session::directory());
        if(!session::directory().isEmpty())
            for(const auto& name:directory.entryList({QStringLiteral("preview-avatar-*.png"),QStringLiteral("preview-avatar-*.jpg")},QDir::Files))
                session::remove(name);
#endif
#if !defined(Q_OS_LINUX)
        m_trayBaseIcon=QIcon(QStringLiteral(":/notify/genycaster.png"));
        if(m_trayBaseIcon.isNull())m_trayBaseIcon=QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation);
        m_tray.setIcon(m_trayBaseIcon);
        m_openAction=m_menu.addAction(notificationText(QStringLiteral("open")));
        connect(m_openAction,&QAction::triggered,this,[this]{openApplication();});
        m_quitAction=m_menu.addAction(notificationText(QStringLiteral("quit")));
        connect(m_quitAction,&QAction::triggered,this,[this]{
            const auto presence=mainPresence();
            const auto id=m_binding.value(QStringLiteral("id"));
            if(!sameBinding()||!session::write(QStringLiteral("suspended"),
                QJsonObject{{QStringLiteral("subscriptionId"),id}}))return;
            if(!presence.isEmpty())static_cast<void>(session::write(QStringLiteral("quit-request"),QJsonObject{
                {QStringLiteral("subscriptionId"),presence.value(QStringLiteral("subscriptionId"))},
                {QStringLiteral("pid"),presence.value(QStringLiteral("pid"))},
                {QStringLiteral("nonce"),presence.value(QStringLiteral("nonce"))},
                {QStringLiteral("issuedAt"),QDateTime::currentMSecsSinceEpoch()}}));
            stop();
        });
        m_tray.setContextMenu(&m_menu);
        m_tray.setToolTip(QStringLiteral("Genycaster"));
        m_tray.show();
        connect(&m_tray,&QSystemTrayIcon::messageClicked,this,[this]{openReceipt();});
        connect(&m_tray,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason){
            if(reason==QSystemTrayIcon::Trigger||reason==QSystemTrayIcon::DoubleClick)openApplication();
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
#if defined(Q_OS_MACOS)
        m_macPreviewPolicy=session::read(QStringLiteral("preview"));
        m_macNotificationAvailable=installMacReceiverNotifications([this](const QJsonObject& receipt){
            const auto id=receipt.value(QStringLiteral("subscriptionId")).toString();
            const auto event=receipt.value(QStringLiteral("eventId")).toString();
            if(!sameBinding()||!eventId(event.toStdString())||
                !activationAllowed(id.toStdString(),event.toStdString(),
                    m_binding.value(QStringLiteral("id")).toString().toStdString()))return;
            // The user may click any retained notification, not merely the last.
            m_receipt=receipt;
            openReceipt();
        });
#endif
        refreshLocalBadge();
        QTimer::singleShot(0,this,&SessionReceiver::poll);
#if defined(Q_OS_MACOS)
        // Install after AppKit/Qt startup. A reopen sent to the shared app
        // bundle's accessory process must launch the actual GUI instead.
        QTimer::singleShot(0,this,[this]{
            installMacReceiverReopen([this]{
                QTimer::singleShot(0,this,[this]{openApplication();});
            });
        });
#endif
    }
    ~SessionReceiver() override
    {
#if defined(Q_OS_MACOS)
        removeMacReceiverNotifications();
        removeMacReceiverReopen();
#endif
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
        if(id==m_notification){m_notification=0;m_receipt={};m_avatarFile.reset();m_previewShown={};}
    }
#endif
private:
    void openApplication()
    {
        if(m_stopping||suspended()||!sameBinding())return;
        const auto launcher=m_binding.value(QStringLiteral("launcher")).toString();
        const QFileInfo info(launcher);
        if(!info.isAbsolute()||!info.isExecutable())return;
#if defined(Q_OS_MACOS)
        // Accessory policy is process-local. Never pass the receiver's Qt
        // foreground-transform override to the real GUI on cold activation.
        QProcess process;
        auto environment=QProcessEnvironment::systemEnvironment();
        environment.remove(QStringLiteral("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM"));
        process.setProcessEnvironment(environment);
        process.setProgram(launcher);
        static_cast<void>(process.startDetached());
#else
        static_cast<void>(QProcess::startDetached(launcher,{}));
#endif
    }
    void openReceipt()
    {
        if(!sameBinding()||m_receipt.isEmpty())return;
        if(!session::write(QStringLiteral("activation"),m_receipt))return;
        openApplication();
    }
    bool sameBinding() const
    {
        return session::valid(m_binding)&&session::read(QStringLiteral("binding"))==m_binding;
    }
    bool suspended() const
    {
        return session::read(QStringLiteral("suspended")).value(QStringLiteral("subscriptionId"))==m_binding.value(QStringLiteral("id"));
    }
    void closeNotification()
    {
#if defined(Q_OS_LINUX)
        if(m_notification)m_notifications.asyncCall(QStringLiteral("CloseNotification"),m_notification);
        m_notification=0;
        m_avatarFile.reset();m_previewShown={};
#else
        m_tray.hide();
#endif
        m_receipt={};
    }
    void stop()
    {
        if(m_stopping)return;
        m_stopping=true;
        m_timer.stop();
        if(m_reply)m_reply->abort();
        closeNotification();
#if defined(Q_OS_MACOS)
        // Allow the OS history cleanup to finish on sign-out/disable. Never
        // clear the shared bundle's unrelated remote APNs notifications.
        clearMacReceiverNotifications({},[]{QCoreApplication::quit();});
        QTimer::singleShot(2000,QCoreApplication::instance(),&QCoreApplication::quit);
#else
        QCoreApplication::quit();
#endif
    }
    void applyBadge(const QJsonObject& badge)
    {
        const auto id=m_binding.value(QStringLiteral("id")).toString();
        if(!session::validBadge(badge,id,QDateTime::currentMSecsSinceEpoch())||
           (!m_badge.isEmpty()&&!session::newerBadge(badge,m_badge)))return;
        m_badge=badge;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        const int count=badge.value(QStringLiteral("count")).toInt();
        if(m_badgeCount==count)return;
        m_badgeCount=count;
        m_tray.setIcon(genycaster::ui::notificationBadgeIcon(m_trayBaseIcon,m_badgeCount));
        refreshTrayText();
#endif
    }
    void receiveBadge(QJsonObject badge)
    {
        const auto id=m_binding.value(QStringLiteral("id")).toString();
        badge.insert(QStringLiteral("subscriptionId"),id);
        if(!session::validBadge(badge,id,QDateTime::currentMSecsSinceEpoch()))return;
        const auto prior=session::read(QStringLiteral("receiver-badge"));
        if(!session::validBadge(prior,id,QDateTime::currentMSecsSinceEpoch())||session::newerBadge(badge,prior))
            static_cast<void>(session::write(QStringLiteral("receiver-badge"),badge));
        refreshLocalBadge();
    }
    [[nodiscard]] QJsonObject mainPresence() const
    {
        const auto state=session::read(QStringLiteral("badge"));
        if(!sameBinding()||state.value(QStringLiteral("subscriptionId"))!=m_binding.value(QStringLiteral("id"))||
           !session::processAlive(state.value(QStringLiteral("pid")).toInteger(-1))||
           !proofSecret(state.value(QStringLiteral("nonce")).toString().toStdString()))return {};
        return state;
    }
#if !defined(Q_OS_LINUX)
    void refreshTrayText()
    {
        m_openAction->setText(notificationText(QStringLiteral("open")));
        m_quitAction->setText(notificationText(QStringLiteral("quit")));
        m_tray.setToolTip(m_badgeCount?notificationText(QStringLiteral("unread")).arg(m_badgeCount):QStringLiteral("Genycaster"));
    }
#endif
    void refreshLocalBadge()
    {
        applyBadge(session::read(QStringLiteral("badge")));
        applyBadge(session::read(QStringLiteral("receiver-badge")));
    }
    [[nodiscard]] QString activityMessage(const QString& category) const
    {
        return notificationText(category.isEmpty()?QStringLiteral("title"):category);
    }
    void checkBinding()
    {
        if(m_stopping)return;
        if(!sameBinding()||suspended()){
            // Retire this process on account/endpoint change. The app starts
            // another receiver after obtaining the lock, or on next refresh.
            stop();
        }else{
#if defined(Q_OS_LINUX)
            if(m_notification&&m_previewShown!=session::read(QStringLiteral("preview"))&&!m_previewShown.isEmpty()){
                m_notifications.asyncCall(QStringLiteral("CloseNotification"),m_notification);
                m_notification=0;m_previewShown={};m_avatarFile.reset();
            }
#elif defined(Q_OS_MACOS)
            const auto policy=session::read(QStringLiteral("preview"));
            if(policy!=m_macPreviewPolicy){
                m_macPreviewPolicy=policy;
                clearMacReceiverNotifications();
            }
#endif
#if !defined(Q_OS_LINUX)
            refreshTrayText();
#endif
            refreshLocalBadge();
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
        if(!sameBinding()||suspended()){stop();return;}
#if defined(Q_OS_LINUX)
        if(!m_bus.isConnected()){stop();return;}
#elif defined(Q_OS_MACOS)
        if(!m_macNotificationAvailable){
            qWarning("Genycaster: native notification delegate unavailable");
            m_failures=2;schedule();return;
        }
        if(m_macPresenting)return;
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
        QJsonObject body=m_ack.isEmpty()?QJsonObject{}:QJsonObject{{QStringLiteral("ack"),m_ack}};
        const auto preview=session::read(QStringLiteral("preview"));
        const auto capability=preview.value(QStringLiteral("capability")).toString();
        if(preview.value(QStringLiteral("id"))==m_binding.value(QStringLiteral("id"))&&proofSecret(capability.toStdString()))
            body.insert(QStringLiteral("previewCapability"),capability);
        auto* reply=m_network.post(request,QJsonDocument(body).toJson(QJsonDocument::Compact));
        m_reply=reply;
        reply->setReadBufferSize(40961);
        connect(reply,&QNetworkReply::readyRead,this,[reply]{
            if(reply->bytesAvailable()>40960)reply->abort();
        });
        connect(reply,&QNetworkReply::finished,this,[this,reply,preview]{
            m_reply=nullptr;
            const auto status=reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto bytes=reply->isReadable()?reply->read(40961):QByteArray{};
            reply->deleteLater();
            if(m_stopping)return;
            if(!sameBinding()||suspended()||status==401){stop();return;}
            if(status!=200||bytes.size()>40960){m_failures=std::min(2,m_failures+1);schedule();return;}
            const auto result=QJsonDocument::fromJson(bytes).object();
            const auto binding=m_binding.value(QStringLiteral("id")).toString();
            if(result.value(QStringLiteral("subscriptionId")).toString()!=binding){m_failures=std::min(2,m_failures+1);schedule();return;}
            m_failures=0;m_ack={};
            receiveBadge(result.value(QStringLiteral("badge")).toObject());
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
            QString title=notificationText(QStringLiteral("title"));
            QString message=notificationText(QStringLiteral("activity"));
            QJsonObject avatar;
            if(!preview.isEmpty()&&preview==session::read(QStringLiteral("preview"))){
                const auto detail=result.value(QStringLiteral("preview")).toObject();
                avatar=detail.value(QStringLiteral("avatar")).toObject();
                const auto localized=activityMessage(detail.value(QStringLiteral("category")).toString());
                if(!localized.isEmpty())title=localized;
                const auto actor=detail.value(QStringLiteral("actor")).toString();
                const auto text=detail.value(QStringLiteral("text")).toString();
                if(actor.size()<=160&&text.size()<=480){
                    const auto category=detail.value(QStringLiteral("category")).toString();
                    const QStringList namedCategories{QStringLiteral("reply"),QStringLiteral("mention"),
                        QStringLiteral("reaction"),QStringLiteral("recast"),QStringLiteral("follow"),
                        QStringLiteral("quote"),QStringLiteral("buzz")};
                    if(!actor.isEmpty()&&namedCategories.contains(category)){
                        const auto format=notificationText(QStringLiteral("actor_")+category);
                        if(format.contains(QStringLiteral("%1"))){
                            title=format.arg(actor);
                            message=text;
                        }
                    }else if(!actor.isEmpty()||!text.isEmpty()){
                        message=actor.isEmpty()?text:text.isEmpty()?actor:actor+QStringLiteral("\n")+text;
                    }
                }
            }
            const bool current=preview==session::read(QStringLiteral("preview"));
            show(receipt,ack,current?title:notificationText(QStringLiteral("title")),current?message:notificationText(QStringLiteral("activity")),current?preview:QJsonObject{},current?avatar:QJsonObject{});
        });
    }
    void show(const QJsonObject& receipt,const QJsonObject& ack,const QString& title,const QString& message,const QJsonObject& preview,const QJsonObject& avatar)
    {
        if(!sameBinding()){stop();return;}
        const auto mime=avatar.value(QStringLiteral("mime")).toString();
        const auto encoded=avatar.value(QStringLiteral("data")).toString().toLatin1();
        QByteArray bytes;
        if(!preview.isEmpty()&&encoded.size()<=32768&&
            (mime==QStringLiteral("image/png")||mime==QStringLiteral("image/jpeg")))
            bytes=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
        if(bytes.size()>24576)bytes.clear();
        // The notification daemon can be started after the session agent.
        // An invalid proxy is not a permanent rejection; asyncCall reports errors.

#if defined(Q_OS_LINUX)
        const QStringList actions{QStringLiteral("default"),notificationText(QStringLiteral("open"))};
        QVariantMap hints{{QStringLiteral("desktop-entry"),QStringLiteral("genycaster")}};
        std::shared_ptr<QTemporaryFile> avatarFile;
        if(!bytes.isEmpty()){
            const auto extension=mime==QStringLiteral("image/png")?QStringLiteral(".png"):QStringLiteral(".jpg");
            const auto path=session::path(QStringLiteral("preview-avatar-XXXXXX")+extension);
            if(!path.isEmpty()){
                avatarFile=std::make_shared<QTemporaryFile>(path);
                if(avatarFile->open()&&avatarFile->setPermissions(session::privateFile)&&
                    avatarFile->write(bytes)==bytes.size()&&avatarFile->flush()&&session::owned(avatarFile->fileName(),false)){
                    avatarFile->close();
                    hints.insert(QStringLiteral("image-path"),avatarFile->fileName());
                }else avatarFile.reset();
            }
        }
        auto* watcher=new QDBusPendingCallWatcher(m_notifications.asyncCall(
            QStringLiteral("Notify"),QStringLiteral("Genycaster"),m_notification,
            QStringLiteral("genycaster"),title.toHtmlEscaped(),message.toHtmlEscaped(),
            actions,hints,static_cast<int>(-1)),this);
        connect(watcher,&QDBusPendingCallWatcher::finished,this,[this,watcher,receipt,ack,preview,avatarFile]{
            const QDBusPendingReply<uint> response=*watcher;
            watcher->deleteLater();
            if(response.isError()||response.value()==0){m_failures=std::min(2,m_failures+1);schedule();return;}
            m_notification=response.value();
            m_previewShown=preview;
            m_avatarFile=avatarFile;
            if(!preview.isEmpty()&&preview!=session::read(QStringLiteral("preview"))){
                m_notifications.asyncCall(QStringLiteral("CloseNotification"),m_notification);
                m_notification=0;m_previewShown={};m_avatarFile.reset();
            }
            if(!sameBinding()){stop();return;}
            m_receipt=receipt;
            // Acknowledge only after the desktop service accepts the alert.
            // A failed deduplication write must not hide an undelivered event.
            if(session::write(QStringLiteral("last-event"),receipt))m_ack=ack;
            schedule(true);
        });
#elif defined(Q_OS_MACOS)
        std::shared_ptr<QTemporaryFile> attachment;
        if(!bytes.isEmpty()){
            const auto extension=mime==QStringLiteral("image/png")?QStringLiteral(".png"):QStringLiteral(".jpg");
            const auto path=session::path(QStringLiteral("preview-avatar-XXXXXX")+extension);
            if(!path.isEmpty()){
                attachment=std::make_shared<QTemporaryFile>(path);
                if(attachment->open()&&attachment->setPermissions(session::privateFile)&&
                    attachment->write(bytes)==bytes.size()&&attachment->flush()&&
                    session::owned(attachment->fileName(),false))attachment->close();
                else attachment.reset();
            }
        }
        const QPointer<SessionReceiver> receiver{this};
        m_macPresenting=true;
        showMacReceiverNotification(receipt,title,message,attachment?attachment->fileName():QString{},
            [receiver,preview]{
                return receiver&&!receiver->m_stopping&&receiver->sameBinding()
                    &&!receiver->suspended()&&(preview.isEmpty()||preview==session::read(QStringLiteral("preview")));
            },
            [receiver,receipt,ack,attachment](bool accepted){
                // Keep the private source attachment alive until macOS copies it.
                (void)attachment;
                if(!receiver||receiver->m_stopping)return;
                receiver->m_macPresenting=false;
                if(!receiver->sameBinding()){receiver->stop();return;}
                if(!accepted){receiver->m_failures=std::min(2,receiver->m_failures+1);receiver->schedule();return;}
                receiver->m_receipt=receipt;
                if(session::write(QStringLiteral("last-event"),receipt))receiver->m_ack=ack;
                receiver->schedule(true);
            });
#else
        // The Qt tray API does not report OS acceptance or user visibility.
        // Settle only as a best-effort local presentation attempt.
        QIcon icon;
        if(!bytes.isEmpty()){
            QBuffer buffer(&bytes);buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer,mime==QStringLiteral("image/png")?QByteArray("png"):QByteArray("jpeg"));
            const auto size=reader.size();
            if(size.isValid()&&size.width()<=256&&size.height()<=256){
                const auto image=reader.read();
                if(!image.isNull())icon=QIcon(QPixmap::fromImage(image));
            }
        }
        m_receipt=receipt;
        if(icon.isNull())m_tray.showMessage(title,message,QSystemTrayIcon::NoIcon,5000);
        else m_tray.showMessage(title,message,icon,5000);
        if(session::write(QStringLiteral("last-event"),receipt))m_ack=ack;
        schedule(true);
#endif
    }
#if defined(Q_OS_LINUX)
    QDBusConnection m_bus;
    QDBusInterface m_notifications;
    uint m_notification{};
    QJsonObject m_previewShown;
    std::shared_ptr<QTemporaryFile> m_avatarFile;
#else
    QMenu m_menu;
    QAction* m_openAction{};
    QAction* m_quitAction{};
    QSystemTrayIcon m_tray;
    QIcon m_trayBaseIcon;
#if defined(Q_OS_MACOS)
    bool m_macNotificationAvailable{};
    bool m_macPresenting{};
    QJsonObject m_macPreviewPolicy;
#endif

    int m_badgeCount{};
#endif
    QFileSystemWatcher m_watcher;
    QNetworkAccessManager m_network;
    QTimer m_timer;
    QNetworkReply* m_reply{};
    QJsonObject m_binding,m_ack,m_receipt,m_badge;
    int m_failures{};
    bool m_stopping{};
};
} // namespace
} // namespace genycaster::push

int genycaster::push::runDesktopSessionReceiver(int argc,char** argv)
{
#if defined(Q_OS_LINUX)
    QCoreApplication application(argc,argv);
#else
#if defined(Q_OS_MACOS)
    // Do not let Cocoa QPA promote this companion to a foreground app.
    qputenv("QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM","1");
#endif
    QApplication application(argc,argv);
#if defined(Q_OS_MACOS)
    if(!genycaster::push::configureMacReceiverActivation()){
        QTextStream(stderr)<<"GenycasterNotify: accessory activation unavailable"<<Qt::endl;
        return 2;
    }
#endif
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
#elif defined(Q_OS_MACOS)
    if(!QSystemTrayIcon::isSystemTrayAvailable())return 1;
#else
    if(!QSystemTrayIcon::isSystemTrayAvailable()||!QSystemTrayIcon::supportsMessages())return 1;
#endif
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    if(!lock.tryLock(3000))return 0;
    const auto binding=genycaster::push::session::read(QStringLiteral("binding"));
    if(!genycaster::push::session::valid(binding)||genycaster::push::session::read(QStringLiteral("suspended")).value(QStringLiteral("subscriptionId"))==binding.value(QStringLiteral("id")))return 0;
    genycaster::push::SessionReceiver receiver;
    return application.exec();
}
#if !defined(GENYCASTER_EMBEDDED_MAC_RECEIVER)
int main(int argc,char** argv)
{
    return genycaster::push::runDesktopSessionReceiver(argc,argv);
}
#endif
#include "desktop_session_receiver.moc"
