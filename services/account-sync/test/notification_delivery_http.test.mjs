import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash,randomBytes} from 'node:crypto';
import {createAccountApi} from '../server.mjs';
const issuer='https://identity.test',origin='https://genycaster.xyz';
const id='11111111-2222-4333-8444-555555555555';
const token='A'.repeat(43),csrf='B'.repeat(43),hash=createHash('sha256').update(token).digest('hex');
const data={transport:'fcm',endpoint:'test-opaque',kinds:['reply']};
async function exercise(enabled,run,canEnroll,sourceReady=false,previewReady=false,transports=['fcm']) {
    const calls=[];
    const store={
        cloudDevicesReady:()=>true,
        getSession:async h=>h===hash?{issuer,subject:'farcaster:42',csrf_token:csrf,auth_source:'device',device_key:'c'.repeat(64)}:null
    };
    const secret='C'.repeat(43);let challengeIssued=false;
    const delivery={canEnroll,sourcesFor:()=>['hypersnap'],transports,webPushPublicKey:'K'.repeat(87),store:{
        previewReady,
        setPreview:async(o,h,t,enabled)=>{calls.push(['preview',o.subject,h,t,enabled]);return {id,enabled,capability:enabled?'A'.repeat(43):null};},
        readPresentation:async(cap,sub,event)=>cap==='P'.repeat(43)&&sub===id&&event==='social:test'?{badge:{count:3,seenAt:1,observedAt:2}}:null,
        readPreview:async(cap,sub,event)=>cap==='A'.repeat(43)&&sub===id&&event==='social:test'?{category:'reply',actor:'Alice',text:'Private activity'}:null,
        sourceReady,setSource:async(o,h,t,s)=>{calls.push(['source',o.subject,h,t,s]);return true;},
        register:async(o,h,v,validate,proof)=>{
            assert.equal(validate(v.transport,v.endpoint),true);
            if(!proof)throw Error('endpoint_proof_required');
            if(!challengeIssued||proof.id!==id||proof.secret!==secret)throw Error('invalid_endpoint_proof');
            challengeIssued=false;calls.push(['register',o.subject,h]);return id;
        },
        beginProof:async()=>({id,secret}),
        active:async(o,h,i)=>{calls.push(['active',o.subject,h]);return i===id;},
        revoke:async(o,h,i)=>{calls.push(['revoke',o.subject,h]);return i===id;}
    },validateEndpoint:(t,e)=>t==='fcm'&&e==='test-opaque',sendProof:async(t,e,wake)=>{assert.equal(wake.eventId,'prove:'+secret);challengeIssued=true;return 'delivered';}};
    const server=createAccountApi({catalogUrl:issuer+'/catalog',issuer,store,publicOrigin:origin,
        notificationDelivery:enabled?delivery:null,fetchImpl:async()=>new Response('{}',{status:401})});
    await new Promise(r=>server.listen(0,'127.0.0.1',r));
    const request=(path,method='GET',body,headers={})=>fetch('http://127.0.0.1:'+server.address().port+'/api/v1/cloud/'+path,{
        method,headers:{cookie:'__Host-genycaster-account='+token,'x-genycaster-csrf':csrf,'content-type':'application/json',origin,...headers},
        ...(body===undefined?{}:{body:JSON.stringify(body)})
    });
    try{await run(request,calls);}finally{await new Promise(r=>server.close(r));}
}
test('push HTTP rejects absent config and does not enroll automatically',async()=>{
    await exercise(false,async(req,calls)=>{
        assert.equal((await req('push/subscriptions','POST',data)).status,503);
        assert.deepEqual(calls,[]);
    });
});
test('push HTTP resolves owner only from device cookie, requires CSRF and same origin',async()=>{
    await exercise(true,async(req,calls)=>{
        assert.equal((await req('push/subscriptions','POST',data,{cookie:''})).status,401);
        assert.equal((await req('push/subscriptions','POST',data,{'x-genycaster-csrf':'wrong'})).status,401);
        assert.equal((await req('push/subscriptions','POST',data,{origin:'https://evil.invalid'})).status,403);
        assert.equal((await req('push/subscriptions','POST',{...data,subject:'hypersnap:42'})).status,400);
        assert.equal((await req('push/active?id=https://evil.invalid')).status,400);
        assert.equal((await req('push/events','POST',data)).status,404);
        const registered=await req('push/subscriptions','POST',data);
        assert.equal(registered.status,202);assert.deepEqual(await registered.json(),{challengeId:id});
        assert.equal((await req('push/confirm','POST',{id,secret:'D'.repeat(43),subscription:data})).status,403);
        const proof={id,secret:'C'.repeat(43),subscription:data};
        assert.equal((await req('push/confirm','POST',proof,{'x-genycaster-csrf':'wrong'})).status,401);
        const confirmed=await req('push/confirm','POST',proof);
        assert.equal(confirmed.status,200);assert.deepEqual(await confirmed.json(),{id});
        assert.equal((await req('push/confirm','POST',proof)).status,403);
        assert.deepEqual(await (await req('push/active?id='+id)).json(),{active:true});
        assert.deepEqual(await (await req('push/subscriptions?id='+id,'DELETE')).json(),{revoked:true});
        assert.deepEqual(calls,[['register','farcaster:42',hash],['active','farcaster:42',hash],['revoke','farcaster:42',hash]]);
    });
});


test('local agent capability is isolated from ordinary account APIs and checks lease receipts',async()=>{
    const capability=randomBytes(32).toString('base64url');
    const calls=[];
    const delivery={transports:['linux-session'],validateEndpoint:()=>false,store:{
        sessionPoll:async(value,ack)=>{calls.push(ack);return value===capability?{subscriptionId:id,wake:null}:null;}
    }};
    const server=createAccountApi({catalogUrl:issuer+'/catalog',issuer,store:{getSession:async()=>null},publicOrigin:origin,
        notificationDelivery:delivery,fetchImpl:async()=>new Response('{}',{status:401})});
    await new Promise(r=>server.listen(0,'127.0.0.1',r));
    const request=(path,body={},headers={})=>fetch('http://127.0.0.1:'+server.address().port+'/api/v1/cloud/'+path,{
        method:'POST',headers:{authorization:'GenycasterSession '+capability,'content-type':'application/json',...headers},body:JSON.stringify(body)
    });
    try{
        assert.equal((await request('push/session/poll',{}, {cookie:'account=bad'})).status,403);
        assert.equal((await request('push/session/poll',{}, {origin})).status,403);
        assert.equal((await request('push/session/poll',{ack:{eventId:'prove:secret',leaseId:id}})).status,400);
        assert.equal((await request('push/session/poll',{subject:'farcaster:42'})).status,400);
        assert.equal((await request('push/session/poll',{}, {authorization:'Bearer '+capability})).status,401);
        assert.equal((await request('push/subscriptions',data)).status,401);
        assert.deepEqual(await (await request('push/session/poll')).json(),{subscriptionId:id,wake:null});
        assert.equal((await request('push/session/poll',{}, {authorization:'GenycasterSession '+'A'.repeat(43)})).status,401);
        assert.deepEqual(await (await request('push/session/poll',{ack:{eventId:'social:1',leaseId:id}})).json(),{subscriptionId:id,wake:null});
        assert.equal(calls.length,3);
    }finally{await new Promise(r=>server.close(r));}
});


test('pilot enrollment is scoped to the authenticated principal and does not block revocation',async()=>{
    await exercise(true,async(req,calls)=>{
        assert.deepEqual(await (await req('push/config')).json(),{transports:[],webPushPublicKey:null});
        assert.equal((await req('push/subscriptions','POST',data)).status,403);
        assert.equal((await req('push/confirm','POST',{id,secret:'C'.repeat(43),subscription:data})).status,403);
        assert.deepEqual(await (await req('push/subscriptions?id='+id,'DELETE')).json(),{revoked:true});
        assert.deepEqual(calls,[['revoke','farcaster:42',hash]]);
    },owner=>owner.subject==='farcaster:43');
    await exercise(true,async(req)=>{
        assert.deepEqual((await (await req('push/config')).json()).transports,['fcm']);
        assert.equal((await req('push/subscriptions','POST',data)).status,202);
    },owner=>owner.subject==='farcaster:42');
});

test('source mode is verified-device scoped, validated and limited to configured providers',async()=>{
    await exercise(true,async(req,calls)=>{
        assert.deepEqual((await (await req('push/config')).json()).sources,['hypersnap']);
        const body={transport:'fcm',source:'hypersnap'};
        assert.equal((await req('push/source','POST',body,{'x-genycaster-csrf':'wrong'})).status,401);
        assert.equal((await req('push/source','POST',{...body,source:'farcaster'})).status,400);
        assert.equal((await req('push/source','POST',{...body,subject:'hypersnap:42'})).status,400);
        assert.deepEqual(await (await req('push/source','POST',body)).json(),{source:'hypersnap'});
        assert.deepEqual(calls,[['source','farcaster:42',hash,'fcm','hypersnap']]);
    },undefined,true);
});

test('desktop poll is throttled before invoking the ledger',async()=>{
    let calls=0;
    const capability=randomBytes(32).toString('base64url');
    const server=createAccountApi({catalogUrl:issuer+'/catalog',issuer,store:{getSession:async()=>null},publicOrigin:origin,
        notificationDelivery:{transports:['linux-session'],store:{sessionPoll:async()=>{calls++;return {subscriptionId:id,wake:null};}}},
        fetchImpl:async()=>new Response('{}',{status:401})});
    await new Promise(r=>server.listen(0,'127.0.0.1',r));
    try{
        const url='http://127.0.0.1:'+server.address().port+'/api/v1/cloud/push/session/poll';
        const results=await Promise.all(Array.from({length:16},()=>fetch(url,{method:'POST',
            headers:{authorization:'GenycasterSession '+capability,'content-type':'application/json'},body:'{}'})));
        assert.ok(results.some(r=>r.status===429));
        assert.ok(results.every(r=>r.status===200||r.status===429));
        assert.equal(calls,results.filter(r=>r.status===200).length);
        assert.ok(calls<=10);
        assert.equal(results.find(r=>r.status===429).headers.get('retry-after'),'15');
        await Promise.all(results.map(r=>r.arrayBuffer()));
    }finally{await new Promise(r=>server.close(r));}
});

test('preview grants require a verified device; read capability cannot become account authority',async()=>{
    await exercise(true,async(req,calls)=>{
        assert.equal((await (await req('push/config')).json()).preview,true);
        const body={transport:'fcm',enabled:true};
        assert.equal((await req('push/preview','POST',body,{'x-genycaster-csrf':'bad'})).status,401);
        assert.equal((await req('push/preview','POST',body,{origin:'https://evil.invalid'})).status,403);
        assert.equal((await req('push/preview','POST',{...body,subject:'hypersnap:42'})).status,400);
        const grant=await req('push/preview','POST',body);
        assert.equal(grant.status,200);assert.equal(grant.headers.get('cache-control'),'no-store');
        const {capability}=await grant.json();
        const receipt={subscriptionId:id,eventId:'social:test'};
        const auth={cookie:'',authorization:'GenycasterPreview '+capability};
        assert.equal((await req('push/preview/read','POST',receipt,{authorization:auth.authorization})).status,403);
        assert.equal((await req('push/preview/read','POST',receipt,{...auth,origin:'https://evil.invalid'})).status,403);
        assert.equal((await req('push/preview/read','POST',{...receipt,url:'https://evil.invalid'},auth)).status,400);
        assert.equal((await req('push/preview/read','POST',receipt,{...auth,authorization:'GenycasterPreview '+'B'.repeat(43)})).status,404);
        const result=await req('push/preview/read','POST',receipt,auth);
        assert.equal(result.status,200);assert.equal(result.headers.get('cache-control'),'no-store');
        assert.deepEqual(await result.json(),{category:'reply',actor:'Alice',text:'Private activity'});
        assert.equal((await req('push/preview','POST',body,auth)).status,401);
        assert.deepEqual(calls,[['preview','farcaster:42',hash,'fcm',true]]);
    },undefined,true,true);
});

test('presentation capability authorizes count but private content requires independent preview consent',async()=>{
    await exercise(true,async(req)=>{
        const receipt={subscriptionId:id,eventId:'social:test'};
        const auth={cookie:'',origin:'',authorization:'GenycasterPresentation '+'P'.repeat(43)};
        assert.equal((await req('push/presentation/read','POST',receipt,{...auth,cookie:'account=bad'})).status,403);
        assert.equal((await req('push/presentation/read','POST',receipt,{...auth,origin})).status,403);
        assert.equal((await req('push/presentation/read','POST',{...receipt,subject:'farcaster:42'},auth)).status,400);
        assert.equal((await req('push/presentation/read','POST',receipt,{...auth,authorization:'GenycasterPresentation '+'X'.repeat(43)})).status,404);
        const result=await req('push/presentation/read','POST',receipt,auth);
        assert.equal(result.status,200);assert.equal(result.headers.get('cache-control'),'no-store');
        assert.deepEqual(await result.json(),{badge:{count:3,seenAt:1,observedAt:2}});
        const detailed=await req('push/presentation/read','POST',{...receipt,previewCapability:'A'.repeat(43)},auth);
        assert.deepEqual(await detailed.json(),{badge:{count:3,seenAt:1,observedAt:2},preview:{category:'reply',actor:'Alice',text:'Private activity'}});
    },undefined,true,true);
});

test('public web enrollment does not authorize other pilot transports',async()=>{
    await exercise(true,async(req,calls)=>{
        const config=await (await req('push/config')).json();
        assert.deepEqual(config.transports,['webpush']);
        assert.equal(config.webPushPublicKey,'K'.repeat(87));
        assert.equal((await req('push/subscriptions','POST',data)).status,403);
        assert.equal((await req('push/preview','POST',{transport:'fcm',enabled:true})).status,400);
        assert.equal((await req('push/source','POST',{transport:'fcm',source:'all'})).status,400);
        assert.deepEqual(calls,[]);
    },(_owner,transport)=>transport==='webpush',true,true,['fcm','webpush']);
});
