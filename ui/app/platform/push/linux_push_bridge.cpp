#include "linux_push_bridge.hpp"
#include "linux_session_state.hpp"
#include <QDBusConnection>
#include <QFileSystemWatcher>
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
QString helperPath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("GenycasterNotify"));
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
LinuxPushBridge::LinuxPushBridge(const QUrl& origin,std::function<void(Wake)> wake)
{
    configuredOrigin=origin.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment);
    auto* watcher=new QFileSystemWatcher(this);
    const auto dir=session::directory();
    if(!dir.isEmpty())m_eventDriven=watcher->addPath(dir);
    connect(watcher,&QFileSystemWatcher::directoryChanged,this,[wake=std::move(wake)]{
        if(wake&&QFileInfo::exists(session::path(QStringLiteral("activation"))))wake(Wake::activation);
    });
}
LinuxPushBridge::~LinuxPushBridge() { cancelAcquisition(); }
bool LinuxPushBridge::available()
{
    return session::originValid(configuredOrigin)&&!session::directory().isEmpty()
        &&QFileInfo(helperPath()).isExecutable()&&QDBusConnection::sessionBus().isConnected();
}
bool LinuxPushBridge::permitted() { return available(); }
QString LinuxPushBridge::binding()
{
    const auto state=session::read(QStringLiteral("binding"));
    return session::valid(state)&&state.value(QStringLiteral("origin")).toString()==configuredOrigin.toString()
        ?state.value(QStringLiteral("id")).toString():QString{};
}
bool LinuxPushBridge::acquire(bool)
{
    if(!available())return false;
    const auto state=session::read(QStringLiteral("binding"));
    pendingCapability=binding().isEmpty()?capability():state.value(QStringLiteral("capability")).toString();
    tokenResult=QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("endpoint"),pendingCapability},{QStringLiteral("permission"),QStringLiteral("granted")}
    }).toJson(QJsonDocument::Compact));
    return true;
}
QString LinuxPushBridge::takeToken() { return std::exchange(tokenResult,{}); }
bool LinuxPushBridge::bind(const QString& id)
{
    if(pendingCapability.isEmpty()||!subscriptionId(id.toStdString()))return false;
    const QJsonObject state{{QStringLiteral("id"),id},{QStringLiteral("origin"),configuredOrigin.toString()},
        {QStringLiteral("capability"),pendingCapability},{QStringLiteral("launcher"),launcher()}};
    const auto previous=session::read(QStringLiteral("binding"));
    if(!session::valid(state)||!session::write(QStringLiteral("binding"),state))return false;
    // A replaced binding must launch a successor even while the old agent
    // is still releasing the singleton lock.
    if(previous!=state ? QProcess::startDetached(helperPath(),{}) : ensureReceiver())return true;
    session::remove(QStringLiteral("binding"));
    return false;
}
bool LinuxPushBridge::ensureReceiver()
{
    if(binding().isEmpty()||!available())return false;
    // Avoid spawning a redundant agent on every foreground refresh.
    // The agent itself still owns the real lock.
    QLockFile lock(session::path(QStringLiteral("receiver.lock")));
    lock.setStaleLockTime(0);
    if(!lock.tryLock(0))return lock.error()==QLockFile::LockFailedError;
    lock.unlock();
    return QProcess::startDetached(helperPath(),{});
}
void LinuxPushBridge::cancelAcquisition()
{
    pendingCapability.fill(QChar{});pendingCapability.clear();
    tokenResult.fill(QChar{});tokenResult.clear();
}
void LinuxPushBridge::clear()
{
    cancelAcquisition();
    session::remove(QStringLiteral("binding"));
    session::remove(QStringLiteral("activation"));
    session::remove(QStringLiteral("last-event"));
}
QString LinuxPushBridge::takeActivation()
{
    const auto receipt=session::read(QStringLiteral("activation"));
    if(receipt.isEmpty())return {};
    session::remove(QStringLiteral("activation"));
    if(!activationAllowed(receipt.value(QStringLiteral("subscriptionId")).toString().toStdString(),
                          receipt.value(QStringLiteral("eventId")).toString().toStdString(),binding().toStdString()))return {};
    return QString::fromUtf8(QJsonDocument(receipt).toJson(QJsonDocument::Compact));
}
}
