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
#include <sys/stat.h>
#include <unistd.h>

namespace genycaster::push::session {
inline constexpr auto privateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
[[nodiscard]] inline bool owned(const QString& path, bool directory)
{
    struct stat info{};
    return ::lstat(QFile::encodeName(path).constData(), &info)==0
        && info.st_uid==::geteuid() && (info.st_mode & 0077)==0
        && (directory?S_ISDIR(info.st_mode):S_ISREG(info.st_mode));
}
[[nodiscard]] inline QString directory()
{
    const auto runtime=QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if(runtime.isEmpty()||!owned(runtime,true))return {};
    const auto path=QDir(runtime).filePath(QStringLiteral("genycaster-push-v1"));
    if(!QFileInfo::exists(path)){
        if(!QDir().mkdir(path)||!QFile::setPermissions(path,privateFile|QFileDevice::ExeOwner))return {};
    }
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
    if(!file.open(QIODevice::WriteOnly)||!file.setPermissions(privateFile))return false;
    const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
    if(bytes.size()>8192||file.write(bytes)!=bytes.size())return false;
    return file.commit();
}
inline void remove(const QString& name)
{
    const auto filePath=path(name);
    if(!filePath.isEmpty()&&owned(filePath,false))QFile::remove(filePath);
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
