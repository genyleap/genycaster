// Session-scoped asynchronous delivery in the main application event loop.
// Linux uses D-Bus, macOS uses UserNotifications, Windows uses the existing tray.
#include "desktop_session_state.hpp"
#include "desktop_session_receiver.hpp"
#if defined(Q_OS_MACOS)
#include "macos_receiver_notifications.hpp"
#include <QTemporaryFile>
#endif
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QTemporaryFile>
#else
#include <QIcon>
#include <QImageReader>
#include <QBuffer>
#include <QPixmap>
#endif
#include <QFileSystemWatcher>
#include <QDateTime>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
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
// selected language on demand so a running session receiver follows changes.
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

class SessionReceiver final : public DesktopSessionReceiver {
    Q_OBJECT
public:
    SessionReceiver(std::function<void()> activate, DesktopNotificationPresenter present)
        : m_activate(std::move(activate)), m_present(std::move(present))
#if defined(Q_OS_LINUX)
        , m_bus(QDBusConnection::sessionBus()),
          m_notifications(QString::fromLatin1(service),QString::fromLatin1(objectPath),
                          QString::fromLatin1(interfaceName),m_bus)
#endif
    {
#if defined(Q_OS_LINUX)
        m_notifications.setTimeout(3000);
#endif
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        // Crash leftovers are private to this receiver directory; never
        // retain preview raster files longer than the session lifetime.
        const QDir directory(session::directory());
        if(!session::directory().isEmpty())
            for(const auto& name:directory.entryList({QStringLiteral("preview-avatar-*.png"),QStringLiteral("preview-avatar-*.jpg")},QDir::Files))
                session::remove(name);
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
        QTimer::singleShot(0,this,&SessionReceiver::poll);
    }
    ~SessionReceiver() override
    {
        stop();
#if defined(Q_OS_MACOS)
        if(m_macNotificationAvailable)removeMacReceiverNotifications();
#endif
    }
    [[nodiscard]] bool active() const noexcept override { return !m_stopping; }

    void stop() override
    {
        if(m_stopping)return;
        m_stopping=true;
        m_timer.stop();
        if(m_reply){QObject::disconnect(m_reply,nullptr,this,nullptr);m_reply->abort();m_reply->deleteLater();m_reply=nullptr;}
        closeNotification();
#if defined(Q_OS_MACOS)
        if(m_macNotificationAvailable)clearMacReceiverNotifications();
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
    void openReceipt()
    {
        if(m_stopping||suspended()||!sameBinding()||m_receipt.isEmpty())return;
        if(!session::write(QStringLiteral("activation"),m_receipt))return;
        if(m_activate)m_activate();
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
#endif
        m_receipt={};
    }
    void receiveBadge(QJsonObject badge)
    {
        const auto id=m_binding.value(QStringLiteral("id")).toString();
        badge.insert(QStringLiteral("subscriptionId"),id);
        if(!session::validBadge(badge,id,QDateTime::currentMSecsSinceEpoch()))return;
        const auto prior=session::read(QStringLiteral("receiver-badge"));
        if(!session::validBadge(prior,id,QDateTime::currentMSecsSinceEpoch())||session::newerBadge(badge,prior))
            static_cast<void>(session::write(QStringLiteral("receiver-badge"),badge));
    }
    [[nodiscard]] QString activityMessage(const QString& category) const
    {
        return notificationText(category.isEmpty()?QStringLiteral("title"):category);
    }
    void checkBinding()
    {
        if(m_stopping)return;
        if(!sameBinding()||suspended()){
            // Retire only this session on account or endpoint change.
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
        if(!m_present){m_failures=2;schedule();return;}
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
        if(m_stopping||suspended()||!sameBinding()){stop();return;}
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
            actions,hints,static_cast<int>(-1)),QCoreApplication::instance());
        // The daemon may acknowledge after sign-out destroys the receiver.
        // Keep the short-lived watcher independent so that late alerts can be
        // closed without retaining account state or dereferencing a dead owner.
        const QPointer<SessionReceiver> receiver{this};
        connect(watcher,&QDBusPendingCallWatcher::finished,watcher,[receiver,watcher,receipt,ack,preview,avatarFile]{
            const QDBusPendingReply<uint> response=*watcher;
            watcher->deleteLater();
            if(!receiver||!receiver->active()||receiver->suspended()||!receiver->sameBinding()){
                if(!response.isError()&&response.value()!=0){
                    auto close=QDBusMessage::createMethodCall(QString::fromLatin1(service),
                        QString::fromLatin1(objectPath),QString::fromLatin1(interfaceName),QStringLiteral("CloseNotification"));
                    close<<response.value();
                    QDBusConnection::sessionBus().asyncCall(close);
                }
                return;
            }
            if(response.isError()||response.value()==0){
                receiver->m_failures=std::min(2,receiver->m_failures+1);receiver->schedule();return;
            }
            receiver->m_notification=response.value();
            receiver->m_previewShown=preview;
            receiver->m_avatarFile=avatarFile;
            if(!preview.isEmpty()&&preview!=session::read(QStringLiteral("preview"))){
                receiver->closeNotification();
                receiver->schedule();
                return; // Retry with the current generic policy, without ACK.
            }
            receiver->m_receipt=receipt;
            // Acknowledge only after the desktop service accepts the alert.
            if(session::write(QStringLiteral("last-event"),receipt))receiver->m_ack=ack;
            receiver->schedule(true);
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
        const QPointer<SessionReceiver> receiver{this};
        const bool presented=m_present&&m_present(title,message,icon,[receiver,receipt]{
            if(!receiver||!receiver->active()||!receiver->sameBinding())return;
            receiver->m_receipt=receipt;
            receiver->openReceipt();
        });
        if(!presented){m_failures=std::min(2,m_failures+1);schedule();return;}
        if(session::write(QStringLiteral("last-event"),receipt))m_ack=ack;
        schedule(true);
#endif
    }
    std::function<void()> m_activate;
    DesktopNotificationPresenter m_present;
#if defined(Q_OS_LINUX)
    QDBusConnection m_bus;
    QDBusInterface m_notifications;
    uint m_notification{};
    QJsonObject m_previewShown;
    std::shared_ptr<QTemporaryFile> m_avatarFile;
#elif defined(Q_OS_MACOS)
    bool m_macNotificationAvailable{};
    bool m_macPresenting{};
    QJsonObject m_macPreviewPolicy;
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

std::unique_ptr<genycaster::push::DesktopSessionReceiver> genycaster::push::createDesktopSessionReceiver(
    std::function<void()> activate, DesktopNotificationPresenter present)
{
    return std::make_unique<SessionReceiver>(std::move(activate),std::move(present));
}

#include "desktop_session_receiver.moc"
