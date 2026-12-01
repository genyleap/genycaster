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
    assert.match(qml,/onKeyboardVisibleChanged: \{[\s\S]*?root.dismissMentionLookup\(\)/);
    assert.match(qml,/function onTextChanged\(\) \{\s*if \(!root.mentionApplying\) root.mentionDismissed = false/);
});
test("committed text is flushed at keyboard dismissal without disrupting IME preedit",()=>{
    assert.match(qml,/function commitMobileInput\(\) \{[\s\S]*?mobilePlainEditor.preeditText.length !== 0\) return/);
    assert.match(qml,/richComposer.setBlockPlainEditorText\(0, mobilePlainEditor.text\)/);
    assert.match(qml,/else root.commitMobileInput\(\)/);
});

test('browser reserves a rail; native mobile and desktop use the caret popup',()=>{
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
    assert.match(qml,/currentMentionToken\(true\)/);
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
    assert.match(qml,/readonly property bool mentionDock: root.browserMentionDock\n/);
    assert.match(qml,/root.mentionPopupPlacement\(top, bottom/);
    assert.match(qml,/id: nativeMentionList/);
});

test('IME marked text contributes to lookup without mutating committed content',()=>{
    const code=qml.match(/function currentMentionToken\(allowUnfocused\) \{([\s\S]*?)\n    \}/)[1];
    const evaluate=new Function('root','allowUnfocused',code);
    const editor={editingFocus:true,preeditText:'cass',selectionStart:1,selectionEnd:1,
        cursorPosition:1,length:1,getText:(a,b)=>'@'.slice(a,b)};
    const root={opened:true,mentionEditor:editor};
    assert.deepEqual(evaluate(root,false),{start:0,length:5,query:'cass',composing:true});
    editor.preeditText='';editor.length=5;editor.cursorPosition=5;
    editor.selectionStart=editor.selectionEnd=5;editor.getText=(a,b)=>'@cass'.slice(a,b);
    assert.deepEqual(evaluate(root,false),{start:0,length:5,query:'cass',composing:false});
    editor.editingFocus=false;
    assert.equal(evaluate(root,false),null);
    assert.equal(evaluate(root,true).query,'cass');
});
test('account metadata refresh does not cancel the active mention lookup',()=>{
    assert.match(qml,/onMentionPrincipalChanged: root.clearMentionLookup\(\)/);
    assert.doesNotMatch(qml,/onAuthenticationStateChanged\(\) \{ root.clearMentionLookup\(\) \}/);
    assert.match(qml,/Qt.inputMethod.commit\(\)/);
    assert.match(qml,/!committedToken.composing && committedToken.query === token.query/);
});

test('native mention popup is bounded by the IME and chooses the available caret side',()=>{
    const code=qml.match(/function mentionPopupPlacement\(([\s\S]*?)\n    \}/)[1];
    const split=code.indexOf(') {');
    const place=new Function(code.slice(0,split),code.slice(split+3));
    // Overlay stays full height, but the keyboard begins at logical y=360.
    const first=place(90,352,105,128,20,296,270,390);
    assert.equal(first.y,154);
    assert.ok(first.height>48 && first.y+first.height<=352);
    const last=place(90,352,105,328,20,296,270,390);
    assert.ok(last.y>=90 && last.y+last.height<=352);
    assert.ok(last.y+last.height<328);
    const short=place(90,125,105,110,20,296,270,390);
    assert.equal(short.height,35);
    assert.equal(short.y,90);
    assert.match(qml,/host.mapFromItem\(null, keyboard.x, keyboard.y\)/);
    assert.match(qml,/bottom = Math.min\(bottom, keyboardTop.y - 8\)/);
    assert.match(qml,/composerScroll.contentItem.contentY/);
});

test('mention bounds remain valid across caret, keyboard and viewport changes',()=>{
    const code=qml.match(/function mentionPopupPlacement\(([\s\S]*?)\n    \}/)[1];
    const split=code.indexOf(') {');
    const place=new Function(code.slice(0,split),code.slice(split+3));
    for(const top of [0,40,90,130]) {
        for(const bottom of [top,top+32,top+100,top+250,top+500]) {
            for(const cursor of [top-60,top,top+24,bottom-40,bottom,bottom+200]) {
                for(const count of [1,2,5,8]) {
                    const desired=Math.min(288,count*48)+8;
                    const p=place(top,bottom,290,cursor,20,desired,270,390);
                    assert.ok(p.height>=0 && p.height<=desired);
                    assert.ok(p.y>=top && p.y+p.height<=bottom);
                    assert.ok(p.x>=8 && p.x+p.width<=382);
                }
            }
        }
    }
});

test('native and browser suggestions share one themed aligned row and one active index',()=>{
    const row=readFileSync(new URL("../../ui/components/composer/MentionSuggestionRow.qml",import.meta.url),"utf8");
    assert.equal((qml.match(/delegate: MentionSuggestionRow \{/g)||[]).length,2);
    assert.equal((qml.match(/onEngaged: root.mentionIndex = index/g)||[]).length,2);
    assert.match(row,/row.activeSuggestion \? Theme.surfaceSelected/);
    assert.doesNotMatch(row,/row.activeSuggestion \|\| row.hovered|parent.highlighted \|\| parent.hovered/);
    assert.match(row,/onHoveredChanged: if \(hovered\) engaged\(\)/);
    assert.match(row,/onPressedChanged: if \(pressed\) engaged\(\)/);
    assert.match(row,/focusPolicy: Qt.NoFocus/);
    assert.match(row,/Layout.minimumWidth: row.avatarExtent/);
    assert.match(row,/Layout.maximumHeight: row.avatarExtent/);
    assert.match(row,/layoutDirection: Theme.uiDirection/);
    assert.match(row,/font.family: Theme.fontFamilyForText\(text\)/);
    assert.match(qml,/ScrollBar.vertical: GenyScrollBar/);
});
test('suggestion panel snaps to full rows without exceeding keyboard bounds',()=>{
    const code=qml.match(/function mentionPopupPlacement\(([\s\S]*?)\n    \}/)[1];
    const split=code.indexOf(') {');
    const place=new Function(code.slice(0,split),code.slice(split+3));
    for(const bottom of [240,290,340,400,520]){
        const p=place(80,bottom,80,120,20,4*50+3*4+8,280,390,50,4,4);
        assert.ok(p.y>=80 && p.y+p.height<=bottom);
        if(p.height>=58) assert.equal((p.height-8+4)%54,0);
    }
});
