import QtQuick
import Farcaster.Client

Text {
    id: root

    property string sourceText: ""
    property int textSize: Theme.typeBodySize
    property real textLineHeight: Theme.typeBodyLineHeight
    property bool forceLeftToRight: false
    property bool forceRightToLeft: false

    signal externalRequested(string url)
    signal bodyActivated()
    // Published excerpts opt in. Other labels/previews keep their existing
    // link-only pointer behavior.
    property bool bodyActivationEnabled: false

    readonly property int effectiveTextDirection: forceLeftToRight ? Qt.LeftToRight
                                                  : forceRightToLeft ? Qt.RightToLeft
                                                  : (localizationController.isRightToLeftText(sourceText) ? Qt.RightToLeft : Qt.LeftToRight)

    function escapeHtml(value) {
        return String(value)
            .replace(/&/g, "&amp;")
            .replace(/</g, "&lt;")
            .replace(/>/g, "&gt;")
            .replace(/\"/g, "&quot;")
    }

    function styledText(value) {
        const input = String(value || "")
        const tokenPattern = /(https?:\/\/[^\s<]+)|(@fid:[1-9][0-9]*)|(@[A-Za-z0-9_]+(?:[.-][A-Za-z0-9_]+)*)|([#$][A-Za-z][A-Za-z0-9_]*)|(\/[A-Za-z0-9_-]+)/g
        let result = ""
        let offset = 0
        let match
        while ((match = tokenPattern.exec(input)) !== null) {
            if (match.index > 0 && /[\w@./$#]/.test(input[match.index - 1])) continue
            result += escapeHtml(input.substring(offset, match.index))
            const token = match[0]
            if (token.startsWith("http://") || token.startsWith("https://")) {
                const escaped = escapeHtml(token)
                result += "<a href=\"" + escaped + "\" style=\"color:" + Theme.accent + ";text-decoration:none\">&#x2066;" + escaped + "&#x2069;</a>"
            } else if (token.startsWith("@")) {
                result += "<a href=\"" + escapeHtml(token) + "\" style=\"color:" + Theme.accent + ";text-decoration:none\">" + escapeHtml(token) + "</a>"
            } else {
                result += "<span style=\"color:" + Theme.accent + "\">&#x2066;" + escapeHtml(token) + "&#x2069;</span>"
            }
            offset = match.index + token.length
        }
        result += escapeHtml(input.substring(offset))
        return result.replace(/\n/g, "<br>")
    }

    text: styledText(root.sourceText)
    textFormat: Text.RichText
    color: Theme.ink
    font.family: Theme.fontFamilyForText(sourceText)
    font.pixelSize: root.textSize
    lineHeight: root.textLineHeight
    wrapMode: Text.Wrap
    LayoutMirroring.enabled: false
    horizontalAlignment: effectiveTextDirection === Qt.RightToLeft ? Text.AlignRight : Text.AlignLeft
    onLinkActivated: link => root.externalRequested(link)

    TapHandler {
        enabled: root.bodyActivationEnabled
        acceptedButtons: Qt.LeftButton
        gesturePolicy: TapHandler.DragThreshold
        property bool blocked: false
        onPressedChanged: if (pressed)
            blocked = root.linkAt(point.position.x, point.position.y).length > 0
        onLongPressed: blocked = true
        onTapped: (eventPoint, button) => {
            if (!blocked && root.linkAt(eventPoint.position.x, eventPoint.position.y).length === 0)
                root.bodyActivated()
        }
    }
}
