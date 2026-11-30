import QtQuick
import QtQuick.Controls
import QtQuick.Window
import Farcaster.Client

ApplicationWindow {
    id: rootWindow
    objectName: "rootWindow"

    // The same QML entrypoint is used on all platforms. Desktop should
    // launch as a desktop application, not with the phone-sized 430x860
    // canvas. Size only the initial window; normal user resize breaks the
    // bindings and is never overridden by a resize handler or timer.
    readonly property bool nativeDesktop: Qt.platform.os === "windows"
                                          || Qt.platform.os === "osx"
                                          || Qt.platform.os === "linux"
    // Default to a three-column desktop workspace when the monitor allows
    // it: navigation, cast feed and widgets are visible from first launch.
    // Keep smaller monitors within their available work area.
    width: nativeDesktop
           ? Math.min(1560, Screen.desktopAvailableWidth > 0
                      ? Math.max(360, Screen.desktopAvailableWidth - 48) : 1560)
           : Qt.platform.os === "ios" ? Screen.width : 430
    height: nativeDesktop
            ? Math.min(940, Screen.desktopAvailableHeight > 0
                       ? Math.max(640, Screen.desktopAvailableHeight - 48) : 940)
            : Qt.platform.os === "ios" ? Screen.height : 860
    // Only resizable desktop windows have a minimum size. A gesture bar or
    // software keyboard can reduce mobile and browser viewports below 640dp.
    minimumWidth: nativeDesktop ? 360 : 0
    minimumHeight: nativeDesktop ? 640 : 0
    // On iOS FullScreen explicitly hides the native status bar. Request
    // the full scene client area instead, keeping the native system chrome.
    // ApplicationWindow owns the safe-area padding for its contentItem.
    // UIKit remains responsible for iPadOS scene size and multitasking.
    flags: Qt.platform.os === "ios" ? Qt.Window | Qt.ExpandedClientAreaHint : Qt.Window
    visibility: Qt.platform.os === "ios" ? Window.Maximized : Window.AutomaticVisibility
    color: Theme.background
    title: qsTrId("genycaster.app.genycaster")
    font.family: Theme.fontFamily
    font.pixelSize: Theme.typeBodySize

    // Geometry is directed explicitly by the reusable UI components.
    // Do not globally mirror the tree: several content surfaces intentionally
    // keep their own bidi direction, and global mirroring would double-flip
    // RowLayout.layoutDirection and explicit text alignment.
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    palette.window: Theme.background
    palette.windowText: Theme.ink
    palette.base: Theme.surface
    palette.alternateBase: Theme.surfaceMuted
    palette.text: Theme.ink
    palette.button: Theme.surface
    palette.buttonText: Theme.ink
    palette.highlight: Theme.primaryFill
    palette.highlightedText: Theme.accentInk
    palette.placeholderText: Theme.inkMuted

    readonly property bool isReady: !!shellLoader && !!shellLoader.item && shellLoader.item.isReady

    // On iOS, incubate the large shell in event-loop slices. A lightweight
    // first frame uses the same mark as UIKit rather than a blank window.
    // Other platforms retain synchronous shell construction.
    Loader {
        id: shellLoader
        anchors.fill: parent
        asynchronous: Qt.platform.os === "ios"
        visible: status === Loader.Ready
        sourceComponent: Component {
            AppShell { }
        }
        onLoaded: {
            if (Qt.platform.os === "ios")
                console.info("Genycaster startup: shell ready")
        }
        onStatusChanged: {
            if (status === Loader.Error)
                console.error("Genycaster startup: unable to construct AppShell")
        }
    }

    Image {
        anchors.centerIn: parent
        width: 96
        height: 96
        sourceSize.width: 288
        sourceSize.height: 288
        source: Qt.platform.os === "ios" && shellLoader && shellLoader.status !== Loader.Ready
                ? "qrc:/qt/qml/Farcaster/Client/assets/branding/genycaster-launch.svg" : ""
        visible: source.toString().length > 0
        fillMode: Image.PreserveAspectFit
    }
}
