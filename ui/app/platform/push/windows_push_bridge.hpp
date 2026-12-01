/*!
 * @file        ui/app/platform/push/windows_push_bridge.hpp
 * @brief       Windows notification transport bridge.
 *
 * @details
 * Manages optional native push registration and guarded activation.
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
#include <optional>

namespace genycaster::push {
// Native Windows App SDK adapter; no WinRT types cross into Qt controllers.
class WindowsPushBridge final : public QObject {
public:
    enum class Wake { progress, rotation, activation };
    explicit WindowsPushBridge(std::function<void(Wake)> wake);
    ~WindowsPushBridge() override;
    static std::optional<int> dispatchColdPush(int argc,char** argv);
    static void install();
    static void setForegroundHandler(std::function<void()> handler);
    [[nodiscard]] static QString transport() { return QStringLiteral("wns"); }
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
    static void setLanguage(const QString& language);
};
}
