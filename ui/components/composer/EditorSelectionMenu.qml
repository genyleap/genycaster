import QtQuick
import QtQuick.Controls
import Farcaster.Client

Menu {
    id: root
    required property var editor
    readonly property bool editable: !!editor && editor.enabled && !editor.readOnly
    readonly property bool sensitive: !editor || (editor.inputMethodHints & Qt.ImhSensitiveData) !== 0
        || (editor.echoMode !== undefined && editor.echoMode !== TextInput.Normal)
    readonly property bool hasSelection: !!editor && editor.selectionStart !== editor.selectionEnd

    // Native where the QPA plugin implements it; themed Popup.Item fallback
    // where the platform does not. WASM retains its real DOM editing surface.
    popupType: Theme.mode === "system" && Qt.platform.os !== "wasm"
        ? Popup.Native : Popup.Item
    width: Theme.scaleUi(220)
    padding: Theme.space1
    background: Superellipse {
        fillColor: Theme.surfaceRaised
        curveDepth: Theme.curveContainer
        borderColor: Theme.borderMuted
        borderWidth: 1
    }
    delegate: MenuItem {
        id: entry
        implicitHeight: Theme.scaleUi(42)
        contentItem: Text {
            text: entry.text
            font.family: Theme.fontFamilyForText(text)
            font.pixelSize: Theme.typeBodySize
            color: entry.enabled ? Theme.ink : Theme.inkMuted
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Superellipse {
            fillColor: entry.highlighted ? Theme.surfaceHover : "transparent"
            curveDepth: Theme.curveControl
        }
    }
    Action {
        text: qsTrId("genycaster.editor.undo")
        enabled: root.editable && root.editor.canUndo
        onTriggered: root.editor.undo()
    }
    Action {
        text: qsTrId("genycaster.editor.redo")
        enabled: root.editable && root.editor.canRedo
        onTriggered: root.editor.redo()
    }
    MenuSeparator {}
    Action {
        text: qsTrId("genycaster.editor.cut")
        enabled: root.editable && root.hasSelection && !root.sensitive
        onTriggered: root.editor.cut()
    }
    Action {
        text: qsTrId("genycaster.editor.copy")
        enabled: root.hasSelection && !root.sensitive
        onTriggered: root.editor.copy()
    }
    Action {
        text: qsTrId("genycaster.editor.paste")
        enabled: root.editable && (root.editor.canPaste || Qt.platform.os === "wasm")
        onTriggered: root.editor.requestClipboardPaste()
    }
    Action {
        text: qsTrId("genycaster.cast.delete")
        enabled: root.editable && root.hasSelection
        onTriggered: root.editor.remove(root.editor.selectionStart, root.editor.selectionEnd)
    }
    MenuSeparator {}
    Action {
        text: qsTrId("genycaster.editor.select_all")
        enabled: !!root.editor && root.editor.length > 0
        onTriggered: root.editor.selectAll()
    }
}
