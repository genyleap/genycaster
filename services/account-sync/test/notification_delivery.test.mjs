import test from 'node:test';
import assert from 'node:assert/strict';
import {randomBytes} from 'node:crypto';
import {createDeliveryStore,createEndpointCipher,normalizeSubscription,normalizeEvent,wakeEnvelope,retryDelay,dispatchOne} from '../notification_delivery.mjs';
const id='11111111-2222-4333-8444-555555555555';
const owner={issuer:'https://openproof.qa.invalid',subject:'farcaster:42'};
const other={issuer:'hypersnap:native-registry',subject:'hypersnap:42'};
const event={eventId:'reply:1',kind:'reply',occurredAt:Date.now(),targetKind:'cast',targetId:'0x'+'a'.repeat(40)};
const subscription={transport:'fcm',endpoint:'test-opaque-token',kinds:['reply','mention']};
test('strict event schema and generic notification payload reject credential/URL injection',()=>{
    assert.deepEqual(normalizeEvent(event),event);
    assert.throws(()=>normalizeEvent({...event,targetId:'https://outside.invalid'}));
    assert.throws(()=>normalizeEvent({...event,privateKey:'no'}));
    assert.throws(()=>normalizeEvent({...event,eventId:'prove:'+'A'.repeat(43)}));
    assert.throws(()=>normalizeEvent({...event,occurredAt:Date.now()+600_000}));
    assert.throws(()=>normalizeSubscription({...subscription,issuer:'untrusted'}));
    assert.throws(()=>normalizeSubscription({...subscription,kinds:['reply','reply']}));
    assert.throws(()=>normalizeSubscription({...subscription,endpoint:'a'.repeat(5000)}));
    assert.deepEqual(wakeEnvelope(id),{version:1,kind:'inbox-wake',subscriptionId:id});
    assert.throws(()=>wakeEnvelope('https://outside.invalid'));
});
test('endpoint encryption is randomized and authenticated to the principal binding',()=>{
    const cipher=createEndpointCipher(Buffer.alloc(32,7));
    const a=cipher.encrypt('opaque-token','farcaster:42'), b=cipher.encrypt('opaque-token','farcaster:42');
    assert.notEqual(a,b);
    assert.equal(cipher.decrypt(a,'farcaster:42'),'opaque-token');
    assert.throws(()=>cipher.decrypt(a,'hypersnap:42'));
    assert.throws(()=>createEndpointCipher(Buffer.alloc(31)));
});
test('dispatcher handles expiration, missing adapters and transient failures without leaking tokens',async()=>{
    const lease={subscription_id:id,attempts:1};let result;
    const store={lease:async()=>lease,destination:async()=>({transport:'fcm',endpoint:'secret'}),settle:async(l,o)=>{assert.equal(l,lease);result=o;}};
    assert.equal(await dispatchOne(store,{fcm:async(token,payload)=>{assert.equal(token,'secret');assert.deepEqual(payload,wakeEnvelope(id));return 'expired';}}),true);
    assert.equal(result,'expired');
    await dispatchOne(store,{});assert.equal(result,'retry');
    await dispatchOne(store,{fcm:async()=>{throw Error('network error');}});assert.equal(result,'retry');
    store.destination=async()=>null;await dispatchOne(store,{});assert.equal(result,'terminal');
    store.lease=async()=>null;assert.equal(await dispatchOne(store,{}),false);
    assert.deepEqual([1,2,3,8].map(retryDelay),[30,60,120,3600]);
});
const qa=process.env.GENYCASTER_QA_DATABASE_URL;
test('PostgreSQL: authenticated registration, cursor CAS, dedupe, lease, expiry and protocol isolation',{skip:!qa},async()=>{
    const url=new URL(qa);
    assert.equal(url.pathname,'/genycaster_qa');
    assert.ok(['127.0.0.1','localhost','[::1]'].includes(url.hostname));
    const pg=await import('pg');const pool=new pg.default.Pool({connectionString:qa});
    const store=createDeliveryStore(pool,createEndpointCipher(Buffer.alloc(32,8)));
    const token=()=>randomBytes(32).toString('hex');
    const fid=(2n**32n+BigInt('0x'+randomBytes(5).toString('hex'))).toString();
    const owner={issuer:'https://openproof.qa.invalid',subject:'farcaster:'+fid};
    const other={issuer:'hypersnap:native-registry',subject:'hypersnap:'+fid};
    const subscription={transport:'fcm',endpoint:'test-'+token(),kinds:['reply','mention']};
    const key=token(),key2=token(),hash=token(),hash2=token(),csrf=randomBytes(32).toString('base64url');
    try {
        for(const [o,k,h] of [[owner,key,hash],[other,key2,hash2]]) {
            await pool.query('INSERT INTO cloud_device_credentials(issuer,subject,public_key) VALUES($1,$2,$3)',[o.issuer,o.subject,k]);
            await pool.query("INSERT INTO account_sessions(token_hash,issuer,subject,csrf_token,expires_at,device_key,auth_source) VALUES($1,$2,$3,$4,now()+interval '1 hour',$5,'device')",[h,o.issuer,o.subject,csrf,k]);
        }
        const validate=(t,e)=>t==='fcm'&&e.startsWith('test-');
        await assert.rejects(store.register(owner,hash2,subscription,validate),/invalid_notification_owner/);
        await assert.rejects(store.register(owner,hash,subscription,()=>false),/transport_unavailable/);
        const a=await store.register(owner,hash,subscription,validate);
        const b=await store.register(other,hash2,{...subscription,endpoint:'test-'+token()},validate);
        const event={eventId:'reply:1',kind:'reply',occurredAt:Date.now(),targetKind:'cast',targetId:'0x'+'a'.repeat(40)};
        assert.equal(await store.active(owner,hash,a),true);
        assert.equal(await store.active(other,hash2,a),false);
        assert.equal(await store.revoke(other,hash2,a),false);
        await assert.rejects(store.register(other,hash2,subscription,validate),e=>e.code==='23505');
        assert.equal(await store.active(other,hash2,b),true); // rollback preserved prior lease
        assert.equal(await store.ingest(owner,'source','','c1',[event,event]),true);
        assert.equal(await store.ingest(owner,'source','','c2',[{...event,eventId:'stale'}]),false);
        assert.equal(await store.ingest(owner,'source','c1','c2',[event,{...event,eventId:'follow:1',kind:'follow',targetKind:'profile',targetId:'123'}]),true);
        const [l1,l2]=await Promise.all([store.lease(),store.lease()]);
        const lease=l1||l2;assert.ok(lease);assert.ok(!l1||!l2);
        assert.equal(lease.subscription_id,a);
        assert.deepEqual(await store.destination(lease),{transport:'fcm',endpoint:subscription.endpoint,category:'reply'});
        await store.settle(lease,'retry');assert.equal(await store.lease(),null);
        await pool.query("UPDATE notification_deliveries SET next_attempt_at=now() WHERE subscription_id=$1",[a]);
        const retry=await store.lease();assert.equal(retry.attempts,2);
        await store.settle(retry,'delivered');assert.equal(await store.lease(),null);
        assert.equal(await store.ingest(owner,'source','c2','c3',[{...event,eventId:'reply:2'}]),true);
        const inFlight=await store.lease();assert.ok(inFlight);
        await pool.query('DELETE FROM account_sessions WHERE token_hash=$1',[hash]);
        assert.equal(await store.destination(inFlight),null);
        assert.equal(await store.active(owner,hash,a),false);
        assert.equal(await store.lease(),null);
        assert.equal(await store.active(other,hash2,b),true);
        await store.ingest(other,'source','','c1',[event]);
        const second=await store.lease();assert.equal(second.subscription_id,b);
        await store.settle(second,'expired');assert.equal(await store.active(other,hash2,b),false);
    }finally{
        await pool.query('DELETE FROM notification_source_cursors WHERE (issuer=$1 AND subject=$2) OR (issuer=$3 AND subject=$4)',[owner.issuer,owner.subject,other.issuer,other.subject]);
        await pool.query('DELETE FROM notification_events WHERE (issuer=$1 AND subject=$2) OR (issuer=$3 AND subject=$4)',[owner.issuer,owner.subject,other.issuer,other.subject]);
        await pool.query('DELETE FROM cloud_device_credentials WHERE public_key=$1 OR public_key=$2',[key,key2]);
        await pool.end();
    }
});

test('dispatcher supplies only the trusted FCM category, not actor or text',async()=>{
    const lease={subscription_id:id,event_id:'social:fixture',attempts:1};
    const store={lease:async()=>lease,destination:async()=>({transport:'fcm',endpoint:'secret',category:'reply',actor:'private',text:'private'}),
        settle:async(l,outcome)=>assert.equal(outcome,'delivered')};
    assert.equal(await dispatchOne(store,{fcm:async(token,payload)=>{
        assert.deepEqual(payload,{...wakeEnvelope(id,lease.event_id),category:'reply'});return 'delivered';
    }}),true);
});
