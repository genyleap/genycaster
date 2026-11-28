#include "../../ui/app/media/android_icon.hpp"

#include <QGuiApplication>
#include <QImage>
#include <QSize>
#include <QtGlobal>
#include <QQmlEngine>
#include <QQmlContext>
#include <QQmlPropertyMap>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QQuickItem>
#include <QQmlComponent>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include <algorithm>

#include <iostream>

namespace {
int compareRhi(const QString& iconPath)
{
    QTemporaryDir fixture;
    if (!fixture.isValid()) return 9;
    QDir dir(fixture.path());
    if (!dir.mkpath("Farcaster/Client")) return 9;
    QFile module(dir.filePath("Farcaster/Client/qmldir"));
    if (!module.open(QIODevice::WriteOnly)) return 9;
    module.write("module Farcaster.Client\nsingleton Theme 1.0 Theme.qml\n");
    module.close();
    QFile theme(dir.filePath("Farcaster/Client/Theme.qml"));
    if (!theme.open(QIODevice::WriteOnly)) return 9;
    theme.write(R"QML(pragma Singleton
import QtQuick
QtObject {
    property color ink: "white"
    property real iconSize: 48
    function iconSource(name, filled) {
        return "qrc:/qt/qml/Farcaster/Client/assets/icons/genyleap/icons/" + name
    }
    function iconGlyph(name) { return "?" }
    function iconFamily(name) { return "sans-serif" }
    function iconUsesRegular(name) { return true }
}
)QML");
    theme.close();
    qmlRegisterType(QUrl::fromLocalFile(iconPath), "Fixture", 1, 0, "NativeIcon");
    std::unique_ptr<QQmlPropertyMap> renderingController{QQmlPropertyMap::create()};
    renderingController->insert("vectorRasterScale", 1.0);
    QQmlEngine engine;
    engine.addImportPath(fixture.path());
    engine.rootContext()->setContextProperty("renderingController", renderingController.get());
    engine.addImageProvider(QStringLiteral("genycaster-icons"), new NativeTintedIconProvider{});
    QQmlComponent component{&engine};
    component.setData(R"QML(
import QtQuick
import QtQuick.Effects
import Fixture 1.0
Window {
    id: root
    width: 128; height: 64
    visible: true
    color: "#203044"
    property string asset: "system/check.svg"
    property color tint: "#ed7a30"
    Image {
        id: source
        width: 48; height: 48
        source: "qrc:/qt/qml/Farcaster/Client/assets/icons/genyleap/icons/" + root.asset
        sourceSize: Qt.size(48,48)
        visible: false
        mipmap: false
        smooth: true
    }
    MultiEffect {
        x: 8; y: 8
        width: 48; height: 48
        source: source
        brightness: 1.0
        colorization: 1.0
        colorizationColor: root.tint
        autoPaddingEnabled: false
        antialiasing: true
    }
    NativeIcon {
        objectName: "testedIcon"
        x: 72; y: 8
        width: 48; height: 48
        preferredSize: 48
        text: root.asset
        color: root.tint
    }
}
)QML", QUrl{});
    if (!component.isReady()) {
        qWarning().noquote() << component.errorString();
        return 10;
    }
    std::unique_ptr<QObject> object{component.create()};
    auto* window = qobject_cast<QQuickWindow*>(object.get());
    if (!window || !QTest::qWaitFor([&] { return window->isExposed(); }, 3000))
        return 11;
    auto* renderer = window->findChild<QQuickItem*>("semanticIconRenderer");
    if (!renderer || !renderer->property("item").value<QObject*>()) return 15;
    const auto* imageNode = renderer->property("item").value<QObject*>();
    if (!imageNode->property("source").toUrl().toString().startsWith("image://genycaster-icons/")) return 16;
    int worst = 0;
    for (const auto& asset : {QStringLiteral("system/check.svg"), QStringLiteral("brands/geny.svg")}) {
        window->setProperty("asset", asset);
        for (const auto& tint : {QColor("#ed7a30"), QColor("#ffffff"), QColor("#171c2a"), QColor("#80ed7a30")}) {
            window->setProperty("tint", tint);
            QTest::qWait(100);
            const auto* node = renderer->property("item").value<QObject*>();
            if (!node) return 15;
            const bool native = node->property("source").toUrl().toString().startsWith("image://genycaster-icons/");
            if (native != (tint.alpha() == 255)) return 16;
            const auto image = window->grabWindow();
            if (image.size() != QSize(128, 64)) return 12;
            int maxDelta = 0, changed = 0, nonblank = 0;
            const auto background = image.pixelColor(0,0);
            for (int y=8; y<56; ++y) {
                for (int x=8; x<56; ++x) {
                    const auto a = image.pixelColor(x,y), b = image.pixelColor(x+64,y);
                    if (a != background) ++nonblank;
                    const int delta = std::max({std::abs(a.red()-b.red()), std::abs(a.green()-b.green()), std::abs(a.blue()-b.blue())});
                    maxDelta = std::max(maxDelta, delta);
                    if (delta>2) ++changed;
                }
            }
            qInfo() << "Icon RHI" << asset << tint.name(QColor::HexArgb)
                    << "maxDelta" << maxDelta << "pixelsOver2" << changed
                    << "nonblank" << nonblank;
            if (nonblank < 50) return 13;
            // Opaque icons use the native path; semitransparent colors retain
            // the legacy effect. Both must match the former appearance.
            worst = std::max(worst, maxDelta);
        }
    }
    return worst <= 2 ? 0 : 14;
}
}

int main(int argc, char* argv[])
{
    QGuiApplication application{argc, argv};
    if (application.arguments().contains(QStringLiteral("--compare-rhi"))) {
        if (application.arguments().size() != 3) return 8;
        return compareRhi(application.arguments().at(2));
    }
    NativeTintedIconProvider provider{};
    QSize reported{};
    const QImage tinted = provider.requestImage(
        QStringLiteral("system/check.svg?color=%23ff0000"),
        &reported, QSize{96, 96});
    if (tinted.isNull() || reported != QSize{96, 96}) {
        std::cerr << "Bundled icon rendering failed\n";
        return 1;
    }
    int transparentPixels = 0;
    int tintedPixels = 0;
    for (int y = 0; y < tinted.height(); ++y) {
        for (int x = 0; x < tinted.width(); ++x) {
            const QColor pixel = tinted.pixelColor(x, y);
            if (pixel.alpha() == 0) ++transparentPixels;
            if (pixel.alpha() > 80 && pixel.red() > 180
                && pixel.green() < 50 && pixel.blue() < 50) {
                ++tintedPixels;
            }
        }
    }
    if (transparentPixels < 100 || tintedPixels < 100) {
        std::cerr << "Icon is a solid quad or tint was lost: transparent="
                  << transparentPixels << ", colored=" << tintedPixels << '\n';
        return 2;
    }
    const QImage brand = provider.requestImage(
        QStringLiteral("brands/geny.svg?color=%23ffffff"),
        nullptr, QSize{64, 64});
    if (brand.isNull() || brand.pixelColor(0, 0).alpha() != 0) {
        std::cerr << "Brand SVG must render without a filled rectangle\n";
        return 5;
    }
    if (!provider.requestImage(QStringLiteral("../private.svg?color=%23fff"),
                               nullptr, QSize{48, 48}).isNull()) {
        std::cerr << "SVG provider accepted a traversal path\n";
        return 3;
    }
    if (!provider.requestImage(QStringLiteral("nonexistent.svg?color=%23fff"),
                               nullptr, QSize{48, 48}).isNull()) {
        std::cerr << "SVG provider accepted a missing resource\n";
        return 4;
    }
    std::cout << "Icon transparency/tint/local-resource boundaries passed\n";
    return 0;
}
