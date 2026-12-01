import test from 'node:test';
import assert from 'node:assert/strict';
import vm from 'node:vm';
import {execFileSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
const root=fileURLToPath(new URL('../../',import.meta.url));
const code=execFileSync('python3',['-c',
    'from pathlib import Path; from ci.generate_notification_catalog import load_catalogs,render_worker; print(render_worker(Path("ui/wasm/genycaster-sw.js").read_text(),load_catalogs(Path("ui/i18n"))))'],
    {cwd:root,encoding:'utf8'});
const wake={version:2,eventId:'social:test',kind:'inbox-wake',subscriptionId:'11111111-2222-4333-8444-555555555555'};
function fixture(active=true,windows=[],localId=wake.subscriptionId,mode="",capability="",language="en",systemLanguage="en-US",badge=null,prior=null,detail={category:"reply",actor:"Alice",text:"Private activity"}) {
    const handlers={},shown=[],requests=[],opened=[],badges=[];
    const stored=new Map([['language',language],['active',localId?{id:localId,previewCapability:capability}:null],['badge',prior]]);
    const indexedDB={open(){
        const request={};
        queueMicrotask(()=>{
            request.result={close(){},transaction(){
                const tx={objectStore:()=>({get(key){const req={result:stored.get(key)};queueMicrotask(()=>req.onsuccess?.());return req;},put(value,key){stored.set(key,value);}})};
                queueMicrotask(()=>queueMicrotask(()=>tx.oncomplete?.()));return tx;
            }};request.onsuccess();
        });return request;
    }};
    const self={indexedDB,navigator:{language:systemLanguage,setAppBadge:async n=>badges.push(n),clearAppBadge:async()=>badges.push(0)},location:{href:'https://example.test/genycaster-sw.js'+mode,origin:'https://example.test'},
        addEventListener:(name,fn)=>handlers[name]=fn,
        registration:{scope:'https://example.test/',showNotification:async(...args)=>shown.push(args)},
        clients:{matchAll:async()=>windows,openWindow:async url=>opened.push(url)}};
    vm.runInNewContext(code,{self,URL,AbortSignal,fetch:async(url,options)=>{
        requests.push({url:String(url),options});
        if(String(url).endsWith("/preview/read"))return {ok:true,text:async()=>JSON.stringify(detail)};
        return {ok:true,json:async()=>({active,badge})};
    }});
    async function fire(name,props) {
        let pending;
        handlers[name]({...props,waitUntil:p=>pending=p});
        await pending;
    }
    return {fire,shown,requests,opened,handlers,badges};
}
test('push only displays a generic wake after an uncached same-origin authorization check',async()=>{
    const f=fixture();
    await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(f.shown.length,1);
    assert.equal(f.shown[0][0],'New activity');
    assert.equal(f.shown[0][1].body,'Open Genycaster to see what’s new.');
    assert.equal(f.requests[0].url,'https://example.test/api/v1/cloud/push/active?id='+wake.subscriptionId+'&badge=1&event=social%3Atest');
    assert.equal(f.requests[0].options.cache,'no-store');
    assert.equal(f.requests[0].options.redirect,'error');
    assert.equal(f.requests[0].options.credentials,'same-origin');
});
test('malformed, oversized, or revoked notifications cannot show private content or open URLs',async()=>{
    const f=fixture(false);
    for(const value of [JSON.stringify({...wake,url:'https://evil.test'}),'x'.repeat(321),'invalid',JSON.stringify(wake)])
        await f.fire('push',{data:{text:()=>value}});
    assert.equal(f.shown.length,0);
    assert.equal(f.requests.length,1);
    await f.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.equal(f.opened.length,0);
});
test('click rechecks subscription and restores only the canonical application',async()=>{
    let focused=0;
    const f=fixture(true,[{url:'https://evil.test/genycaster.html',focus:async()=>{throw Error('wrong origin');}},
        {url:'https://example.test/genycaster.html',postMessage:()=>{},focus:async()=>focused++}]);
    await f.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.equal(focused,1);
    assert.equal(f.requests.length,1);
    const cold=fixture();
    await cold.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.deepEqual(cold.opened,['https://example.test/genycaster.html?push-id='+wake.subscriptionId+'&push-event=social%3Atest']);
    const retired=fixture(true,[],null);
    await retired.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(retired.shown.length,0);assert.equal(retired.requests.length,0);
});

test('verification wakes deliver proof only to same-origin app windows and never to notification data',async()=>{
    const secret='A'.repeat(43),messages=[];
    const f=fixture(true,[{url:'https://example.test/genycaster.html',postMessage:m=>messages.push(m)},
        {url:'https://example.test/elsewhere.html',postMessage:()=>{throw Error('wrong page');}},
        {url:'https://evil.test/genycaster.html',postMessage:()=>{throw Error('wrong origin');}}]);
    const proof={...wake,eventId:'prove:'+secret};
    await f.fire('push',{data:{text:()=>JSON.stringify(proof)}});
    assert.equal(messages.length,1);
    assert.equal(messages[0].id,wake.subscriptionId);
    assert.equal(messages[0].secret,secret);
    assert.equal(f.requests.length,0);
    assert.equal(f.shown.length,1);
    assert.ok(!JSON.stringify(f.shown).includes(secret));
    await f.fire('notificationclick',{notification:{data:proof,close(){}}});
    assert.equal(f.opened.length,0);
});

test('WebKit push-only worker never registers a fetch interceptor',async()=>{
    const f=fixture(true,[],wake.subscriptionId,'?mode=push');
    assert.equal(f.handlers.fetch,undefined);
    await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(f.shown.length,1);
    await f.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.equal(f.opened.length,1);
});

test('opted-in preview uses only scoped uncached HTTPS capability; notification data remains opaque',async()=>{
    const capability='A'.repeat(43),f=fixture(true,[],wake.subscriptionId,'',capability);
    await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(f.shown[0][0],'Alice replied to your cast');
    assert.equal(f.shown[0][1].body,'Private activity');
    const req=f.requests.find(r=>r.url.endsWith('/preview/read'));
    assert.equal(req.options.credentials,'omit');assert.equal(req.options.cache,'no-store');
    assert.equal(req.options.headers.Authorization,'GenycasterPreview '+capability);
    assert.deepEqual(JSON.parse(req.options.body),{subscriptionId:wake.subscriptionId,eventId:wake.eventId});
    assert.ok(!JSON.stringify(f.shown[0][1].data).includes('Alice'));
    assert.ok(!JSON.stringify(f.shown).includes(capability));
});

test('cold worker follows the application locale, then system locale, with English fallback',async()=>{
    for(const [tag,system,title] of [['fa','en-US','فعالیت جدید'],['ja','en-US','新しいアクティビティ'],
        ['system','de-DE','Neue Aktivität'],['xx','fa-IR','New activity']]){
        const f=fixture(true,[],wake.subscriptionId,'','',tag,system);
        await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
        assert.equal(f.shown[0][0],title);
    }
    const detailed=fixture(true,[],wake.subscriptionId,'','A'.repeat(43),'es');
    await detailed.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(detailed.shown[0][0],'Alice respondió a tu cast');
    assert.equal(detailed.shown[0][1].body,'Private activity');
});

test('background badge uses authenticated count independently of private preview and rejects older watermarks',async()=>{
    const now=Date.now(),badge={count:7,seenAt:now-1000,observedAt:now};
    const f=fixture(true,[],wake.subscriptionId,'','','en','en-US',badge);
    await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.deepEqual(f.badges,[7]);
    assert.equal(f.shown[0][0],'New activity');
    const stale=fixture(true,[],wake.subscriptionId,'','','en','en-US',badge,
        {id:wake.subscriptionId,seenAt:now,observedAt:now});
    await stale.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.deepEqual(stale.badges,[]);
    const revoked=fixture(false,[],wake.subscriptionId,'','','en','en-US',badge);
    await revoked.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.deepEqual(revoked.badges,[]);
});

test('reaction title identifies the actor without fabricating text; avatar stays out of activation data',async()=>{
    const detail={category:'reaction',actor:'Alice $&',text:'',avatar:{mime:'image/jpeg',data:'YWJj'}};
    const f=fixture(true,[],wake.subscriptionId,'','A'.repeat(43),'en','en-US',null,null,detail);
    await f.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(f.shown[0][0],'Alice $& reacted to your cast');
    assert.equal(f.shown[0][1].body,'');
    assert.equal(f.shown[0][1].icon,'data:image/jpeg;base64,YWJj');
    assert.deepEqual(JSON.parse(JSON.stringify(f.shown[0][1].data)),wake);
    const hidden=fixture(true,[],wake.subscriptionId,'','','en','en-US',null,null,detail);
    await hidden.fire('push',{data:{text:()=>JSON.stringify(wake)}});
    assert.equal(hidden.shown[0][0],'New activity');assert.equal(hidden.shown[0][1].icon,undefined);
});

test('scope root receives endpoint proof and activation but unrelated same-origin pages do not',async()=>{
    const secret='A'.repeat(43),messages=[];
    let focused=0;
    const f=fixture(true,[
        {url:'https://example.test/?v=abc',postMessage:m=>messages.push(m),focus:async()=>focused++},
        {url:'https://example.test/download',postMessage:()=>{throw Error('unrelated page');}},
        {url:'https://evil.test/',postMessage:()=>{throw Error('wrong origin');}}
    ]);
    await f.fire('push',{data:{text:()=>JSON.stringify({...wake,eventId:'prove:'+secret})}});
    assert.equal(messages.length,1);assert.equal(messages[0].secret,secret);
    await f.fire('notificationclick',{notification:{data:wake,close(){}}});
    assert.equal(focused,1);assert.equal(messages[1].type,'genycaster-notification-activation');
    assert.equal(f.opened.length,0);
});
