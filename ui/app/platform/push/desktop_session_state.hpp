#pragma once
#include "receiver_policy.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <limits>
#if defined(Q_OS_WIN)
#include "windows_session_acl.hpp"
#else
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#endif

namespace genycaster::push::session {
#if defined(Q_OS_LINUX)
inline constexpr int receiverRevision=12;
#elif defined(Q_OS_MACOS)
inline constexpr int receiverRevision=11;
#else
inline constexpr int receiverRevision=10;
#endif
inline constexpr auto privateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
[[nodiscard]] inline bool owned(const QString& path, bool directory)
{
#if defined(Q_OS_WIN)
    return win::owned(path,directory);
#else
    struct stat info{};
    return ::lstat(QFile::encodeName(path).constData(), &info)==0
        && info.st_uid==::geteuid() && (info.st_mode & 0077)==0
        && (directory?S_ISDIR(info.st_mode):S_ISREG(info.st_mode));
#endif
}
[[nodiscard]] inline bool processAlive(qint64 pid)
{
    if(pid<=0)return false;
#if defined(Q_OS_WIN)
    if(pid>(std::numeric_limits<DWORD>::max)())return false;
    std::unique_ptr<void,win::HandleRelease> handle(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,static_cast<DWORD>(pid)));
    DWORD code{};
    return handle&&GetExitCodeProcess(handle.get(),&code)&&code==STILL_ACTIVE;
#else
    if(pid>(std::numeric_limits<pid_t>::max)())return false;
    return ::kill(static_cast<pid_t>(pid),0)==0||errno==EPERM;
#endif
}
[[nodiscard]] inline QString directory()
{
#if defined(Q_OS_WIN)
    const auto runtime=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if(runtime.isEmpty()||!QFileInfo(runtime).isDir())return {};
    DWORD sessionId{};
    if(!ProcessIdToSessionId(GetCurrentProcessId(),&sessionId))return {};
    const auto path=QDir(runtime).filePath(QStringLiteral("genycaster-push-v1-%1").arg(sessionId));
    if(!QFileInfo::exists(path)&&!win::create(path))return {};
#else
#if defined(Q_OS_MACOS)
    const auto runtime=QDir::tempPath();
#else
    const auto runtime=QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
#endif
    if(runtime.isEmpty()||!owned(runtime,true))return {};
    const auto path=QDir(runtime).filePath(QStringLiteral("genycaster-push-v1"));
    if(!QFileInfo::exists(path)){
        if(::mkdir(QFile::encodeName(path).constData(),0700)!=0&&!QFileInfo::exists(path))return {};
    }
#endif
    return owned(path,true)?path:QString{};
}
[[nodiscard]] inline QString path(const QString& name)
{
    const auto dir=directory();
    return dir.isEmpty()?QString{}:QDir(dir).filePath(name);
}
[[nodiscard]] inline QJsonObject read(const QString& name)
{
    const auto filePath=path(name);
    if(filePath.isEmpty()||!owned(filePath,false))return {};
    QFile file(filePath);
    if(!file.open(QIODevice::ReadOnly)||file.size()>8192)return {};
    return QJsonDocument::fromJson(file.read(8193)).object();
}
[[nodiscard]] inline bool write(const QString& name,const QJsonObject& value)
{
    const auto filePath=path(name);
    if(filePath.isEmpty()||(QFileInfo::exists(filePath)&&!owned(filePath,false)))return false;
    QSaveFile file(filePath);
    file.setDirectWriteFallback(false);
    if(!file.open(QIODevice::WriteOnly))return false;
#if !defined(Q_OS_WIN)
    if(!file.setPermissions(privateFile))return false;
#endif
    const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
    if(bytes.size()>8192||file.write(bytes)!=bytes.size())return false;
    if(!file.commit())return false;
    if(owned(filePath,false))return true;
    QFile::remove(filePath);
    return false;
}
inline void remove(const QString& name)
{
    const auto filePath=path(name);
    if(!filePath.isEmpty()&&owned(filePath,false))QFile::remove(filePath);
}
// Both producers use the same ordering: a newer read watermark always
// wins, then the most recent authoritative observation at that watermark.
[[nodiscard]] inline bool validBadge(const QJsonObject& value,const QString& id,qint64 now)
{
    const auto count=value.value(QStringLiteral("count")).toInteger(-1);
    const auto seen=value.value(QStringLiteral("seenAt")).toInteger(-1);
    const auto at=value.value(QStringLiteral("observedAt")).toInteger(-1);
    return !id.isEmpty()&&value.value(QStringLiteral("subscriptionId")).toString()==id
        &&count>=0&&count<=100&&seen>=0&&at>0&&at<=now+300000;
}
[[nodiscard]] inline bool newerBadge(const QJsonObject& candidate,const QJsonObject& current)
{
    const auto seen=candidate.value(QStringLiteral("seenAt")).toInteger(-1);
    const auto prior=current.value(QStringLiteral("seenAt")).toInteger(-1);
    return seen>prior||(seen==prior&&candidate.value(QStringLiteral("observedAt")).toInteger(-1)>
        current.value(QStringLiteral("observedAt")).toInteger(-1));
}
[[nodiscard]] inline bool originValid(const QUrl& url)
{
    return url.isValid()&&url.scheme()==QStringLiteral("https")&&!url.host().isEmpty()
        &&url.userInfo().isEmpty()&&url.port()==-1&&url.path().isEmpty()
        &&!url.hasQuery()&&!url.hasFragment();
}
[[nodiscard]] inline bool valid(const QJsonObject& value)
{
    const auto id=value.value(QStringLiteral("id")).toString().toStdString();
    const auto cap=value.value(QStringLiteral("capability")).toString().toLatin1();
    const auto raw=QByteArray::fromBase64(cap,QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);
    return subscriptionId(id)&&proofSecret(cap.toStdString())&&raw.size()==32
        &&raw.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals)==cap
        &&originValid(QUrl(value.value(QStringLiteral("origin")).toString(),QUrl::StrictMode));
}
} // namespace genycaster::push::session
