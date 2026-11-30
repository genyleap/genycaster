#!/usr/bin/env python3
"""Instantiate production Main.qml with isolated presentation stand-ins."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "ui/components/shell/Main.qml"
THEME = """pragma Singleton
import QtQuick
QtObject {
    property string fontFamily: "sans-serif"
    property int typeBodySize: 14
    property int space6: 24
    property color background: "white"
    property color ink: "black"
    property color surface: "white"
    property color surfaceMuted: "lightgray"
    property color primaryFill: "blue"
    property color accentInk: "white"
    property color inkMuted: "gray"
    property color textSecondary: "gray"
}
"""
BRIDGE = """    property QtObject presentationBridge: QtObject {
        property bool authenticationStateObserved: true
        property bool runtimeReady: true
        property string diagnosticText: ""
        signal runtimeStateChanged()
    }
"""
TEST = """import QtQuick
import QtQuick.Window
import QtTest
TestCase {
    name: "MainWindowStartup"
    function test_visibility() {
        const component = Qt.createComponent("Main.qml")
        compare(component.status, Component.Ready, component.errorString())
        const window = component.createObject(null)
        verify(window !== null)
        tryCompare(window, "visible", true, 2000)
        verify(window.visibility !== Window.Hidden)
        tryCompare(window, "isReady", true)
        window.hide()
        tryCompare(window, "visible", false)
        window.show()
        tryCompare(window, "visible", true)
        window.destroy()
    }
}
"""


def main():
    runner = (sys.argv[1] if len(sys.argv) > 1 else
              os.environ.get("QML_TEST_RUNNER") or shutil.which("qmltestrunner"))
    if not runner:
        raise SystemExit("Set QML_TEST_RUNNER")
    with tempfile.TemporaryDirectory(prefix="genycaster-main-window-") as temporary:
        path = Path(temporary)
        module = path / "Farcaster/Client"
        module.mkdir(parents=True)
        (module / "qmldir").write_text(
            "module Farcaster.Client\nsingleton Theme 1.0 Theme.qml\n"
            "AppShell 1.0 AppShell.qml\n")
        (module / "Theme.qml").write_text(THEME)
        (module / "AppShell.qml").write_text(
            "import QtQuick\nItem { readonly property bool isReady: true }\n")
        source = SOURCE.read_text()
        marker = '    objectName: "rootWindow"\n'
        assert marker in source
        (path / "Main.qml").write_text(source.replace(marker, marker + BRIDGE, 1))
        (path / "tst_main.qml").write_text(TEST)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
                   QT_QUICK_CONTROLS_STYLE="Basic")
        result = subprocess.run([runner, "-import", temporary, "-input", temporary],
                                env=env, capture_output=True, text=True, timeout=15)
        output = result.stdout + result.stderr
        print(output)
        if result.returncode or any(warning in output for warning in
                ("Conflicting properties", "ReferenceError:", "TypeError:", "Unable to assign")):
            raise SystemExit(1)


if __name__ == "__main__":
    main()
