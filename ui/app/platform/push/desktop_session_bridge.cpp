#include "desktop_session_bridge.hpp"
#include "desktop_session_state.hpp"
#if defined(Q_OS_MACOS)
#include "macos_receiver_notifications.hpp"
#endif
#if defined(Q_OS_LINUX)
#include <QDBusConnection>
#else
#include <QSystemTrayIcon>
#endif
#include <QFileSystemWatcher>
#include <QDateTime>
#include <algorithm>
#include <QProcess>
#include <QLockFile>
#include <QRandomGenerator>
#include <QTimer>
#include <utility>

namespace genycaster::push {
namespace {
QUrl configuredOrigin;
QString pendingCapability;
QString tokenResult;
QString mainPresenceNonce;
bool shutdownRequested=false;
QString helperPath()
{
#if defined(Q_OS_MACOS)
    return QCoreApplication::applicationFilePath();
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral(
#if defined(Q_OS_WIN)
        "GenycasterNotify.exe"
#else
        "GenycasterNotify"
#endif
    ));
#endif
}
bool startReceiver()
{
#if defined(Q_OS_MACOS)
    return QProcess::startDetached(helperPath(), {QStringLiteral("--desktop-session-receiver")});
#elif defined(Q_OS_LINUX)
    // A detached executable inside the GUI's AppImage mount can lose its
    // runtime and plugins when the GUI exits. Re-enter the original image
    // as an independent invocation so the receiver owns its own mount.
    const auto image=qEnvironmentVariable("APPIMAGE");
    if(QFileInfo(image).isAbsolute()&&QFileInfo(image).isExecutable())
        return QProcess::startDetached(image,{QStringLiteral("--desktop-session-receiver")});
    return QProcess::startDetached(helperPath(),{});
#else
    return QProcess::startDetached(helperPath(), {});
#endif
}
QString launcher()
{
    const auto appImage=qEnvironmentVariable("APPIMAGE");
    if(QFileInfo(appImage).isAbsolute()&&QFileInfo(appImage).isExecutable())return appImage;
    return QCoreApplication::applicationFilePath();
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
    mainPresenceNonce=capability();
    shutdownRequested=false;
    session::remove(QStringLiteral("suspended"));
#if defined(Q_OS_MACOS)
    // macOS may route foreground presentation and taps to the GUI process
    // instead of the accessory receiver. Both use the same validated receipt.
    if (!installMacReceiverNotifications([](QJsonObject receipt) {
        if (activationAllowed(receipt.value(QStringLiteral("subscriptionId")).toString().toStdString(),
                              receipt.value(QStringLiteral("eventId")).toString().toStdString(),
                              binding().toStdString()))
            static_cast<void>(session::write(QStringLiteral("activation"), receipt));
    })) qWarning("Genycaster: GUI notification delegate unavailable");
#endif
    auto* watcher=new QFileSystemWatcher(this);
    const auto dir=session::directory();
    if(!dir.isEmpty())m_eventDriven=watcher->addPath(dir);
    connect(watcher,&QFileSystemWatcher::directoryChanged,this,[wake=std::move(wake)]{
        const auto quit=session::read(QStringLiteral("quit-request"));
        if(!quit.isEmpty()){
            session::remove(QStringLiteral("quit-request"));
            const auto issued=quit.value(QStringLiteral("issuedAt")).toInteger(-1);
            const auto now=QDateTime::currentMSecsSinceEpoch();
            if(quit.value(QStringLiteral("subscriptionId")).toString()==binding()&&
                !binding().isEmpty()&&quit.value(QStringLiteral("pid")).toInteger(-1)==QCoreApplication::applicationPid()&&
                quit.value(QStringLiteral("nonce")).toString()==mainPresenceNonce&&issued>0&&issued<=now&&now-issued<=10000){
                shutdownRequested=true;
                QCoreApplication::quit();
                return;
            }
        }
        if(wake&&QFileInfo::exists(session::path(QStringLiteral("activation"))))wake(Wake::activation);
    });
}
DesktopSessionBridge::~DesktopSessionBridge()
{
#if defined(Q_OS_MACOS)
    removeMacReceiverNotifications();
#endif
    cancelAcquisition();
}
bool DesktopSessionBridge::available()
{
    return session::originValid(configuredOrigin)&&!session::directory().isEmpty()
        &&QFileInfo(helperPath()).isExecutable()
#if defined(Q_OS_LINUX)
        &&QDBusConnection::sessionBus().isConnected()
#elif defined(Q_OS_MACOS)
        &&QSystemTrayIcon::isSystemTrayAvailable()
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
        {QStringLiteral("capability"),pendingCapability},{QStringLiteral("launcher"),launcher()},
        {QStringLiteral("receiverRevision"),session::receiverRevision}};
    const auto previous=session::read(QStringLiteral("binding"));
    if(previous.value(QStringLiteral("id")).toString()!=id)session::remove(QStringLiteral("preview"));
    if(!session::valid(state)||!session::write(QStringLiteral("binding"),state))return false;
    // A replaced binding must launch a successor even while the old agent
    // is still releasing the singleton lock.
    if(previous!=state ? startReceiver() : ensureReceiver())return true;
    session::remove(QStringLiteral("binding"));
    return false;
}
bool DesktopSessionBridge::ensureReceiver()
{
    if(shutdownRequested||binding().isEmpty()||!available()||session::read(QStringLiteral("suspended")).value(QStringLiteral("subscriptionId")).toString()==binding())return false;
    // A newly installed receiver must replace a still-running older binary.
    auto state=session::read(QStringLiteral("binding"));
    if(state.value(QStringLiteral("receiverRevision")).toInt()!=session::receiverRevision||
       state.value(QStringLiteral("launcher")).toString()!=launcher()){
        state.insert(QStringLiteral("receiverRevision"),session::receiverRevision);
        state.insert(QStringLiteral("launcher"),launcher());
        if(!session::write(QStringLiteral("binding"),state))return false;
        return startReceiver();
    }
    // Avoid spawning a redundant agent on every foreground refresh.
    // The agent itself still owns the real lock.
    QLockFile lock(session::path(QStringLiteral("receiver.lock")));
    lock.setStaleLockTime(0);
    if(!lock.tryLock(0))return lock.error()==QLockFile::LockFailedError;
    lock.unlock();
    return startReceiver();
}
void DesktopSessionBridge::suspendReceiver()
{
    shutdownRequested=true;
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
bool DesktopSessionBridge::ownsTray()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(binding().isEmpty())return false;
    QLockFile lock(session::path(QStringLiteral("receiver.lock")));
    qint64 pid{};QString host,app;
    return lock.getLockInfo(&pid,&host,&app)&&session::processAlive(pid);
#else
    return false; // Linux companion uses D-Bus, not a status item.
#endif
}

void DesktopSessionBridge::watchTrayOwnership(QObject* context,std::function<void(bool)> changed)
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    if(!context||!changed)return;
    auto* watcher=new QFileSystemWatcher(context);
    const auto dir=session::directory();
    if(!dir.isEmpty())watcher->addPath(dir);
    QObject::connect(watcher,&QFileSystemWatcher::directoryChanged,context,[changed]{
        changed(ownsTray());
    });
    changed(ownsTray());
#else
    Q_UNUSED(context);Q_UNUSED(changed);
#endif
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
    // Non-authoritative startup/refresh events only publish process presence.
    // Never replace a confirmed count with an empty GUI placeholder.
    QJsonObject next=session::validBadge(prior,id,now)?prior:QJsonObject{};
    if(authoritative){
        const QJsonObject candidate{{QStringLiteral("subscriptionId"),id},
            {QStringLiteral("count"),std::clamp(count,0,100)},
            {QStringLiteral("seenAt"),seenAt},{QStringLiteral("observedAt"),now}};
        if(next.isEmpty()||session::newerBadge(candidate,next))next=candidate;
    }
    next.insert(QStringLiteral("subscriptionId"),id);
    next.insert(QStringLiteral("pid"),QCoreApplication::applicationPid());
    next.insert(QStringLiteral("nonce"),mainPresenceNonce);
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
