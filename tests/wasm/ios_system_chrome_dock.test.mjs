import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

const source = readFileSync(new URL("../../ui/components/navigation/BottomNavigation.qml", import.meta.url), "utf8");
const insetExpression = source.match(/readonly property real gestureInset: ([\s\S]*?)\n    readonly property bool showSelectedLabel:/)[1];
const heightExpression = source.match(/implicitHeight: ([\s\S]*?)\n    clip: false/)[1];
const inset = new Function("Qt", "root", "return (" + insetExpression + ")");
const height = new Function("Qt", "root", "return (" + heightExpression + ")");
function dock(os, local, windowInset, smallHandset) {
    const Qt = {platform: {os}};
    const root = {smallHandset, SafeArea: {margins: {bottom: local}},
        Window: {window: {SafeArea: {margins: {bottom: windowInset}}}}};
    root.gestureInset = inset(Qt, root);
    return height(Qt, root);
}
test("iOS does not reapply the window's consumed home-indicator inset", () => {
    assert.equal(dock("ios", 0, 34, false), 72);
    assert.equal(dock("ios", 0, 34, true), 66);
    assert.equal(dock("ios", 10, 34, false), 82);
});
test("other platforms retain their dock height and inset policy", () => {
    assert.equal(dock("android", 0, 24, true), 94);
    assert.equal(dock("wasm", 0, 0, false), 88);
});
