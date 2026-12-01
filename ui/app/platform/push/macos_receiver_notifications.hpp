/*!
 * @file        ui/app/platform/push/macos_receiver_notifications.hpp
 * @brief       Native macOS notification presentation.
 *
 * @details
 * Manages the bundle notification delegate and guarded delivery callbacks.
 *
 * @author      Genyleap contributors
 * @since       01 Dec 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#pragma once
#include <QJsonObject>
#include <QString>
#include <functional>

namespace genycaster::push {
// Main application session. The system retains delivery history and applies its
// own preview, authorization and Notification Center policy.
[[nodiscard]] bool installMacReceiverNotifications(std::function<void(QJsonObject)> activate);
void removeMacReceiverNotifications() noexcept;
void showMacReceiverNotification(const QJsonObject& receipt, const QString& title,
                                 const QString& body, const QString& attachmentPath,
                                 std::function<bool()> stillAllowed,
                                 std::function<void(bool)> completed);
void clearMacReceiverNotifications(const QString& identifier = {}, std::function<void()> completed = {});
}
