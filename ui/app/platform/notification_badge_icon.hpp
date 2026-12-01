/*!
 * @file        ui/app/platform/notification_badge_icon.hpp
 * @brief       Notification badge raster rendering.
 *
 * @details
 * Renders the shared unread overlay without modifying the source icon.
 *
 * @author      Genyleap contributors
 * @since       01 Dec 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#pragma once
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QString>
#include <algorithm>

namespace genycaster::ui {
// Render device-pixel-density variants, retaining the original logo at zero.
[[nodiscard]] inline QIcon notificationBadgeIcon(const QIcon& base,int count)
{
    if(count<=0||base.isNull())return base;
    QIcon result;
    const auto text=count>99?QStringLiteral("99+"):QString::number(count);
    for(const int scale:{1,2,3}){
        constexpr int size=24;
        QPixmap pix(size*scale,size*scale);
        pix.setDevicePixelRatio(scale);
        pix.fill(Qt::transparent);
        QPainter painter(&pix);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        base.paint(&painter,QRect(0,0,size-2,size-2));
        const qreal width=text.size()>2?20.0:text.size()>1?16.0:13.0;
        const QRectF badge(size-width,0,width,12);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(QStringLiteral("#ED334D")));
        painter.drawRoundedRect(badge,6,6);
        auto font=painter.font();
        font.setPixelSize(text.size()>2?7:9);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(badge,Qt::AlignCenter,text);
        painter.end();
        result.addPixmap(pix);
    }
    result.setIsMask(false);
    return result;
}
}
