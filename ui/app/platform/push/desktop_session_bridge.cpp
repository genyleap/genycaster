#include "desktop_session_bridge.hpp"
#include "desktop_session_state.hpp"
#include "desktop_session_receiver.hpp"
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#else
#include <QSystemTrayIcon>
#endif
#include <QFileSystemWatcher>
#include <QDateTime>
#include <algorithm>
#include <QLockFile>
#include <QRandomGenerator>
#include <memory>
#include <QTimer>
#include <utility>

namespace genycaster::push {
namespace {
QUrl configuredOrigin;
QString pendingCapability;
QString tokenResult;
bool shutdownRequested=false;
std::unique_ptr<DesktopSessionReceiver> receiver;
std::unique_ptr<QLockFile> receiverLock;
DesktopSessionBridge* owner=nullptr;
std::function<void()> activationWake;
std::function<void()> foreground;
DesktopNotificationPresenter presenter;
bool startPending=false;
unsigned generation=0;

void stopReceiver()
{
    ++generation;
    startPending=false;
    if(receiver)receiver->stop();
    receiver.reset();
    receiverLock.reset();
}

bool startReceiver()
{
    if(!owner||shutdownRequested)return false;
    if(receiver&&receiver->active())return true;
    if(startPending)return true;
    stopReceiver();
    const auto path=session::path(QStringLiteral("receiver.lock"));
    if(path.isEmpty())return false;
    auto lock=std::make_unique<QLockFile>(path);
    lock->setStaleLockTime(0);
    if(!lock->tryLock(0)){
        // During upgrade, the old receiver may need time to observe the
        // changed binding. Never run both; retry on the main event loop.
        if(lock->error()!=QLockFile::LockFailedError)return false;
        startPending=true;
        const auto serial=generation;
        QTimer::singleShot(500,owner,[serial]{
            if(serial!=generation||shutdownRequested)return;
            startPending=false;
            static_cast<void>(DesktopSessionBridge::ensureReceiver());
        });
        return true;
    }
    receiverLock=std::move(lock);
    receiver=createDesktopSessionReceiver([]{
        const auto serial=generation;
        QTimer::singleShot(0,owner,[serial]{
            if(serial!=generation||shutdownRequested)return;
            if(foreground)foreground();
            if(serial==generation&&activationWake)activationWake();
        });
    },[](const QString& title,const QString& text,const QIcon& icon,std::function<void()> activate){
        return presenter&&presenter(title,text,icon,std::move(activate));
    });
    return bool(receiver);
}

QString capability()
{
    QByteArray bytes(32,Qt::Uninitialized);
    for(qsizetype i=0;i<bytes.size();i+=4){
        const auto value=QRandomGenerator::system()->generate();
        for(int j=0;j<4;++j)bytes[i+j]=static_cast<char>((value>>(j*8))&0xffU);
    }
    return QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));
}
}
DesktopSessionBridge::DesktopSessionBridge(const QUrl& origin,std::function<void(Wake)> wake)
{
    configuredOrigin=origin.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment);
    owner=this;
    shutdownRequested=false;
    activationWake=[wake]{if(wake)wake(Wake::activation);};
    session::remove(QStringLiteral("suspended"));
    session::remove(QStringLiteral("quit-request"));
    session::remove(QStringLiteral("activation"));
    // Retire any pre-upgrade companion without spawning or killing processes.
    auto state=session::read(QStringLiteral("binding"));
    if(session::valid(state)&&state.value(QStringLiteral("receiverRevision")).toInt()!=session::receiverRevision){
        state.insert(QStringLiteral("receiverRevision"),session::receiverRevision);
        state.remove(QStringLiteral("launcher"));
        if(!session::write(QStringLiteral("binding"),state))session::remove(QStringLiteral("binding"));
    }
    connect(QCoreApplication::instance(),&QCoreApplication::aboutToQuit,this,[]{suspendReceiver();});
    auto* watcher=new QFileSystemWatcher(this);
    const auto dir=session::directory();
    if(!dir.isEmpty())m_eventDriven=watcher->addPath(dir);
    connect(watcher,&QFileSystemWatcher::directoryChanged,this,[wake=std::move(wake)]{
        if(wake&&QFileInfo::exists(session::path(QStringLiteral("activation"))))wake(Wake::activation);
    });
}
DesktopSessionBridge::~DesktopSessionBridge()
{
    stopReceiver();
    activationWake={};foreground={};presenter={};owner=nullptr;
    cancelAcquisition();
}
bool DesktopSessionBridge::available()
{
    return session::originValid(configuredOrigin)&&!session::directory().isEmpty()
#if defined(Q_OS_LINUX)
        &&QDBusConnection::sessionBus().isConnected()
#elif defined(Q_OS_MACOS)
        // UserNotifications uses the main bundle identity, not a tray.
#else
        &&QSystemTrayIcon::isSystemTrayAvailable()&&QSystemTrayIcon::supportsMessages()
#endif
        ;
}
bool DesktopSessionBridge::permitted() { return available(); }
QString DesktopSessionBridge::binding()
{
    const auto state=session::read(QStringLiteral("binding"));
    return session::valid(state)&&state.value(QStringLiteral("origin")).toString()==configuredOrigin.toString()
        ?state.value(QStringLiteral("id")).toString():QString{};
}
bool DesktopSessionBridge::acquire(bool)
{
    if(shutdownRequested||!available())return false;
    const auto state=session::read(QStringLiteral("binding"));
    pendingCapability=binding().isEmpty()?capability():state.value(QStringLiteral("capability")).toString();
    tokenResult=QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("endpoint"),pendingCapability},{QStringLiteral("permission"),QStringLiteral("granted")}
    }).toJson(QJsonDocument::Compact));
    return true;
}
QString DesktopSessionBridge::takeToken() { return std::exchange(tokenResult,{}); }
bool DesktopSessionBridge::bind(const QString& id)
{
    if(shutdownRequested||pendingCapability.isEmpty()||!subscriptionId(id.toStdString()))return false;
    const QJsonObject state{{QStringLiteral("id"),id},{QStringLiteral("origin"),configuredOrigin.toString()},
        {QStringLiteral("capability"),pendingCapability},
        {QStringLiteral("receiverRevision"),session::receiverRevision}};
    const auto previous=session::read(QStringLiteral("binding"));
    if(previous.value(QStringLiteral("id")).toString()!=id)session::remove(QStringLiteral("preview"));
    if(!session::valid(state)||!session::write(QStringLiteral("binding"),state))return false;
    if(previous!=state)stopReceiver();
    if(startReceiver())return true;
    session::remove(QStringLiteral("binding"));
    return false;
}
bool DesktopSessionBridge::ensureReceiver()
{
    if(shutdownRequested||binding().isEmpty()||!available()||session::read(QStringLiteral("suspended")).value(QStringLiteral("subscriptionId"))==binding())return false;
    return startReceiver();
}
void DesktopSessionBridge::setPresentationHandlers(std::function<void()> show,
    DesktopNotificationPresenter present)
{
    foreground=std::move(show);
    presenter=std::move(present);
}
void DesktopSessionBridge::suspendReceiver()
{
    shutdownRequested=true;
    stopReceiver();
    const auto id=binding();
    if(!id.isEmpty())static_cast<void>(session::write(QStringLiteral("suspended"),
        QJsonObject{{QStringLiteral("subscriptionId"),id}}));
}
void DesktopSessionBridge::cancelAcquisition()
{
    pendingCapability.fill(QChar{});pendingCapability.clear();
    tokenResult.fill(QChar{});tokenResult.clear();
}
void DesktopSessionBridge::setLanguage(const QString& language)
{
    const QJsonObject value{{QStringLiteral("language"),language}};
    if(session::read(QStringLiteral("locale"))!=value)
        static_cast<void>(session::write(QStringLiteral("locale"),value));
}
bool DesktopSessionBridge::previewEnabled()
{
    const auto p=session::read(QStringLiteral("preview"));
    return !binding().isEmpty()&&p.value(QStringLiteral("id")).toString()==binding()
        &&proofSecret(p.value(QStringLiteral("capability")).toString().toStdString());
}
bool DesktopSessionBridge::setPreview(const QString& id,const QString& capability,const QString& origin)
{
    Q_UNUSED(origin);
    if(capability.isEmpty()){
        session::remove(QStringLiteral("preview"));
        return !previewEnabled();
    }
    return id==binding()&&subscriptionId(id.toStdString())&&proofSecret(capability.toStdString())&&
        session::write(QStringLiteral("preview"),{{QStringLiteral("id"),id},{QStringLiteral("capability"),capability}});
}
void DesktopSessionBridge::clear()
{
    stopReceiver();
    cancelAcquisition();
    session::remove(QStringLiteral("binding"));
    session::remove(QStringLiteral("preview"));
    session::remove(QStringLiteral("activation"));
    session::remove(QStringLiteral("last-event"));
    session::remove(QStringLiteral("badge"));
    session::remove(QStringLiteral("receiver-badge"));
    session::remove(QStringLiteral("quit-request"));
    session::remove(QStringLiteral("suspended"));
}
void DesktopSessionBridge::watchBadge(QObject* context,std::function<void()> changed)
{
    if(!context||!changed)return;
    auto* watcher=new QFileSystemWatcher(context);
    const auto dir=session::directory();
    if(!dir.isEmpty())watcher->addPath(dir);
    QObject::connect(watcher,&QFileSystemWatcher::directoryChanged,context,[changed]{changed();});
    changed();
}

int DesktopSessionBridge::unreadCount(int fallback,qlonglong seenAt)
{
    const auto id=binding();
    const auto now=QDateTime::currentMSecsSinceEpoch();
    QJsonObject best;
    for(const auto& name:{QStringLiteral("badge"),QStringLiteral("receiver-badge")}){
        const auto value=session::read(name);
        if(session::validBadge(value,id,now)&&value.value(QStringLiteral("seenAt")).toInteger()>=seenAt
            &&(best.isEmpty()||session::newerBadge(value,best)))best=value;
    }
    return best.isEmpty()?fallback:best.value(QStringLiteral("count")).toInt();
}

void DesktopSessionBridge::publishReadWatermark(qlonglong seenAt)
{
    const auto id=binding();
    const auto now=QDateTime::currentMSecsSinceEpoch();
    if(id.isEmpty()||seenAt<=0)return;
    for(const auto& name:{QStringLiteral("badge"),QStringLiteral("receiver-badge")}){
        const auto value=session::read(name);
        if(session::validBadge(value,id,now)&&value.value(QStringLiteral("seenAt")).toInteger()>=seenAt)
            return;
    }
    publishBadge(0,seenAt,true);
}

void DesktopSessionBridge::publishBadge(int count,qlonglong seenAt,bool authoritative)
{
    const auto id=binding();
    if(id.isEmpty()||seenAt<0)return;
    const auto now=QDateTime::currentMSecsSinceEpoch();
    const auto prior=session::read(QStringLiteral("badge"));
    // Never replace a confirmed count with an empty GUI placeholder.
    QJsonObject next=session::validBadge(prior,id,now)?prior:QJsonObject{};
    if(authoritative){
        const QJsonObject candidate{{QStringLiteral("subscriptionId"),id},
            {QStringLiteral("count"),std::clamp(count,0,100)},
            {QStringLiteral("seenAt"),seenAt},{QStringLiteral("observedAt"),now}};
        if(next.isEmpty()||session::newerBadge(candidate,next))next=candidate;
    }
    next.insert(QStringLiteral("subscriptionId"),id);
    if(next!=prior)static_cast<void>(session::write(QStringLiteral("badge"),next));
}

QString DesktopSessionBridge::takeActivation()
{
    const auto receipt=session::read(QStringLiteral("activation"));
    if(receipt.isEmpty())return {};
    session::remove(QStringLiteral("activation"));
    if(!activationAllowed(receipt.value(QStringLiteral("subscriptionId")).toString().toStdString(),
                          receipt.value(QStringLiteral("eventId")).toString().toStdString(),binding().toStdString()))return {};
    return QString::fromUtf8(QJsonDocument(receipt).toJson(QJsonDocument::Compact));
}
}
