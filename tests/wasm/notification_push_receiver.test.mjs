import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import vm from 'node:vm';
const code=readFileSync(new URL('../../ui/wasm/genycaster-sw.js',import.meta.url),'utf8');
const wake={version:1,kind:'inbox-wake',subscriptionId:'11111111-2222-4333-8444-555555555555'};
function fixture(active=true,windows=[]) {
    const handlers={},shown=[],requests=[],opened=[];
    const self={location:{href:'https://example.test/genycaster-sw.js',origin:'https://example.test'},
        addEventListener:(name,fn)=>handlers[name]=fn,
        registration:{scope:'https://example.test/',showNotification:async(...args)=>shown.push(args)},
        clients:{matchAll:async()=>windows,openWindow:async url=>opened.push(url)}};
    vm.runInNewContext(code,{self,URL,AbortSignal,fetch:async(url,options)=>{
        requests.push({url:String(url),options});
        return {ok:true,json:async()=>({active})};
    }});
    async function fire(name,props) {
        let pending;
        handlers[name]({...props,waitUntil:p=>pending=p});
        await pending;
    }
    return {fire,shown,requests,opened};
}
test('push only displays a generic wake after an uncached same-origin authorization check',async()=>{
    const f=fixture();
    await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(f.shown.length,1);
    assert.equal(f.shown[0][0],'Genycaster');
    assert.equal(f.shown[0][1].body,'You have new activity.');
    assert.equal(f.requests[0].url,'https://example.test/api/v1/cloud/push/active?id='+wake.subscriptionId);
    assert.equal(f.requests[0].options.cache,'no-store');
    assert.equal(f.requests[0].options.redirect,'error');
    assert.equal(f.requests[0].options.credentials,'same-origin');
});
test('malformed, oversized, or revoked notifications cannot show private content or open URLs',async()=>{
    const f=fixture(false);
    for(const value of [JSON.stringify({...wake,url:'https://evil.test'}),'x'.repeat(257),'invalid',JSON.stringify(wake)])
        await f.fire('push',{data:{text:()=>value}});
    assert.equal(f.shown.length,0);
    assert.equal(f.requests.length,1);
    await f.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.equal(f.opened.length,0);
});
test('click rechecks subscription and restores only the canonical application',async()=>{
    let focused=0;
    const f=fixture(true,[{url:'https://evil.test/genycaster.html',focus:async()=>{throw Error('wrong origin');}},
        {url:'https://example.test/genycaster.html',focus:async()=>focused++}]);
    await f.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.equal(focused,1);
    assert.equal(f.requests.length,1);
    const cold=fixture();
    await cold.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.deepEqual(cold.opened,['https://example.test/genycaster.html']);
});
