import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

const source = readFileSync(new URL("../../ui/components/setup/InitialSetup.qml", import.meta.url), "utf8");
const block = source.match(/: root.currentStep === 0 \|\| root.currentStep === 7\s*\? ([\s\S]*?)\n\s*: root.currentStep === 5/);
assert.ok(block, "compact welcome offset expression");
const offset = new Function("root", "Theme", "stageScroll", "stageLoader", "return (" + block[1] + ")");
const Theme = {space4: 16, space5: 24};

test("welcome stage retains the normal phone offset when enough space exists", () => {
    assert.ok(Math.abs(offset({phone: true}, Theme, {height: 680}, {implicitHeight: 220}) - 179.4) < 0.001);
});

test("short phone viewport prioritizes visible welcome content above fixed footer", () => {
    assert.equal(offset({phone: true}, Theme, {height: 260}, {implicitHeight: 220}), 16);
    assert.equal(offset({phone: true}, Theme, {height: 180}, {implicitHeight: 220}), 16);
    assert.equal(offset({phone: true}, Theme, {height: 320}, {implicitHeight: 220}), 76);
});
