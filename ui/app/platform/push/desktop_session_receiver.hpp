/*!
 * @file        ui/app/platform/push/desktop_session_receiver.hpp
 * @brief       Desktop notification delivery owned by the main application.
 *
 * @details
 * Creates and retires the asynchronous receiver without controlling GUI lifetime.
 *
 * @author      Genyleap contributors
 * @since       01 Dec 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#pragma once
#include <QObject>
#include <QIcon>
#include <QJsonObject>
#include <functional>
#include <memory>

namespace genycaster::push {
using DesktopNotificationPresenter = std::function<bool(const QString&, const QString&, const QIcon&, std::function<void()>)>;

/*! Receiver lifetime never controls the application lifetime. */
class DesktopSessionReceiver : public QObject {
public:
    using QObject::QObject;
    ~DesktopSessionReceiver() override = default;
    virtual void stop() = 0;
    [[nodiscard]] virtual bool active() const noexcept = 0;
};

/*! Create an asynchronous session receiver on the application's event loop. */
[[nodiscard]] std::unique_ptr<DesktopSessionReceiver> createDesktopSessionReceiver(
    std::function<void()> activate, DesktopNotificationPresenter present);
}
