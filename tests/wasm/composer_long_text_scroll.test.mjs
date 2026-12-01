import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const read=p=>readFileSync(new URL('../../'+p,import.meta.url),'utf8');
const drawer=read('ui/components/composer/ComposerDrawer.qml');
const area=read('ui/components/controls/BidiTextArea.qml');
const adapter=read('ui/components/composer/EditorContextMenu.qml');
const js=read('ui/wasm/native-text-editor-pre.js');
test('mobile WASM editor size is bounded by viewport, not Qt wrapped text height',()=>{
 const fn=drawer.match(/function browserComposerEditorHeight\(contextual\) \{([\s\S]*?)\n    \}/);
 assert.ok(fn);
 const size=new Function('contextual','composerScroll','Theme',fn[1]);
 for(const height of [96,180,260,420,700]){
  const normal=size(false,{height},{space3:12});
  const contextual=size(true,{height},{space3:12});
  assert.ok(normal<=height&&normal>=64);
  assert.ok(contextual<=normal&&contextual<=210);
 }
 assert.ok(drawer.includes('browserOwnsScroll: root.browserCompactEditing'));
 assert.match(drawer,/if \(!root.opened \|\| !activeEditor \|\| !activeEditor.editingFocus\)/);
 assert.match(drawer,/if \(editingFocus && !browserOwnsScroll\)/);
});
test('browser owns both painting and scrolling when keyboard is hidden',()=>{
 assert.match(area,/editorMenu.browserEditing[\s\S]*?editorMenu.browserFocused \|\| browserOwnsScroll/);
 assert.match(adapter,/paintIdle: editor.browserOwnsScroll === true/);
 assert.match(adapter,/ownsScroll: editor.browserOwnsScroll === true/);
 assert.match(js,/input.style.overflowY='auto'/);
 assert.match(js,/input.style.overscrollBehavior='contain'/);
 assert.match(js,/if\(resized&&o.ownsScroll\)\{[\s\S]*?if\(f.followTail\)revealScrollEnd\(f\);[\s\S]*?else i.scrollTop=previousScroll/);
 assert.match(js,/if\(options.ownsScroll\)f.input.scrollTop=scroll/);
});

test('manual scroll intent suppresses caret following until new editing input',()=>{
 assert.match(js,/f.options.ownsScroll&&f.followTail&&i===document.activeElement/);
 assert.match(js,/const stopFollowing=\(\)=>\{f.followTail=false;\}/);
 for(const event of ['wheel','pointerdown','touchmove'])
   assert.ok(js.includes("input.addEventListener('"+event+"',stopFollowing"));
 assert.match(js,/const publish=\(\)=>\{[\s\S]*?f.followTail=true;[\s\S]*?revealScrollEnd\(f\)/);
});
