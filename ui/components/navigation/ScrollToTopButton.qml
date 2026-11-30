import QtQuick
import QtQuick.Controls
import Farcaster.Client

// Viewport overlay: stays fixed above the scroll content and is only offered
// after the reader has traveled farther than a screenful.
ActionButton {
    id: control
    objectName: "scrollToTopButton"

    required property var flickable
    readonly property real distanceFromTop: flickable
                                                 ? Math.max(0, flickable.contentY - flickable.originY)
                                                 : 0
    readonly property real revealDistance: flickable
                                                   ? Math.max(640, flickable.height * 1.25)
                                                   : 640

    compact: true
    iconOnly: true
    quiet: false
    prominent: true
    iconGlyph: Theme.iconChevronUp
    text: qsTrId("genycaster.navigation.back_to_top")
    z: 40
    visible: flickable !== null && distanceFromTop > revealDistance
    enabled: visible
    opacity: visible ? 1 : 0

    readonly property real topPosition: flickable
        ? Math.min(Number(flickable.originY || 0), flickable.headerItem ? flickable.headerItem.y : Number(flickable.originY || 0)) : 0

    function finishAtTop() {
        if (!control.flickable) return
        control.flickable.positionViewAtBeginning()
        if (control.flickable.headerItem) control.flickable.contentY = control.topPosition
    }

    NumberAnimation {
        id: scrollMotion
        target: control.flickable
        property: "contentY"
        easing.type: Easing.InOutCubic
        onFinished: control.finishAtTop()
    }
    Connections {
        target: control.flickable
        ignoreUnknownSignals: true
        function onMovementStarted() { scrollMotion.stop() }
    }
    onFlickableChanged: scrollMotion.stop()
    onClicked: {
        if (!flickable) return
        scrollMotion.stop()
        flickable.cancelFlick()
        if (Theme.reduceMotion) {
            control.finishAtTop()
            return
        }
        scrollMotion.from = flickable.contentY
        scrollMotion.to = control.topPosition
        scrollMotion.duration = Math.min(850, Math.max(300, Math.round(control.distanceFromTop / 5)))
        scrollMotion.start()
    }
}
