import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import vm from 'node:vm';
const read=p=>readFileSync(new URL('../../'+p,import.meta.url),'utf8');
const loader=read('ui/wasm/genycaster-loader.js');
const qml=read('ui/components/navigation/SearchPalette.qml');
function fixture(ios=true){
    let elapsed=0,seq=0;
    const timers=new Map();
    const listeners=()=>({events:new Map(),addEventListener(name,fn){this.events.set(name,fn)},emit(name,event={}){this.events.get(name)?.(event)}});
    const viewport={...listeners(),height:844,width:390,scale:1,pageTop:0,pageLeft:0};
    const screen={...listeners(),style:{}};
    const field={matches:()=>true};
    const body={matches:()=>false};
    const doc={...listeners(),documentElement:{clientHeight:844,clientWidth:390},activeElement:body};
    const win={...listeners(),visualViewport:viewport,innerHeight:844,innerWidth:390,scrollX:0,scrollY:0,scrollTo(x,y){this.scrollX=x;this.scrollY=y;}};
    const source=loader.slice(loader.indexOf('const screen=$("qt-screen");'),loader.indexOf('retry.addEventListener("click"'));
    const scope={window:win,document:doc,navigator:{userAgent:ios?'iPhone AppleWebKit':'Chrome',maxTouchPoints:5},isWebKitRuntime:ios,$:()=>screen,
        setTimeout(fn,ms){const id=++seq;timers.set(id,{fn,due:elapsed+ms});return id},clearTimeout(id){timers.delete(id)},
        requestAnimationFrame(fn){return scope.setTimeout(fn,16)}};
    vm.runInNewContext(source,scope);
    function advance(ms){
        const target=elapsed+ms;
        for(;;){const next=[...timers].filter(([,v])=>v.due<=target).sort((a,b)=>a[1].due-b[1].due)[0];if(!next)break;
            elapsed=next[1].due;timers.delete(next[0]);next[1].fn();}
        elapsed=target;
    }
    const focus=()=>{doc.activeElement=field;doc.emit('focusin',{target:field});};
    const release=()=>{doc.activeElement=body;doc.emit('focusout',{target:field});win.emit('genycaster-editor-released');};
    const shrink=()=>{viewport.height=480;viewport.pageTop=80;viewport.emit('resize');};
    return {viewport,screen,doc,win,focus,release,shrink,advance};
}
test('missing iOS keyboard-close resize recovers full height after explicit editor teardown',()=>{
    const f=fixture();f.focus();f.shrink();assert.equal(f.screen.style.height,'480px');
    f.release();f.advance(250);assert.equal(f.screen.style.height,'480px');
    f.advance(300);assert.equal(f.screen.style.height,'844px');assert.equal(f.screen.style.top,'0px');
    f.viewport.emit('scroll');assert.equal(f.screen.style.height,'844px');
});
test('silent viewport recovery is sampled even without a resize event',()=>{
    const f=fixture(false);f.focus();f.shrink();f.release();f.advance(300);
    f.viewport.height=844;f.viewport.pageTop=0;f.advance(200);
    assert.equal(f.screen.style.height,'844px');
});
test('switching inputs cancels recovery; zoom and width changes cannot force layout height',()=>{
    const f=fixture();f.focus();f.shrink();f.release();f.advance(100);f.focus();f.advance(1400);
    assert.equal(f.screen.style.height,'480px');
    f.release();f.viewport.scale=1.2;f.advance(1400);assert.equal(f.screen.style.height,'480px');
    f.viewport.scale=1;f.viewport.width=350;f.viewport.emit('resize');assert.equal(f.screen.style.height,'480px');
});
test('search releases the DOM editor before exit and suppresses remounts until reopening',()=>{
    const hide=qml.slice(qml.indexOf('onAboutToHide:'),qml.indexOf('onOpened:'));
    assert.match(hide,/closingBrowserEditor = true[\s\S]*?searchField.dismissSelectionActions\(\)/);
    assert.match(qml,/onAboutToShow: root.closingBrowserEditor = false/);
    assert.match(qml,/id: searchField\s+enabled: !root.closingBrowserEditor/);
    assert.match(read('ui/components/shell/AppShell.qml'),/searchPalette && searchPalette.visible/);
    assert.match(read('ui/wasm/native-text-editor-pre.js'),/if\(wasFocused\)window.dispatchEvent\(new Event\('genycaster-editor-released'\)\)/);
});
