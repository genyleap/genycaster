import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Window
import Farcaster.Client

Control {
    id: root

    /** Semantic icon name from Theme, for example Theme.iconHome. */
    property string text: ""
    property alias glyph: root.text
    property color color: Theme.ink
    property bool filled: false
    /** Exact visual size for role-specific icons; zero uses the design-system default. */
    property real preferredSize: 0
    readonly property url source: Theme.iconSource(root.text, root.filled)
    readonly property bool useAndroidRaster: Qt.platform.os === "android"
    // RHI pixel comparisons qualify opaque tinting only. Keep the existing
    // MultiEffect semantics for translucent desktop tints and all browser
    // icons. Android already uses the alpha-aware native provider.
    readonly property bool useNativeRaster: root.useAndroidRaster
        || (Qt.platform.os !== "wasm" && root.color.a === 1)
    readonly property string iconRelativePath: {
        const prefix = "qrc:/qt/qml/Farcaster/Client/assets/icons/genyleap/icons/"
        const value = root.source.toString()
        return value.startsWith(prefix) ? value.substring(prefix.length) : ""
    }
    readonly property real iconPixelSize: root.preferredSize > 0 ? root.preferredSize : Theme.iconSize
    readonly property int rasterSize: Math.max(16, Math.ceil(root.iconPixelSize
        * Math.max(1, Screen.devicePixelRatio) * renderingController.vectorRasterScale))

    implicitWidth: Math.max(22, Math.ceil(root.iconPixelSize + 2))
    implicitHeight: implicitWidth
    padding: 0
    background: null

    contentItem: Item {
        // Instantiate only the renderer that can actually be used. Native
        // icons are standard cached image nodes (no colorization effect).
        Loader {
            id: iconRenderer
            objectName: "semanticIconRenderer"
            anchors.centerIn: parent
            width: root.iconPixelSize
            height: root.iconPixelSize
            active: root.source.toString().length > 0
            sourceComponent: root.useNativeRaster ? nativeIconComponent : portableIconComponent
        }

        Component {
            id: nativeIconComponent
            Image {
                source: root.iconRelativePath.length > 0
                    ? "image://genycaster-icons/" + root.iconRelativePath
                        + "?color=" + encodeURIComponent(root.color.toString()) : ""
                sourceSize.width: root.rasterSize
                sourceSize.height: root.rasterSize
                fillMode: Image.PreserveAspectFit
                asynchronous: false
                cache: true
                smooth: true
                mipmap: false
            }
        }

        Component {
            id: portableIconComponent
            Item {
                Image {
                    id: vectorSource
                    anchors.fill: parent
                    source: root.source
                    sourceSize.width: root.rasterSize
                    sourceSize.height: root.rasterSize
                    fillMode: Image.PreserveAspectFit
                    asynchronous: false
                    cache: true
                    smooth: true
                    mipmap: false
                    visible: false
                }
                MultiEffect {
                    anchors.fill: parent
                    source: vectorSource
                    brightness: 1.0
                    colorization: 1.0
                    colorizationColor: root.color
                    autoPaddingEnabled: false
                    antialiasing: true
                }
            }
        }

        Text {
            anchors.fill: parent
            visible: root.source.toString().length === 0
                     || (root.useNativeRaster && (root.iconRelativePath.length === 0
                         || (iconRenderer.item && iconRenderer.item.status === Image.Error)))
            text: Theme.iconGlyph(root.text)
            color: root.color
            font.family: Theme.iconFamily(root.text)
            font.styleName: Theme.iconUsesRegular(root.text) ? "Regular" : "Solid"
            font.weight: Theme.iconUsesRegular(root.text) ? Font.Normal : Font.Black
            font.pixelSize: Math.round(root.iconPixelSize * 0.82)
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            renderType: Text.NativeRendering
            antialiasing: true
        }
    }
}
