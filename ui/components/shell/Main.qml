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
    readonly property bool nativeMobile: Theme.nativeMobile
    readonly property bool nativeDesktop: Qt.platform.os === "windows"
                                          || Qt.platform.os === "osx"
                                          || Qt.platform.os === "linux"
    // Default to a three-column desktop workspace when the monitor allows
    // it: navigation, cast feed and widgets are visible from first launch.
    // Keep smaller monitors within their available work area.
    width: nativeDesktop
           ? Math.min(1560, Screen.desktopAvailableWidth > 0
                      ? Math.max(360, Screen.desktopAvailableWidth - 48) : 1560)
           : nativeMobile ? Screen.width : 430
    height: nativeDesktop
            ? Math.min(940, Screen.desktopAvailableHeight > 0
                       ? Math.max(640, Screen.desktopAvailableHeight - 48) : 940)
            : nativeMobile ? Screen.height : 860
    // Only resizable desktop windows have a minimum size. A gesture bar or
    // software keyboard can reduce mobile and browser viewports below 640dp.
    minimumWidth: nativeDesktop ? 360 : 0
    minimumHeight: nativeDesktop ? 640 : 0
    // On iOS FullScreen explicitly hides the native status bar. Request
    // the full scene client area instead, keeping the native system chrome.
    // ApplicationWindow owns the safe-area padding for its contentItem.
    // UIKit remains responsible for iPadOS scene size and multitasking.
    flags: Qt.platform.os === "ios" ? Qt.Window | Qt.ExpandedClientAreaHint : Qt.Window
    // AutomaticVisibility selects the platform window state, but does not
    // replace the explicit visible request during QML construction.
    visible: true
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

    // The shell tree can exist before the local account/Setup decision is
    // known. Keep the startup surface until both are actually presentable.
    readonly property bool nativeStartup: nativeDesktop || nativeMobile
    readonly property bool startupPending: nativeStartup
        && (!shellLoader || shellLoader.status !== Loader.Ready
            || !presentationBridge.authenticationStateObserved)
    readonly property bool animateStartup: nativeStartup && Qt.platform.os !== "android"
    readonly property int startupEntranceDuration: Theme.reduceMotion ? 0 : 300
    readonly property int startupExitDuration: Theme.reduceMotion ? 0 : 240
    property bool startupRuntimeFailed: false
    readonly property bool startupFailed: startupRuntimeFailed || (!!shellLoader && shellLoader.status === Loader.Error)
    Connections {
        target: presentationBridge
        enabled: rootWindow.nativeStartup
        function onRuntimeStateChanged() {
            if (!presentationBridge.authenticationStateObserved)
                rootWindow.startupRuntimeFailed = !presentationBridge.runtimeReady
        }
    }

    // Every native target presents the lightweight branded surface while
    // the shell and local account state settle. Diagnostics deliberately
    // construct synchronously because they inspect the initial object tree.
    Loader {
        id: shellLoader
        anchors.fill: parent
        asynchronous: rootWindow.nativeStartup && (typeof synchronousShellDiagnostics === "undefined" || !synchronousShellDiagnostics)
        visible: status === Loader.Ready
        enabled: !rootWindow.startupPending && (!startupSurface || !startupSurface.visible)
        sourceComponent: Component {
            AppShell { }
        }
        onLoaded: {
            if (rootWindow.nativeStartup)
                console.info("Genycaster startup: shell ready")
        }
        onStatusChanged: {
            if (status === Loader.Error)
                console.error("Genycaster startup: unable to construct AppShell")
        }
    }

    Rectangle {
        id: startupSurface
        anchors.fill: parent
        z: 10001
        objectName: "nativeStartupSurface"
        // Keep the same cover in the scene until the ready shell is visible
        // through its exit fade. Android’s sticky native overlay owns its fade.
        opacity: rootWindow.startupPending ? 1 : 0
        visible: rootWindow.startupPending || opacity > 0
        Behavior on opacity {
            enabled: rootWindow.animateStartup && !Theme.reduceMotion
            NumberAnimation { duration: rootWindow.startupExitDuration; easing.type: Easing.OutCubic }
        }
        MouseArea { anchors.fill: parent; enabled: parent.visible }
        color: Theme.background
        Image {
            id: startupLogo
            anchors.centerIn: parent
            width: 96
            height: 96
            sourceSize.width: Math.ceil(width * Screen.devicePixelRatio)
            sourceSize.height: Math.ceil(height * Screen.devicePixelRatio)
            // Android uses Qt’s sticky native splash, not a second QML logo.
            // On failure the native overlay is released to this diagnostic surface.
            source: rootWindow.nativeStartup && (Qt.platform.os !== "android" || rootWindow.startupFailed)
                ? "qrc:/qt/qml/Farcaster/Client/assets/branding/genycaster-launch.svg" : ""
            fillMode: Image.PreserveAspectFit
            // iOS hands off from an already-visible system launch asset;
            // never flash it away just to replay the entrance animation.
            Component.onCompleted: {
                if (rootWindow.animateStartup && !Theme.reduceMotion && rootWindow.startupPending)
                    logoEntrance.start()
            }
            ParallelAnimation {
                id: logoEntrance
                NumberAnimation {
                    target: startupLogo; property: "opacity"
                    from: Qt.platform.os === "ios" ? 0.9 : 0
                    to: 1; duration: rootWindow.startupEntranceDuration
                    easing.type: Easing.OutCubic
                }
                NumberAnimation {
                    target: startupLogo; property: "scale"
                    from: Qt.platform.os === "ios" ? 0.97 : 0.88
                    to: 1; duration: rootWindow.startupEntranceDuration
                    easing.type: Easing.OutCubic
                }
            }
        }
        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.verticalCenter
            anchors.topMargin: 64
            width: Math.max(0, parent.width - Theme.space6 * 2)
            visible: rootWindow.startupRuntimeFailed
                     || (!!shellLoader && shellLoader.status === Loader.Error)
            text: presentationBridge.diagnosticText.length > 0
                  ? presentationBridge.diagnosticText
                  : qsTrId("genycaster.bridge.local_runtime_unavailable")
            color: Theme.textSecondary
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }
    }
}
