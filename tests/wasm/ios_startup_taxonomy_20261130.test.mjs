import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
const read = p => readFileSync(new URL("../../"+p, import.meta.url),"utf8");
test("iOS startup retains the same branded asset until shell incubation completes",()=>{
    const qml=read("ui/components/shell/Main.qml");
    assert.match(qml,/asynchronous: Qt.platform.os === "ios"/);
    assert.match(qml,/visible: status === Loader.Ready/);
    assert.match(qml,/shellLoader.status !== Loader.Ready/);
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
