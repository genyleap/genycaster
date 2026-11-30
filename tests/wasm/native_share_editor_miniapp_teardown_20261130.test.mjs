import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
const read = path => readFileSync(new URL("../../" + path, import.meta.url), "utf8");

test("freeze window padding bindings before deleting its scene", () => {
    const cpp = read("ui/app/bootstrap/teardown.cpp");
    const freeze = cpp.indexOf("padding.write(padding.read())");
    assert.ok(freeze > 0 && freeze < cpp.indexOf("delete item.data()"));
    assert.match(cpp, /"topPadding", "bottomPadding", "leftPadding", "rightPadding"/);
    assert.match(cpp, /indexOfSignal\("marginsChanged\(\)"\)/);
    assert.match(cpp, /QObject::disconnect\(child, meta->method\(index\), window, QMetaMethod\{\}\)/);
    assert.match(cpp, /child != internalControl && !child->inherits\("QQuickOverlay"\)/);
});
test("text editing uses platform context gesture and a styled fallback", () => {
    for (const type of ["BidiTextArea", "BidiTextField"])
        assert.match(read("ui/components/controls/" + type + ".qml"),
            /ContextMenu.menu: EditorSelectionMenu/);
    const menu = read("ui/components/composer/EditorSelectionMenu.qml");
    assert.match(menu, /Theme.mode === "system"[\s\S]*?Popup.Native : Popup.Item/);
    assert.match(menu, /background: Superellipse/);
    assert.match(menu, /root.hasSelection && !root.sensitive/);
    assert.match(menu, /root.editor.requestClipboardPaste\(\)/);
    assert.match(menu, /root.editor.remove\(root.editor.selectionStart, root.editor.selectionEnd\)/);
});
test("iOS shares validated public links via UIKit with iPad popover anchor", () => {
    const bridge = read("src/presentation/qt/presentation_bridge.cpp");
    assert.match(bridge, /#elif defined\(Q_OS_IOS\)[\s\S]*?genycaster_ios_share_url\(encoded.constData\(\)\)/);
    const native = read("src/presentation/qt/native_share_ios.m");
    assert.match(native, /UIActivityViewController/);
    assert.match(native, /popover.sourceView = presenter.view/);
    assert.match(native, /popover.sourceRect/);
});
test("Mini App host chrome remains independent of readiness", () => {
    const ios = read("ui/app/miniapp/browser_ios.m");
    assert.match(ios, /button.widthAnchor constraintEqualToConstant:44/);
    assert.match(ios, /bar.directionalLayoutMargins/);
    assert.match(ios, /bar,self.statusLabel,self.web/);
    const mac = read("ui/app/miniapp/browser_macos.m");
    assert.match(mac, /addSubview:toolbar positioned:NSWindowAbove relativeTo:m_overlay/);
    const quick = read("ui/app/miniapp/EmbeddedBrowser.qml");
    assert.match(quick, /objectName: "miniAppHostToolbar"\s+z: 2/);
    assert.match(quick, /root.adapter.requestRetry\(\)/);
    assert.match(read("ui/app/miniapp/browser_linux_quick.cpp"), /void requestRetry\(\)/);
    const wasm = read("ui/wasm/miniapp-host-pre.js");
    assert.match(wasm, /position:"relative", zIndex:"5", flex:"0 0 auto"/);
    assert.match(wasm, /holder.append\(frame,loadingOverlay\)/);
    assert.match(wasm, /isolation:"isolate",overflow:"hidden"/);
    const widgets = read("ui/app/miniapp/browser_linux.cpp");
    for (const action of ["retry", "share", "minimize"])
        assert.ok(widgets.includes("m_callbacks." + action + "()"));
    assert.match(read("properties/Android/src/com/genyleap/genycaster/MiniAppBrowser.java"),
        /heading.setGravity\(android.view.Gravity.START \| android.view.Gravity.CENTER_VERTICAL\)/);
});
