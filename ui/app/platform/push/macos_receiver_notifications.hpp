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
