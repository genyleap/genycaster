/*!
 * @file        ui/app/platform/push/android_push_bridge.hpp
 * @brief       Android notification transport bridge.
 *
 * @details
 * Coordinates JNI token acquisition, scoped binding and delivery activation.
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
// Qt-side platform adapter. No Firebase or JNI types in the account controller.
class AndroidPushBridge final : public QObject {
public:
    enum class Wake { progress, rotation, activation };
    explicit AndroidPushBridge(std::function<void(Wake)> onWake);
    ~AndroidPushBridge() override;
    [[nodiscard]] static QString transport() { return QStringLiteral("fcm"); }
    [[nodiscard]] bool eventDriven() const noexcept { return m_eventDriven; }
    [[nodiscard]] static bool available();
    [[nodiscard]] static bool permitted();
    [[nodiscard]] static bool rotationPending();
    [[nodiscard]] static QString binding();
    [[nodiscard]] static bool acquire(bool requestPermission);
    [[nodiscard]] static QString takeToken();
    [[nodiscard]] static QString takeProof(const QString& challenge);
    [[nodiscard]] static QString takeActivation();
    [[nodiscard]] static bool bind(const QString& id);
    static void cancelAcquisition();
    static void clear();
    static void setUnreadCount(int count, qlonglong seenAt);
    [[nodiscard]] static bool setPresentation(const QString& id, const QString& capability, const QString& origin);
    static void setLanguage(const QString& language);
    [[nodiscard]] static bool previewEnabled();
    [[nodiscard]] static bool setPreview(const QString& id, const QString& capability, const QString& origin);
private:
    bool m_eventDriven{};
};
}
