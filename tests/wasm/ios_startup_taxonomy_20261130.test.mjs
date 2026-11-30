import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
const read = p => readFileSync(new URL("../../"+p, import.meta.url),"utf8");
test("iOS startup retains the same branded asset until shell incubation completes",()=>{
    const qml=read("ui/components/shell/Main.qml");
    assert.match(qml,/asynchronous: Qt.platform.os === "ios"/);
    assert.match(qml,/visible: status === Loader.Ready/);
    assert.match(qml,/shellLoader.status !== Loader.Ready/);
    assert.match(qml,/!presentationBridge.authenticationStateObserved/);
    assert.match(qml,/visible: rootWindow.startupPending/);
    assert.match(qml,/!!shellLoader && !!shellLoader.item && shellLoader.item.isReady/);
    assert.match(qml,/genycaster-launch.svg/);
    assert.match(read("ui/CMakeLists.txt"),/assets\/branding\/genycaster-launch.svg/);
    assert.match(read("properties/iOS/LaunchScreen.cmake"),/assets\/branding\/genycaster-launch.svg/);
    assert.match(read("ui/app/main.cpp"),/first frame ms/);
});
test("compact picker uses the unpadded overlay and reserves only keyboard intersection",()=>{
    const qml=read("ui/components/composer/ComposerDrawer.qml");
    for (const id of ["channelPicker","topicPicker"]) {
        const part=qml.split("id: "+id+"\n")[1].split("enter: Transition")[0];
        assert.match(part,/parent: root.compact \? root.taxonomySheetHost : triggerItem/);
        assert.match(part,/root.taxonomyViewportHeight - height/);
        assert.match(part,/curveBottomLeft: !root.compact/);
        assert.match(part,/curveBottomRight: !root.compact/);
        assert.match(part,/bottomPadding: root.compact \? root.taxonomyBottomPadding/);
    }
});

test("compact taxonomy controls have touch-sized close and search targets",()=>{
    const qml=read("ui/components/composer/ComposerDrawer.qml");
    for (const id of ["channelPicker","topicPicker"]) {
        const part=qml.split("id: "+id+"\n")[1].split("onClicked: "+id+".close()")[0];
        assert.match(part,/Layout.minimumWidth: root.compact \? Theme.touchTarget : implicitWidth/);
        assert.match(part,/Layout.minimumHeight: root.compact \? Theme.touchTarget : implicitHeight/);
    }
    assert.match(qml,/Layout.preferredHeight: root.compact \? Theme.touchTarget : 40/);
});

test("keyboard does not hide taxonomy and mobile sheets slide on both platforms",()=>{
    const qml=read("ui/components/composer/ComposerDrawer.qml");
    const bar=qml.split('objectName: "mobileCastContext"')[1].split("Layout.fillWidth:")[0];
    assert.doesNotMatch(bar,/keyboardVisible/);
    for(const id of ["channelPicker","topicPicker"]){
        assert.match(qml,new RegExp("targets: \\["+id+"BackgroundOffset, "+id+"ContentOffset\\]"));
    }
    assert.match(qml,/duration: root.compact && !Theme.reduceMotion/);
});
test("desktop explorer refresh dispatches the same scoped refresh",()=>{
    assert.match(read("ui/components/home/HomeFeedHeader.qml"),/objectName: "explorerDesktopRefresh"/);
    const shell=read("ui/components/shell/AppShell.qml");
    assert.match(shell,/refreshAvailable: !root.mobile/);
    assert.match(shell,/onRefreshRequested: root.refreshExplorerContent\(\)/);
});
test("adaptive mobile sheets use the window overlay and not the inset content",()=>{
    const qml=read("ui/components/controls/GenyAdaptiveDialog.qml");
    assert.match(qml,/parent: control.Overlay.overlay\s*\? control.Overlay.overlay : control.parent/);
    assert.match(qml,/parent.Window.window.SafeArea.margins.bottom/);
});
test("indexed short cast resolver has hash and author fallbacks and validates complete hashes",()=>{
    const cpp=read("src/providers/hypersnap/async_gateway.cpp").split("AsyncGateway::castByPermalink(")[1].split("AsyncGateway::recentFeed(")[0];
    assert.match(cpp,/id.size\(\) == 42U/);
    assert.match(cpp,/id.starts_with\(prefix\)/);
    assert.match(cpp,/hashFallback/);
    assert.match(cpp,/authorFallback/);
    assert.match(cpp,/cast.author.value != fid/);
    assert.match(cpp,/Ambiguous cast prefix/);
});
