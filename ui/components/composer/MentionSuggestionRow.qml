import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Farcaster.Client

// Shared visual contract for the native popup and browser suggestion rail.
// The owner holds the single active index; hover never paints a second row.
ItemDelegate {
    id: row
    required property var profile
    property bool activeSuggestion: false
    property bool pointerFeedback: true
    property int avatarExtent: Theme.scaleUi(32)
    signal engaged()

    readonly property string accountHandle: "@" + String(profile.username || "")
    readonly property string accountName: String(profile.displayName || profile.username || "")

    focusPolicy: Qt.NoFocus
    hoverEnabled: pointerFeedback
    highlighted: activeSuggestion
    padding: Theme.space1
    leftPadding: Theme.space2
    rightPadding: Theme.space2
    spacing: Theme.space2
    Accessible.name: accountName + ", " + accountHandle
    onHoveredChanged: if (hovered) engaged()
    onPressedChanged: if (pressed) engaged()

    // No per-row fade: a fast pointer sweep must not leave highlighted trails.
    background: Superellipse {
        curveDepth: Theme.curveCompact
        borderWidth: 0
        fillColor: row.down ? Theme.surfacePressed
                        : row.activeSuggestion ? Theme.surfaceSelected : "transparent"
    }

    contentItem: RowLayout {
        spacing: Theme.space2
        layoutDirection: Theme.uiDirection

        Avatar {
            avatarSize: row.avatarExtent
            Layout.preferredWidth: row.avatarExtent
            Layout.preferredHeight: row.avatarExtent
            Layout.minimumWidth: row.avatarExtent
            Layout.minimumHeight: row.avatarExtent
            Layout.maximumWidth: row.avatarExtent
            Layout.maximumHeight: row.avatarExtent
            Layout.alignment: Qt.AlignVCenter
            sourceUrl: String(row.profile.avatarUrl || "")
            displayName: row.accountName
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.alignment: Qt.AlignVCenter
            spacing: 0

            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: row.accountName
                textFormat: Text.PlainText
                font.family: Theme.fontFamilyForText(text)
                font.pixelSize: Theme.typeLabelSize
                font.weight: Theme.weightDemiBold
                color: Theme.ink
                horizontalAlignment: Theme.textStartAlignment
                wrapMode: Text.NoWrap
                elide: Text.ElideRight
                maximumLineCount: 1
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                text: row.accountHandle
                textFormat: Text.PlainText
                font.family: Theme.latinFontFamily
                font.pixelSize: Theme.typeCaptionSize
                font.weight: Theme.weightRegular
                color: Theme.inkMuted
                // Align both labels to the same UI edge; handles are LTR.
                horizontalAlignment: Theme.textStartAlignment
                wrapMode: Text.NoWrap
                elide: Text.ElideRight
                maximumLineCount: 1
            }
        }
    }
}
