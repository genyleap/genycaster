import test from 'node:test';
import assert from 'node:assert/strict';
import {createBrowserPushClient} from '../../ui/wasm/browser_push.mjs';
import {deployment} from '../../ui/wasm/deployment_config.mjs';
const id='11111111-2222-4333-8444-555555555555';
function fixture({workerDelay=false,wrongWorker=false}={}) {
    let local=null,remote=null,sub=null,permission='default',prompts=0,subject='farcaster:42',blocked=false,subscriptionCount=0;
    const calls=[];let listener,workerReads=0;const secret='B'.repeat(43);
    const environment={isSecureContext:true,location:{origin:deployment.publicOrigin,href:deployment.publicOrigin+'/genycaster.html'},
        PushManager:function(){},indexedDB:{},atob:globalThis.atob,
        Notification:{get permission(){return permission;},requestPermission(){prompts++;permission='granted';return Promise.resolve(permission);}},
        navigator:{serviceWorker:{addEventListener:(name,fn)=>{listener=fn;},getRegistration:async()=>({active:workerDelay&&++workerReads===1?null:{scriptURL:deployment.publicOrigin+(wrongWorker?'/other-sw.js':'/genycaster-sw.js')},pushManager:{
            getSubscription:async()=>sub,
            subscribe:async()=>{subscriptionCount++;return sub={toJSON:()=>({endpoint:'https://fcm.googleapis.com/fcm/send/test',keys:{p256dh:'test',auth:'test'}}),
                unsubscribe:async()=>{sub=null;return true;}};}
        }})}}};
    const fetchImpl=async(path,options)=>{
        calls.push(path);assert.equal(options.credentials,'same-origin');assert.equal(options.redirect,'error');
        if(path.endsWith('/session'))return Response.json({fid:subject.split(':')[1],issuer:deployment.openProofIssuer,subject,auth_source:'device',csrf_token:'a'.repeat(43)});
        if(path.endsWith('/push/config'))return Response.json({transports:['webpush'],webPushPublicKey:'A'.repeat(87),sources:['farcaster','hypersnap'],preview:true});
        if(path.includes('/push/current'))return Response.json({subscription:remote});
        if(path.endsWith('/push/subscriptions')&&options.method==='POST'){
            assert.equal(options.headers['x-genycaster-csrf'],'a'.repeat(43));
            const input=JSON.parse(options.body);assert.equal(input.transport,'webpush');
            if(blocked)return Response.json({error:'endpoint_proof_limit'},{status:429});
            if(!remote){
                listener({source:{scriptURL:deployment.publicOrigin+'/genycaster-sw.js'},data:{type:'genycaster-push-proof',id,secret}});
                return Response.json({challengeId:id},{status:202});
            }
            remote={id,kinds:input.kinds,source:remote?.source||'all'};return Response.json({id});
        }
        if(path.endsWith('/push/confirm')){
            const input=JSON.parse(options.body);assert.equal(input.id,id);assert.equal(input.secret,secret);
            remote={id,kinds:input.subscription.kinds,source:'all'};return Response.json({id});
        }
        if(path.endsWith('/push/preview')){const input=JSON.parse(options.body);assert.equal(input.transport,'webpush');return Response.json({id,enabled:input.enabled,capability:input.enabled?'A'.repeat(43):null});}
        if(path.endsWith('/push/source')){const input=JSON.parse(options.body);assert.equal(input.transport,'webpush');assert.equal(options.headers['x-genycaster-csrf'],'a'.repeat(43));remote.source=input.source;return Response.json({source:input.source});}
        if(path.includes('/push/subscriptions?id=')){remote=null;return Response.json({revoked:true});}
        if(path.includes('/push/target?'))return Response.json({target:{kind:'cast',id:'0x'+'a'.repeat(40)}});
        throw Error('unexpected path');
    };
    const client=createBrowserPushClient({environment,fetchImpl,binding:{get:async()=>local,set:async value=>{local=value;}}});
    return {client,calls,get prompts(){return prompts;},get local(){return local;},get sub(){return sub;},
        setSubject:value=>subject=value,setPermission:value=>permission=value,setBlocked:value=>blocked=value,get subscriptionCount(){return subscriptionCount;}};
}
test('browser push is explicit, persists local opt-in, updates categories, and clears on disable',async()=>{
    const f=fixture();
    const initial=await f.client.refresh('farcaster','42');
    assert.equal(initial.available,true);assert.equal(initial.enabled,false);assert.equal(f.prompts,0);
    const pending=f.client.enable(['reply','mention']);
    assert.equal(f.prompts,1);
    assert.equal((await pending).enabled,true);assert.equal(f.local.id,id);
    assert.deepEqual((await f.client.preferences(['reply'])).kinds,['reply']);
    assert.equal((await f.client.refresh('farcaster','42')).enabled,true);
    assert.deepEqual(await f.client.resolveActivation('farcaster','42',{subscriptionId:id,eventId:'social:event'}),{kind:'cast',id:'0x'+'a'.repeat(40)});
    assert.equal((await f.client.disable()).enabled,false);assert.equal(f.local,null);assert.equal(f.sub,null);
    assert.equal(await f.client.resolveActivation('farcaster','42',{subscriptionId:id,eventId:'social:event'}),null);
});
test('different principal cannot resolve old receipt or enroll using stale cookie',async()=>{
    const f=fixture();await f.client.refresh('farcaster','42');await f.client.enable(['reply']);
    f.setSubject('farcaster:7');
    assert.equal(await f.client.resolveActivation('farcaster','42',{subscriptionId:id,eventId:'social:event'}),null);
    assert.equal((await f.client.refresh('farcaster','42')).available,false);
    await f.client.clear();assert.equal(f.local,null);assert.equal(f.sub,null);
});

test('disable without a prepared registration still retires the verified remote owner',async()=>{
    const f=fixture();await f.client.refresh('farcaster','42');await f.client.enable(['reply']);
    f.setPermission('denied');
    f.setSubject('farcaster:7');
    await f.client.refresh('farcaster','42'); // discard prepared state
    f.setSubject('farcaster:42');
    const state=await f.client.disable('farcaster','42');
    assert.equal(state.enabled,false);assert.equal(f.local,null);assert.equal(f.sub,null);
    assert.ok(f.calls.some(path=>path.includes('/push/subscriptions?id=')));
});

test('source choice survives refresh and category changes',async()=>{
    const f=fixture();await f.client.refresh('farcaster','42');
    assert.equal((await f.client.enable(['reply'])).source,'all');
    assert.equal((await f.client.setSource('hypersnap')).source,'hypersnap');
    assert.equal((await f.client.preferences(['mention'])).source,'hypersnap');
    assert.equal((await f.client.refresh('farcaster','42')).source,'hypersnap');
    assert.equal((await f.client.setSource('all')).source,'all');
});

test('preview consent is per local binding and can be removed without retiring push',async()=>{
    const f=fixture();await f.client.refresh('farcaster','42');
    assert.equal((await f.client.enable(['reply'])).previewEnabled,false);
    const state=await f.client.setPreview(true);
    assert.equal(state.previewEnabled,true);assert.ok(!JSON.stringify(state).includes('A'.repeat(43)));
    assert.equal(f.local.previewCapability,'A'.repeat(43));
    assert.equal((await f.client.preferences(['mention'])).previewEnabled,true);
    assert.equal((await f.client.refresh('farcaster','42')).previewEnabled,true);
    assert.equal((await f.client.setPreview(false)).previewEnabled,false);
    assert.equal(f.local.previewCapability,undefined);assert.equal(f.local.id,id);
    await f.client.clear();assert.equal(f.local,null);
});

test('automatic enrollment respects current browser permission and never prompts',async()=>{
    const f=fixture();await f.client.refresh('farcaster','42');
    assert.equal((await f.client.enable(['reply'],false)).enabled,false);
    assert.equal(f.prompts,0);assert.equal(f.sub,null);
    f.setPermission('denied');
    assert.equal((await f.client.enable(['reply'],false)).permission,'denied');
    assert.equal(f.prompts,0);assert.equal(f.sub,null);
    f.setPermission('granted');
    assert.equal((await f.client.enable(['reply'],false)).enabled,true);
    assert.equal(f.prompts,0);assert.equal(f.local.id,id);
    assert.equal((await f.client.refresh('farcaster','42')).previewEnabled,false);
});

test('rate-limited browser enrollment does not churn endpoints or repeat proof requests',async()=>{
 const f=fixture();await f.client.refresh('farcaster','42');f.setBlocked(true);
 const first=await f.client.enable(['reply']);assert.equal(first.reason,'retry_later');assert.equal(f.subscriptionCount,1);
 const requests=f.calls.filter(p=>p.endsWith('/push/subscriptions')).length;
 await f.client.refresh('farcaster','42');assert.equal((await f.client.enable(['reply'])).reason,'retry_later');
 assert.equal(f.subscriptionCount,1);assert.equal(f.calls.filter(p=>p.endsWith('/push/subscriptions')).length,requests);
 await f.client.clear();assert.equal(f.sub,null);assert.equal(f.local,null);
});

test('refresh waits for the canonical worker to activate without prompting',async()=>{
 const f=fixture({workerDelay:true});assert.equal((await f.client.refresh('farcaster','42')).available,true);assert.equal(f.prompts,0);
 const wrong=fixture({wrongWorker:true});const state=await wrong.client.refresh('farcaster','42');assert.equal(state.available,false);assert.equal(state.reason,'worker_unavailable');assert.equal(wrong.prompts,0);
});
