import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

const qml = readFileSync(new URL("../../ui/components/shell/Main.qml", import.meta.url), "utf8");

const extract = (start, end) => {
    const a = qml.indexOf(start);
    const b = qml.indexOf(end, a + start.length);
    assert.ok(a >= 0 && b > a, "QML sizing expression exists");
    return qml.slice(a + start.length, b).trim();
};
const nativeDesktopExpr = extract(
    "    readonly property bool nativeDesktop: ",
    "\n    // Default to a three-column desktop workspace"
);
const widthExpr = extract("    width: ", "\n    height: ");
const heightExpr = extract("    height: ", "\n    //");
const nativeDesktop = new Function("Qt", "return (" + nativeDesktopExpr + ")");
const initialWidth = new Function("nativeDesktop", "Screen", "nativeMobile", "return (" + widthExpr + ")");
const initialHeight = new Function("nativeDesktop", "Screen", "nativeMobile", "return (" + heightExpr + ")");

test("native Windows, macOS and Linux launch with desktop layout", () => {
    for (const os of ["windows", "osx", "linux"]) {
        assert.equal(nativeDesktop({ platform: { os } }), true);
        const width = initialWidth(true, { desktopAvailableWidth: 1920 });
        const height = initialHeight(true, { desktopAvailableHeight: 1080 });
        assert.deepEqual([width, height], [1560, 940]);
        assert.ok(width > 720, "not mistaken for mobile shell at launch");
    }
});

test("window fits the available desktop geometry without changing user resize", () => {
    for (const width of [800, 1024, 1280, 1366, 1440, 1920, 3840]) {
        const initial = initialWidth(true, { desktopAvailableWidth: width });
        assert.ok(initial <= width - 48 && initial >= 360);
    }
    for (const height of [720, 768, 900, 1080, 2160]) {
        const initial = initialHeight(true, { desktopAvailableHeight: height });
        assert.ok(initial <= height - 48 && initial >= 640);
    }
    assert.doesNotMatch(qml, /onWidthChanged\s*:|onHeightChanged\s*:/);
});

test("Android and iOS use the real screen size while the browser keeps its initial viewport", () => {
    const theme = readFileSync(new URL("../../ui/theme/Theme.qml", import.meta.url), "utf8");
    const mobileExpr = theme.match(/readonly property bool nativeMobile: (.+)/)[1];
    const nativeMobile = new Function("Qt", "return (" + mobileExpr + ")");
    for (const os of ["android", "ios", "wasm"]) {
        const Qt = { platform: { os } };
        assert.equal(nativeDesktop(Qt), false);
        const mobile = nativeMobile(Qt);
        assert.equal(mobile, os !== "wasm");
        assert.equal(initialWidth(false, { width: 412 }, mobile), mobile ? 412 : 430);
        assert.equal(initialHeight(false, { height: 915 }, mobile), mobile ? 915 : 860);
    }
    assert.match(qml, /minimumWidth: nativeDesktop \? 360 : 0/);
    assert.match(qml, /minimumHeight: nativeDesktop \? 640 : 0/);
});

test("iOS expands the native scene without hiding system chrome", () => {
    for (const [width, height] of [[402, 874], [820, 1180], [1180, 820]]) {
        assert.equal(initialWidth(false, { width }, true), width);
        assert.equal(initialHeight(false, { height }, true), height);
    }
    assert.match(qml, /visibility: Qt\.platform\.os === "ios" \? Window\.Maximized : Window\.AutomaticVisibility/);
    assert.doesNotMatch(qml, /onWidthChanged\s*:|onHeightChanged\s*:/);
});

test("only iOS requests maximized expanded client area by default", () => {
    const expression = extract("    visibility: ", "\n    color:");
    const flagExpression = extract("    flags: ", "\n    // AutomaticVisibility");
    const flags = new Function("Qt", "return (" + flagExpression + ")");
    const Window = { Maximized: 4, AutomaticVisibility: 1 };
    const visibility = new Function("Qt", "Window", "return (" + expression + ")");
    for (const os of ["ios", "android", "osx", "windows", "linux", "wasm"]) {
        assert.equal(flags({ platform: { os }, Window: 1, ExpandedClientAreaHint: 0x00400000 }),
            os === "ios" ? 0x00400001 : 1);
        assert.equal(visibility({ platform: { os } }, Window),
            os === "ios" ? Window.Maximized : Window.AutomaticVisibility);
    }
});

test("the root explicitly requests visibility even with AutomaticVisibility", () => {
    assert.match(qml, /^    visible: true$/m);
});
