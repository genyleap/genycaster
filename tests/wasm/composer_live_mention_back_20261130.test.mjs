import test from "node:test";
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
const qml=readFileSync(new URL("../../ui/components/composer/ComposerDrawer.qml",import.meta.url),"utf8");
test("mobile count and clear follow live text before native document debounce",()=>{
    const expression=qml.match(/readonly property int authoredCharacters: ([\s\S]*?)\n    readonly property bool withinAccountCharacterLimit/)[1];
    const count=new Function("ProCastPolicy","root","mobilePlainEditor","richComposer","return ("+expression+")");
    assert.equal(count({characterCount:s=>[...s].length},{compact:true,editorMode:"visual"},{text:"@cassie"},{safeText:""}),7);
    assert.equal(count({characterCount:s=>[...s].length},{compact:true,editorMode:"visual"},{text:""},{safeText:"old"}),0);
    const clear=qml.slice(qml.indexOf('objectName: "composerClearContentMobile"'),qml.indexOf('id: mentionPopup'));
    assert.match(clear,/root.hasLiveEditorText\(\)/);
    assert.match(clear,/richComposer.mentionFids.length > 0/);
});
test("back dismisses suggestions without deleting or accepting text; backspace is unhandled",()=>{
    const code=qml.match(/function handleMentionKey\(event\) \{([\s\S]*?)\n    \}/)[1];
    const handle=new Function("event","mentionPopup","presentationBridge","root","Qt",code);
    let dismissed=0,hidden=0;
    const root={compact:true,dismissMentionLookup(){dismissed++}};
    const Qt={Key_Escape:1,Key_Back:2,Key_Backspace:3,inputMethod:{visible:true,hide(){hidden++}}};
    assert.equal(handle({key:2},{opened:true},{mentionSuggestions:[]},root,Qt),true);
    assert.equal(handle({key:3},{opened:true},{mentionSuggestions:[]},root,Qt),false);
    assert.equal(dismissed,1);assert.equal(hidden,1);
    assert.match(qml,/if \(root.mentionApplying \|\| root.mentionDismissed\) return/);
    assert.match(qml,/function onVisibleChanged\(\) \{[\s\S]*?root.dismissMentionLookup\(\)/);
    assert.match(qml,/function onTextChanged\(\) \{\s*if \(!root.mentionApplying\) root.mentionDismissed = false/);
});
test("committed text is flushed at keyboard dismissal without disrupting IME preedit",()=>{
    assert.match(qml,/function commitMobileInput\(\) \{[\s\S]*?mobilePlainEditor.preeditText.length !== 0\) return/);
    assert.match(qml,/richComposer.setBlockPlainEditorText\(0, mobilePlainEditor.text\)/);
    assert.match(qml,/else root.commitMobileInput\(\)/);
});

test('browser and compact mention lookup reserve a rail; desktop uses the caret popup',()=>{
    const code=qml.match(/function updateMentionLookup\(\) \{([\s\S]*?)\n    \}/)[1];
    const update=new Function('root','mentionPopup','presentationBridge','mentionDebounce',code);
    let opens=0,queries=0;
    const root={mentionDock:true,mentionQuery:'',mentionIndex:0,
        currentMentionToken(){return {query:'c'};}};
    const popup={opened:false,open(){opens++;}};
    const bridge={clearMentionSuggestions(){}};
    const timer={restart(){queries++;}};
    update(root,popup,bridge,timer);
    assert.equal(opens,0);assert.equal(queries,1);assert.equal(root.mentionQuery,'c');
    root.mentionDock=false;root.mentionQuery='';
    update(root,popup,bridge,timer);
    assert.equal(opens,1);assert.equal(queries,2);
    assert.match(qml,/objectName: "composerBrowserMentionSuggestions"/);
    assert.match(qml,/currentMentionToken\(root.mentionDock\)/);
});

test('mention results retain canonical legacy FIDs for HyperSnap writers and reject native-only FIDs for legacy writers',()=>{
    const binding=readFileSync(new URL("../../ui/app/runtime/bindings.cpp",import.meta.url),"utf8");
    assert.match(binding,/!nativeAccount && fid >= \(1ULL << 32\)/);
    assert.doesNotMatch(binding,/\(fid >= \(1ULL << 32\)\) != nativeAccount/);
    assert.match(binding,/runtime->service->openSearch\(/);
    assert.match(binding,/isCurrentMentionSearch\(generation\)/);
    assert.match(binding,/notificationAccountEpoch\(\) == epoch/);
    assert.match(qml,/resolveMentionByFid\(block, token.start, token.length,\s*String\(row.fidString\)/);
    assert.match(qml,/mentionSearchFailed/);
    assert.match(qml,/readonly property bool mentionDock: root.browserMentionDock \|\| root.compact/);
    assert.match(qml,/if \(below \+ height <= parent.height - 8\) return below/);
    assert.match(qml,/id: nativeMentionList/);
});
