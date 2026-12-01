import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
const qml=readFileSync(new URL("../../ui/components/composer/ComposerDrawer.qml",import.meta.url),"utf8");
test("compact composer and Drawer positioner use the same overlay",()=>{
  assert.match(qml,/readonly property Item composerOverlayHost: root.hostItem \? root.hostItem.Overlay.overlay : null/);
  assert.match(qml,/parent: \(root.compact \|\| Qt.platform.os === "ios"\) && root.composerOverlayHost\s*\? root.composerOverlayHost : root.hostItem/);
  assert.doesNotMatch(qml,/parent: [^\n]*root\.Overlay\.overlay/);
  assert.match(qml,/height: parent \? \(root.compact \? parent.height/);
  assert.match(qml,/topPadding: root.compact \? root.topSafeInset/);
  assert.match(qml,/bottomPadding: root.compact \? Math.max\(root.bottomSafeInset, root.keyboardBottomInset\)/);
  assert.match(qml,/Layout.bottomMargin: root.keyboardVisible \? Theme.space2 : Theme.space3/);
  assert.match(qml,/id: composerScroll[\s\S]*?Layout.minimumHeight: 0/);
  for(const name of ["mobileComposerMediaBar","composerClearContentMobile","mobileComposerStickerAction","mobileComposerGifAction"])
    assert.match(qml,new RegExp('objectName: "'+name+'"'));
});
test("only a docked native keyboard overlapping the overlay consumes footer space",()=>{
  const expr=qml.match(/readonly property real keyboardBottomInset: \{([\s\S]*?)\n    \}/)[1];
  const inset=new Function("Qt","root",expr);
  const parent={width:430,height:932,mapFromItem:(_,x,y)=>({x,y})};
  const root={compact:true,parent};
  const keyboard=(os,rect,visible=true)=>({platform:{os},inputMethod:{visible,keyboardRectangle:rect}});
  assert.equal(inset(keyboard("ios",{x:0,y:600,width:430,height:332}),root),332);
  assert.equal(inset(keyboard("ios",{x:0,y:932,width:430,height:332}),root),0);
  assert.equal(inset(keyboard("ios",{x:30,y:600,width:300,height:332}),root),0);
  assert.equal(inset(keyboard("ios",{x:0,y:600,width:430,height:332},false),root),0);
  assert.equal(inset(keyboard("android",{x:0,y:600,width:430,height:332}),root),332);
  assert.equal(inset(keyboard("android",{x:0,y:600,width:430,height:332}),{compact:true,parent:{...parent,height:600}}),0);
  assert.equal(inset(keyboard("android",{x:30,y:600,width:300,height:332}),root),0);
  assert.equal(inset(keyboard("wasm",{x:0,y:600,width:430,height:332}),root),0);
});
