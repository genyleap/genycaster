import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Farcaster.Client

Switch {
    id: control

    property string description: ""
    property string leadingGlyph: ""
    property bool wrapTitle: false

    implicitHeight: Math.max(Theme.touchTarget, switchRow.implicitHeight + Theme.space2)
    hoverEnabled: true
    leftPadding: Theme.space2
    rightPadding: Theme.space2
    topPadding: Theme.space1
    bottomPadding: Theme.space1
    indicator: null
    Accessible.name: text
    Accessible.description: description
    containmentMask: background
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true
    scale: control.down ? 0.992 : 1.0
    opacity: control.enabled ? 1.0 : 0.58

    Behavior on scale {
        NumberAnimation { duration: Theme.motionFast; easing.type: Easing.OutCubic }
    }

    contentItem: RowLayout {
        id: switchRow
        spacing: Theme.space3
        layoutDirection: Theme.uiDirection

        Superellipse {
            visible: control.leadingGlyph.length > 0
            Layout.preferredWidth: Theme.scaleUi(36)
            Layout.preferredHeight: Theme.scaleUi(36)
            Layout.alignment: Qt.AlignVCenter
            fillColor: control.checked && control.enabled ? Theme.primarySurface : Theme.surfacePressed
            borderWidth: Theme.strokeHairline
            borderColor: control.checked && control.enabled ? Theme.accent : Theme.borderSubtle
            curveDepth: Theme.curveCompact
            Behavior on fillColor { ColorAnimation { duration: Theme.motionFast } }
            Behavior on borderColor { ColorAnimation { duration: Theme.motionFast } }

            Icon {
                anchors.centerIn: parent
                text: control.leadingGlyph
                preferredSize: Theme.iconSizeSmall
                color: !control.enabled ? Theme.inkDisabled : control.checked ? Theme.accent : Theme.inkMuted
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 1

            Label {
                Layout.fillWidth: true
                text: control.text
                color: control.enabled ? Theme.ink : Theme.inkDisabled
                font.family: Theme.fontFamily
                font.pixelSize: Theme.typeLabelSize
                font.weight: Theme.weightMedium
                horizontalAlignment: Theme.textStartAlignment
                wrapMode: control.wrapTitle ? Text.Wrap : Text.NoWrap
                elide: control.wrapTitle ? Text.ElideNone : Text.ElideRight
            }

            Label {
                visible: control.description.length > 0
                Layout.fillWidth: true
                text: control.description
                color: control.enabled ? Theme.inkMuted : Theme.inkDisabled
                font.family: Theme.fontFamily
                font.pixelSize: Theme.typeCaptionSize
                horizontalAlignment: Theme.textStartAlignment
                wrapMode: Text.Wrap
            }
        }

        Item {
            Layout.preferredWidth: 44
            Layout.preferredHeight: 26
            Layout.alignment: Qt.AlignVCenter

            NeonSurface {
                anchors.fill: parent
                interactive: control.enabled
                ambientNeon: control.checked
                inverted: control.checked
                externalHovered: control.hovered
                neonStrength: Theme.neonControlStrength
                neonColor: control.checked ? Qt.rgba(1, 1, 1, 0.20)
                                           : "transparent"
                fillColor: !control.enabled ? Theme.surfacePressed
                           : control.checked ? Theme.primaryFill
                           : control.hovered ? Theme.surfacePressed : Theme.surfaceMuted
                borderWidth: control.checked ? 0 : 1
                borderColor: Theme.borderStrong
                curveDepth: height / 2
            }

            Superellipse {
                width: 20
                height: 20
                exponent: 2.01
                curveDepth: width / 2
                y: 3
                x: Theme.rtl
                   ? (control.checked ? 3 : parent.width - width - 3)
                   : (control.checked ? parent.width - width - 3 : 3)
                fillColor: Theme.inkInverse
                borderWidth: control.checked ? 0 : 1
                borderColor: Theme.borderMuted
                elevation: control.enabled ? Theme.elevationControl : Theme.elevationNone
                shadowOpacityScale: control.down ? 0.45 : 0.82

                Behavior on x {
                    NumberAnimation { duration: Theme.motionStandard; easing.type: Easing.OutCubic }
                }
            }
        }
    }

    background: Superellipse {
        fillColor: control.hovered || Theme.keyboardFocusVisible(control) ? Theme.castHover : "transparent"
        borderWidth: Theme.keyboardFocusVisible(control) ? 2 : 0
        borderColor: Theme.focus
        curveDepth: Theme.curveControl
        shadowColor: Theme.keyboardFocusVisible(control) ? Theme.focusHalo : Theme.shadow
        Behavior on fillColor { ColorAnimation { duration: Theme.motionFast } }
    }
}
