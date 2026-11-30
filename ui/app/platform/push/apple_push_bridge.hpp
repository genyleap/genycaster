#pragma once
#include <QObject>
#include <QString>
#include <functional>

namespace genycaster::push {
// UserNotifications is confined to the Objective-C++ implementation.
// Everything the account controller sees is the common native bridge contract.
class ApplePushBridge final : public QObject {
public:
    enum class Wake { progress, rotation, activation };
    explicit ApplePushBridge(std::function<void(Wake)> wake);
    ~ApplePushBridge() override;
    static void install();
    [[nodiscard]] static QString transport() { return QStringLiteral("apns"); }
    [[nodiscard]] bool eventDriven() const noexcept { return true; }
    [[nodiscard]] static bool available();
    [[nodiscard]] static bool permitted();
    [[nodiscard]] static bool rotationPending();
    [[nodiscard]] static QString binding();
    [[nodiscard]] static bool acquire(bool requestPermission);
    [[nodiscard]] static QString takeToken();
    [[nodiscard]] static QString takeProof(const QString& id);
    [[nodiscard]] static QString takeActivation();
    [[nodiscard]] static bool bind(const QString& id);
    static void cancelAcquisition();
    static void clear();
};
}
