import test from 'node:test';
import assert from 'node:assert/strict';
import {normalizeIndexedNotifications,createIndexedNotificationSource,runNotificationIngestion} from '../notification_ingestion.mjs';
import {drainNotificationQueue,runNotificationWorker} from '../notification_worker.mjs';
const now=Date.now(),time=Math.floor(now/1000),hash='a'.repeat(40);
const owner={issuer:'https://identity.example.test',subject:'farcaster:42',cursor:'',first_subscribed_ms:String(now-60000)};
test('normalize provider notification aliases, stable identity, author mismatch and unsafe FIDs',()=>{
    const reply={type:'cast-reply',timestamp:time,user:{fid:7},cast:{hash,author:{fid:7}}};
    const reaction={type:'like',timestamp:time,cast:{hash,author:{fid:42}},reactions:[{user:{fid:8}},{user:{fid:7}}]};
    const rows=[reply,{...reply,type:'reply'},reaction,{...reaction,reactions:[...reaction.reactions].reverse()},
        {...reply,cast:{hash:'b'.repeat(40),author:{fid:42}}},{type:'follow',timestamp:time,user:{fid:9007199254740992}}];
    const r=normalizeIndexedNotifications({notifications:rows},'42',now);
    assert.equal(r.events.length,2);
    assert.equal(r.events[0].targetId,'0x'+hash);
    assert.equal(r.events[1].kind,'reaction');
});
test('source is fixed to configured protocol and paginates only a bounded fresh window',async()=>{
    const calls=[];
    const source=createIndexedNotificationSource({network:'farcaster',issuer:owner.issuer,origin:'https://read.example.test',apiKey:'test-key',now:()=>now,
        fetchImpl:async(url,options)=>{
            calls.push(String(url));assert.equal(options.redirect,'error');
            assert.equal(options.headers['x-api-key'],'test-key');
            return Response.json({notifications:[{type:'follow',timestamp:time,user:{fid:7}}],next:{cursor:calls.length===1?'next':null}});
        }});
    await assert.rejects(source.read({...owner,subject:'hypersnap:42'}),/principal/);
    const result=await source.read(owner);
    assert.equal(result.events.length,1);assert.deepEqual(result.badgeTimes,[time*1000]);assert.equal(result.covered,true);assert.equal(calls.length,2);
    assert.match(calls[1],/cursor=next/);
});
test('HyperSnap previews are bound to the native issuer and cannot read an equal Farcaster FID',async()=>{
    const native={...owner,issuer:'hypersnap:native-registry',subject:'hypersnap:42'};
    let reads=0;
    const source=createIndexedNotificationSource({network:'hypersnap',issuer:native.issuer,
        origin:'https://hypersnap.example.test',now:()=>now,fetchImpl:async(url,options)=>{
            reads++;
            assert.equal(url.origin,'https://hypersnap.example.test');
            assert.equal(url.searchParams.get('fid'),'42');
            assert.equal(options.redirect,'error');
            return Response.json({notifications:[
                {type:'reply',timestamp:time,user:{fid:7,display_name:'Alice'},cast:{hash,author:{fid:7},text:'Hello'}},
                {type:'like',timestamp:time,cast:{hash,author:{fid:42},text:'Original post'},reactions:[{user:{fid:8}},{user:{fid:7}}]}
            ]});
        }});
    await assert.rejects(source.read(owner),/principal/);
    await assert.rejects(source.read({...native,subject:owner.subject}),/principal/);
    await assert.rejects(source.read({...native,issuer:owner.issuer}),/principal/);
    assert.equal(reads,0);
    const result=await source.read(native);
    assert.equal(reads,1);
    assert.equal(result.covered,true);
    assert.deepEqual(result.events.find(e=>e.kind==='reply').preview,{actor:'Alice',text:'Hello'});
    assert.equal(result.events.find(e=>e.kind==='reaction').preview,undefined);
});
test('ingestion scopes enrollment and respects cancellation',async()=>{
    const controller=new AbortController(),events=[];
    const store={sourceOwners:async()=>[owner],ingest:async(o,source,cursor,next,rows)=>{
        assert.equal(o,owner);assert.equal(cursor,'');assert.equal(next,String(now));events.push(...rows);
        controller.abort();return true;
    }};
    const fresh={eventId:'fresh',occurredAt:now-1000},old={eventId:'old',occurredAt:now-120000};
    await runNotificationIngestion(store,[{name:'farcaster-indexed-v2',network:'farcaster',issuer:owner.issuer,
        read:async()=>({events:[fresh,old],covered:true})}],{signal:controller.signal,now:()=>now});
    assert.deepEqual(events,[fresh]);
});
test('worker drains bounded batches and prunes without a UI process',async()=>{
    let leases=0,settled=0,prunes=0;
    const runtime={store:{lease:async()=>{leases++;return {subscription_id:'11111111-2222-4333-8444-555555555555',attempts:1};},
        destination:async()=>null,settle:async()=>settled++,prune:async()=>prunes++},senders:{}};
    assert.equal(await drainNotificationQueue(runtime,{limit:3}),3);assert.equal(settled,3);
    const controller=new AbortController();
    await runNotificationWorker(runtime,{signal:controller.signal,onMetric:m=>{assert.equal(m.processed,16);controller.abort();}});
    assert.equal(prunes,1);assert.equal(leases,19);
});

test('ingestion preserves all rows across bounded transactional batches',async()=>{
    const controller=new AbortController(),batches=[];
    const events=Array.from({length:251},(_,i)=>({eventId:'event:'+i,occurredAt:now-1000}));
    const store={sourceOwners:async()=>[owner],ingest:async(o,source,cursor,next,rows)=>{
        assert.equal(cursor,'');batches.push({next,count:rows.length});
        if(batches.length===3)controller.abort();return true;
    }};
    await runNotificationIngestion(store,[{name:'farcaster-indexed-v2',network:'farcaster',issuer:owner.issuer,
        read:async()=>({events,covered:true})}],{signal:controller.signal,now:()=>now});
    assert.deepEqual(batches,[{next:'',count:100},{next:'',count:100},{next:String(now),count:51}]);
});

test('optional preview extraction does not misattribute grouped reactions or expose original cast text',()=>{
    const rows=[
        {type:'reply',timestamp:time,user:{fid:7,display_name:'Alice'},cast:{hash,author:{fid:7},text:'Hello'}},
        {type:'like',timestamp:time,cast:{hash,author:{fid:42},text:'Original post'},reactions:[{user:{fid:8,display_name:'Bob'}},{user:{fid:7,display_name:'Alice'}}]},
        {type:'follow',timestamp:time,user:{fid:9,display_name:'Carol'}}];
    const events=normalizeIndexedNotifications({notifications:rows},'42',now).events;
    assert.deepEqual(events[0].preview,{actor:'Alice',text:'Hello'});
    assert.equal(events[1].preview,undefined);
    assert.deepEqual(events[2].preview,{actor:'Carol',text:''});
});

test('compact authored messages and complementary same-FID profile fields retain previews',()=>{
    const avatar='https://i.imgur.com/avatar.png';
    const person={fid:7,display_name:'Alice',pfp_url:avatar};
    const rows=[
        {type:'reply',timestamp:time,user:person,cast:{hash,text:'Compact reply'}},
        {type:'mention',timestamp:time,user:{user:{fid:7,display_name:'Alice'}},cast:{hash,author:{fid:7,pfp_url:avatar}},text:'Envelope mention'},
        {type:'quote',timestamp:time,user:{fid:7,display_name:'Alice'},cast:{hash,author:{fid:8,pfp_url:avatar},text:'Wrong author'}},
        {type:'recast',timestamp:time,user:person,cast:{hash,author:{fid:42},text:'Original cast'}},
        {type:'reply',timestamp:time,user:person,cast:{hash:'b'.repeat(40),author:{display_name:'Unknown'},text:'Unverified author'}}];
    const result=normalizeIndexedNotifications({notifications:rows},'42',now).events;
    assert.deepEqual(result.map(e=>e.preview),[
        {actor:'Alice',text:'Compact reply',avatar},
        {actor:'Alice',text:'Envelope mention',avatar},
        {actor:'Alice',text:'',avatar},
        {actor:'Alice',text:'',avatar}
    ]);
});
