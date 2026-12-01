/*!
 * @file        ui/app/platform/push/apple_push_bridge.hpp
 * @brief       Apple notification transport bridge.
 *
 * @details
 * Exposes platform registration, scoped subscription and activation state.
 *
 * @author      Genyleap contributors
 * @since       01 Dec 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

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
