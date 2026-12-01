#pragma once
#include <QObject>
#include <QIcon>
#include <QUrl>
#include <functional>
#include <QString>

namespace genycaster::push {
class DesktopSessionBridge final : public QObject {
public:
    enum class Wake { progress,rotation,activation };
    explicit DesktopSessionBridge(const QUrl& origin,std::function<void(Wake)> wake);
    ~DesktopSessionBridge() override;
    [[nodiscard]] static QString transport() { return QStringLiteral("linux-session"); }
    [[nodiscard]] bool eventDriven() const noexcept { return m_eventDriven; }
    [[nodiscard]] static bool available();
    [[nodiscard]] static bool permitted();
    [[nodiscard]] static bool rotationPending() { return false; }
    [[nodiscard]] static QString binding();
    [[nodiscard]] static bool acquire(bool);
    [[nodiscard]] static QString takeToken();
    [[nodiscard]] static QString takeProof(const QString&) { return {}; }
    [[nodiscard]] static QString takeActivation();
    [[nodiscard]] static bool bind(const QString&);
    static void cancelAcquisition();
    static void clear();
    static void setLanguage(const QString& language);
    [[nodiscard]] static bool previewEnabled();
    [[nodiscard]] static bool setPreview(const QString& id, const QString& capability, const QString& origin);
    static bool ensureReceiver();
    static void setPresentationHandlers(std::function<void()> foreground,
        std::function<bool(const QString&,const QString&,const QIcon&,std::function<void()>)> present);
    static void suspendReceiver();
    static void publishBadge(int count,qlonglong seenAt,bool authoritative);
    static void publishReadWatermark(qlonglong seenAt);
    static void watchBadge(QObject* context,std::function<void()> changed);
    [[nodiscard]] static int unreadCount(int fallback,qlonglong seenAt);
private:
    bool m_eventDriven{};
};
}
