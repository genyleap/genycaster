#!/usr/bin/env python3
"""Exercise production cast click arbitration with actual Qt pointer delivery."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
QML = """import QtQuick
import QtQuick.Controls
import QtTest
Item {
    id: root
    width: 480; height: 440
    property bool usePlatformSelection: true
    property bool textBlock: true
    property int emojiVerticalInset: 0
    property var safeBlockData: ({text:"ordinary text and link"})
    property int textSize: 18
    property bool fontBold: false
    property bool rtlContent: false
    property int opens: 0
    property int links: 0
    property int media: 0
    property string lastCast: ""
    property var modelData: ({castId:"cast:a"})
    property bool scrollMoving: false
    function nativeMarkup() { return '<p>ordinary text <a href="https://example.test">link</a> more text</p>' }
    function bodyActivated() { root.openConversation() }
    function externalRequested(url) { ++links }
    function openRequested(id) { ++opens; lastCast = id }
    // OPEN_CONVERSATION
    QtObject {
        id: theme
        property color ink: "black"
        property color accent: "blue"
        property color primarySurfaceHover: "lightblue"
        property real typeBodySize: 18
        property real typeBodyLineHeight: 1.2
        function fontFamilyForText(text) { return "sans-serif" }
    }
    QtObject {
        id: localizationController
        function isRightToLeftText(text) { return false }
    }
    QtObject {
        id: presentationBridge
        function copyText(text) {}
    }
    // PLATFORM_TEXT
    component Excerpt:
    // RICH_TEXT
    Excerpt {
        id: excerpt
        y: 65; width: 440
        sourceText: "ordinary text https://example.test more text"
        bodyActivationEnabled: true
        onBodyActivated: root.openConversation()
        onExternalRequested: url => root.externalRequested(url)
    }
    Item {
        id: messageSurface
        x: 10; y: 135; width: 440; height: 180
        // PADDING_TAP
        Item {
            id: messageContent
            x: 20; y: 20; width: 400; height: 140
            Button { id: mediaButton; text: "media"; onClicked: ++root.media }
            Item {
                id: innerMedia
                x: 120; width: 90; height: 70
                TapHandler { onTapped: ++root.media }
            }
        }
    }
    TestCase {
        name: "CastPointerRouting"
        when: windowShown
        function anchorPoint(item) {
            for (let y=1; y<item.height; ++y)
                for (let x=1; x<item.width; ++x)
                    if (item.linkAt(x,y).length > 0) return Qt.point(x,y)
            fail("link has no hit geometry")
            return Qt.point(0,0)
        }
        function init() {
            root.opens=0; root.links=0; root.media=0
            root.scrollMoving=false; root.modelData={castId:"cast:a"}
            platformText.deselect()
            excerpt.bodyActivationEnabled=true
        }
        function test_native_plain_and_link() {
            mouseClick(platformText, 10, 10)
            compare(root.opens,1)
            compare(root.lastCast,"cast:a")
            const point=anchorPoint(platformText)
            mouseClick(platformText,point.x,point.y)
            compare(root.opens,1)
            compare(root.links,1)
        }
        function test_selection_drag_and_dismissal() {
            platformText.select(0,8)
            mouseClick(platformText, 250, 10)
            compare(root.opens,0, "dismiss selection without navigation")
            platformText.deselect()
            mouseDrag(platformText, 4, 10, 78, 0, Qt.LeftButton)
            verify(platformText.selectedText.length>0)
            compare(root.opens,0)
            platformText.deselect()
            mouseClick(platformText,10,10)
            compare(root.opens,1)
        }
        function test_hold_right_and_motion() {
            mousePress(platformText,10,10)
            wait(1200)
            mouseRelease(platformText,10,10)
            compare(root.opens,0)
            mouseClick(platformText,10,10,Qt.RightButton)
            compare(root.opens,0)
            platformSelectionMenu.close()
            root.scrollMoving=true
            mouseClick(platformText,10,10)
            compare(root.opens,0)
            root.scrollMoving=false
            root.modelData={castId:""}
            mouseClick(platformText,10,10)
            compare(root.opens,0)
        }
        function test_excerpt() {
            mouseClick(excerpt,10,10)
            compare(root.opens,1)
            const point=anchorPoint(excerpt)
            mouseClick(excerpt,point.x,point.y)
            compare(root.opens,1)
            compare(root.links,1)
            excerpt.bodyActivationEnabled=false
            mouseClick(excerpt,10,10)
            compare(root.opens,1)
        }
        function test_padding_does_not_steal_content() {
            mouseClick(messageSurface,4,4)
            compare(root.opens,1)
            mouseClick(mediaButton,10,10)
            compare(root.media,1)
            compare(root.opens,1)
            mouseClick(innerMedia,10,10)
            compare(root.media,2)
            compare(root.opens,1)
            mouseClick(messageContent,390,130)
            compare(root.opens,1)
            mouseDrag(messageSurface,4,4,100,0,Qt.LeftButton)
            compare(root.opens,1)
        }
    }
}
"""

def section(source, begin, end):
    first = source.index(begin)
    return source[first:source.index(end, first)]

def main():
    runner = os.environ.get("QML_TEST_RUNNER") or shutil.which("qmltestrunner")
    if not runner:
        raise SystemExit("Set QML_TEST_RUNNER")
    content = ROOT / "ui/components/content"
    inline = (content / "RichInlineText.qml").read_text()
    cast = (ROOT / "ui/components/feed/CastItem.qml").read_text()
    platform = section(inline, "    TextEdit {\n        id: platformText", "\n    RichInlineTextItem {")
    # Offscreen has no native popup implementation; pointer handlers unchanged.
    platform = platform.replace('popupType: Qt.platform.os === "wasm" ? Popup.Item : Popup.Native', 'popupType: Popup.Item')
    rich = (content / "RichText.qml").read_text()
    rich = rich[rich.index("Text {"):]
    padding = section(cast, "            TapHandler {\n                id: conversationPaddingTap", "\n            ColumnLayout {\n                id: messageContent")
    opening = section(cast, "    function openConversation()", "\n    function resolveScrollHost")
    with tempfile.TemporaryDirectory(prefix="genycaster-cast-click-") as tmp:
        fixture = QML.replace("    // PLATFORM_TEXT", platform).replace("    // RICH_TEXT", rich)
        fixture = fixture.replace("        // PADDING_TAP", padding).replace("    // OPEN_CONVERSATION", opening)
        Path(tmp, "tst_cast_click.qml").write_text(fixture.replace("Theme.", "theme."))
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software", QT_QUICK_CONTROLS_STYLE="Basic")
        result = subprocess.run([runner, "-input", tmp], env=env, capture_output=True, text=True, timeout=30)
        output = result.stdout + result.stderr
        print(output)
        if result.returncode or any(w in output for w in ("Binding loop detected", "ReferenceError:", "TypeError:", "QWARN")):
            raise SystemExit(1)

if __name__ == "__main__":
    main()
