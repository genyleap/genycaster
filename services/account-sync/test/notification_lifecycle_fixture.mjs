// Shared QA scenario; accepts a real pg pool or an isolated embedded PostgreSQL test engine.
import assert from 'node:assert/strict';
import {randomBytes} from 'node:crypto';
import {createPgStore} from '../pg_store.mjs';
const token=()=>randomBytes(32).toString('hex');
const csrf=()=>randomBytes(32).toString('base64url');

export async function exerciseNotificationLifecycle(pool,network='farcaster') {
    const fid=(2n**32n+BigInt('0x'+randomBytes(5).toString('hex'))).toString();
    const owner={issuer:network==='hypersnap'?'hypersnap:native-registry':'https://openproof.qa.invalid',subject:network+':'+fid};
    const sender={issuer:owner.issuer,subject:network+':'+(BigInt(fid)+1n),fid:(BigInt(fid)+1n).toString()};
    const deviceKey=token(),old=token(),fresh=token();
    const account=await createPgStore('postgres://fixture',{poolFactory:()=>pool});
    const ledger=account.createNotificationDelivery(Buffer.alloc(32,7));
    assert.ok(ledger);
    const subscription={transport:'fcm',endpoint:'test-'+token(),kinds:['reply','buzz']};
    const validate=(transport,value)=>transport==='fcm'&&value.startsWith('test-');

    try {
        await account.enrollCloudDevice(owner,deviceKey);
        await account.createSession({...owner,deviceKey,authSource:'device'},old,csrf());
        await assert.rejects(ledger.register(owner,old,subscription,validate),/endpoint_proof_required/);
        const proof=await ledger.beginProof(owner,old,subscription,validate);
        await assert.rejects(ledger.beginProof(owner,old,subscription,validate),/endpoint_proof_limit/);
        await assert.rejects(ledger.register(owner,old,subscription,validate,{...proof,secret:'A'.repeat(43)}),/invalid_endpoint_proof/);
        await assert.rejects(ledger.register(owner,old,{...subscription,kinds:['reply']},validate,proof),/invalid_endpoint_proof/);
        const id=await ledger.register(owner,old,subscription,validate,proof);
        await assert.rejects(ledger.register(owner,old,subscription,validate,proof),/invalid_endpoint_proof/);
        const event={eventId:'reply:1',kind:'reply',occurredAt:Date.now(),targetKind:'cast',targetId:'0x'+'a'.repeat(40)};
        assert.equal(await ledger.register(owner,old,subscription,validate),id);
        assert.equal((await ledger.current(owner,old,'fcm')).id,id);
        assert.equal((await ledger.sourceOwners(owner.issuer,network,'source','',16)).length,1);
        assert.equal((await ledger.sourceOwners(owner.issuer,network==='farcaster'?'hypersnap':'farcaster','source','',16)).length,0);
        assert.equal(await ledger.ingest(owner,'source','','1',[event,event]),true);
        const first=await ledger.lease();assert.equal(first.subscription_id,id);
        assert.deepEqual(await ledger.target(owner,old,id,event.eventId),{kind:'cast',id:event.targetId});
        await account.createSession({...owner,deviceKey,authSource:'device'},fresh,csrf());
        assert.equal(await ledger.active(owner,old,id),false);
        assert.equal(await ledger.active(owner,fresh,id),true);
        assert.deepEqual(await ledger.destination(first),{transport:'fcm',endpoint:subscription.endpoint,category:'reply'});
        await ledger.settle(first,'delivered');
        await assert.rejects(ledger.register(owner,old,subscription,validate),/invalid_notification_owner/);
        await ledger.ingest(owner,'source','1','2',[{...event,eventId:'reply:2'}]);
        const next=await ledger.lease();assert.ok(next);
        assert.equal(await ledger.register(owner,fresh,{...subscription,kinds:['buzz']},validate),id);
        assert.equal(await ledger.destination(next),null);
        await ledger.settle(next,'terminal');
        assert.equal(await ledger.register(owner,fresh,subscription,validate),id);
        await ledger.ingest(owner,'source','2','3',[{...event,eventId:'old',occurredAt:Date.now()-600000}]);
        assert.equal(await ledger.lease(),null);
        await pool.query('INSERT INTO genybuzz_preferences(issuer,subject,enabled) VALUES($1,$2,true)',[owner.issuer,owner.subject]);
        const buzz=await account.sendBuzz(sender,{...owner,context:'profile'});
        assert.equal(buzz.status,'sent');
        const push=await ledger.lease();assert.equal(push.event_id,'buzz:'+buzz.id);
        assert.ok(await ledger.destination(push));
        await pool.query('UPDATE genybuzz_preferences SET enabled=false WHERE issuer=$1 AND subject=$2',[owner.issuer,owner.subject]);
        assert.equal(await ledger.destination(push),null);
        await ledger.settle(push,'terminal');
        const replacement={...subscription,endpoint:'test-'+token()};
        await assert.rejects(ledger.register(owner,fresh,replacement,validate),/endpoint_proof_required/);
        const newProof=await ledger.beginProof(owner,fresh,replacement,validate);
        const rotated=await ledger.register(owner,fresh,replacement,validate,newProof);
        assert.notEqual(rotated,id);assert.equal(await ledger.active(owner,fresh,id),false);
        assert.equal(await ledger.active(owner,fresh,rotated),true);
        if(ledger.previewReady){
            const grant=await ledger.setPreview(owner,fresh,'fcm',true);
            assert.equal(grant.id,rotated);assert.ok(grant.capability);
            const previewEvent={...event,eventId:'preview:fixture',occurredAt:Date.now()+500,preview:{actor:'Alice',text:'Private activity'}};
            assert.equal(await ledger.ingest(owner,'source','3','3',[previewEvent]),true);
            const lease=await ledger.lease();assert.equal(lease.event_id,previewEvent.eventId);
            assert.deepEqual(await ledger.readPreview(grant.capability,rotated,previewEvent.eventId),
                {category:'reply',actor:'Alice',text:'Private activity'});
            assert.equal(await ledger.readPreview(csrf(),rotated,previewEvent.eventId),null);
            assert.equal(await ledger.readPreview(grant.capability,id,previewEvent.eventId),null);
            const encrypted=await pool.query('SELECT preview_encrypted FROM notification_events WHERE issuer=$1 AND subject=$2 AND event_id=$3',
                [owner.issuer,owner.subject,previewEvent.eventId]);
            assert.ok(encrypted.rows[0].preview_encrypted);
            assert.ok(!encrypted.rows[0].preview_encrypted.includes('Private activity'));
            assert.equal((await ledger.setPreview(owner,fresh,'fcm',false)).enabled,false);
            assert.equal(await ledger.readPreview(grant.capability,rotated,previewEvent.eventId),null);
            await ledger.settle(lease,'delivered');
        }
        // A Linux agent receives only its scoped queue. It cannot consume a
        // remote transport's lease or acknowledge another session's delivery.
        const capability=csrf();
        const local={transport:'linux-session',endpoint:capability,kinds:['reply']};
        const validateLocal=(t,e)=>t==='linux-session'&&e===capability;
        const localId=await ledger.register(owner,fresh,local,validateLocal);
        assert.equal((await ledger.current(owner,fresh,'linux-session')).id,localId);
        assert.equal(await ledger.sessionPoll(csrf()),null);
        await ledger.ingest(owner,'source','3','4',[{...event,eventId:'reply:local',occurredAt:Date.now()}]);
        const remote=await ledger.lease();assert.equal(remote.subscription_id,rotated);
        await ledger.settle(remote,'delivered');
        assert.equal(await ledger.lease(),null);
        const delivery=await ledger.sessionPoll(capability);
        assert.equal(delivery.subscriptionId,localId);
        assert.equal(delivery.wake.eventId,'reply:local');
        assert.equal(delivery.category,ledger.previewReady?undefined:'reply');
        assert.deepEqual(await ledger.target(owner,fresh,localId,'reply:local'),{kind:'cast',id:event.targetId});
        assert.deepEqual(await ledger.sessionPoll(capability,{eventId:'reply:local',leaseId:remote.lease_id}),{subscriptionId:localId,wake:null});
        assert.deepEqual(await ledger.sessionPoll(capability,{eventId:'reply:local',leaseId:delivery.leaseId}),{subscriptionId:localId,wake:null});
        const badgeAt=Date.now();
        await ledger.ingest(owner,network+'-indexed-v2','',JSON.stringify({v:1,at:badgeAt,times:[badgeAt-1000,badgeAt-2000]}),[]);
        assert.equal((await ledger.sessionPoll(capability)).badge.count,2);
        let presentationCapability;
        if(ledger.previewReady){
            presentationCapability=(await ledger.current(owner,fresh,'fcm')).presentationCapability;
            assert.match(presentationCapability,/^[A-Za-z0-9_-]{43}$/);
            const mobile=await ledger.readPresentation(presentationCapability,rotated,'reply:local');
            assert.deepEqual(mobile?.badge,{count:2,observedAt:badgeAt,seenAt:0});
            assert.equal(await ledger.readPresentation(csrf(),rotated,'reply:local'),null);
            assert.equal(await ledger.readPresentation(presentationCapability,id,'reply:local'),null);
            assert.equal(await ledger.readPresentation(presentationCapability,rotated,'prove:secret'),null);
            // Turning previews off leaves only the separately scoped badge grant.
            assert.equal(mobile.preview,undefined);
        }

        await account.putNotificationSeen(owner,badgeAt-1500);
        assert.equal((await ledger.sessionPoll(capability)).badge.count,1);
        await account.putNotificationSeen(owner,badgeAt);
        assert.equal((await ledger.sessionPoll(capability)).badge.count,0);
        const delivered=await pool.query('SELECT delivered_at FROM notification_deliveries WHERE subscription_id=$1 AND event_id=$2',[localId,'reply:local']);
        assert.ok(delivered.rows[0].delivered_at);
        for(const native of [{transport:'apns',endpoint:'ab'.repeat(32),kinds:['reply']},
            {transport:'wns',endpoint:'https://db5.notify.windows.com/?token=example',kinds:['reply']}]) {
            const valid=(t,e)=>t===native.transport&&e===native.endpoint;
            await assert.rejects(ledger.register(owner,fresh,native,valid),/endpoint_proof_required/);
            const challenge=await ledger.beginProof(owner,fresh,native,valid);
            const nativeId=await ledger.register(owner,fresh,native,valid,challenge);
            assert.equal(await ledger.active(owner,fresh,nativeId),true);
            await assert.rejects(ledger.register(owner,fresh,native,valid,challenge),/invalid_endpoint_proof/);
        }
        if(ledger.sourceReady){
            const mode=await ledger.current(owner,fresh,'linux-session');
            assert.equal(mode.source,'all');
            assert.equal(await ledger.setSource(owner,old,'linux-session','hypersnap'),false);
            assert.equal(await ledger.setSource(owner,fresh,'linux-session','hypersnap'),true);
            const newEvent={...event,eventId:'source-filtered',occurredAt:Date.now()+500};
            await ledger.ingest(owner,'source-fc','','1',[newEvent],'farcaster');
            assert.equal((await ledger.sessionPoll(capability)).wake,null);
            await ledger.ingest(owner,'source-hs','','1',[newEvent],'hypersnap');
            const hs=await ledger.sessionPoll(capability);
            assert.equal(hs.wake.eventId,newEvent.eventId);
            await ledger.sessionPoll(capability,{eventId:newEvent.eventId,leaseId:hs.leaseId});
            assert.equal(await ledger.setSource(owner,fresh,'linux-session','all'),true);
            const both={...event,eventId:'source-both',occurredAt:Date.now()+500};
            await ledger.ingest(owner,'source-fc','1','2',[both],'farcaster');
            await ledger.ingest(owner,'source-hs','1','2',[both],'hypersnap');
            const once=await ledger.sessionPoll(capability);
            assert.equal(once.wake.eventId,both.eventId);
            assert.equal((await ledger.sessionPoll(capability,{eventId:both.eventId,leaseId:once.leaseId})).wake,null);
            const queued={...event,eventId:'source-pending',occurredAt:Date.now()+500};
            await ledger.ingest(owner,'source-fc','2','3',[queued],'farcaster');
            assert.equal(await ledger.setSource(owner,fresh,'linux-session','hypersnap'),true);
            assert.equal((await ledger.sessionPoll(capability)).wake,null);
        }
        await account.revokeCloudDevice(owner,deviceKey);
        assert.equal(await ledger.sessionPoll(capability),null);
        assert.equal(await ledger.active(owner,fresh,rotated),false);
        if(presentationCapability)assert.equal(await ledger.readPresentation(presentationCapability,rotated,'reply:local'),null);
        await ledger.prune();
    }finally {
        // Scoped cleanup. The real CI database itself is disposable.
        await pool.query('DELETE FROM notifications WHERE issuer=$1 AND subject=$2',[owner.issuer,owner.subject]);
        await pool.query('DELETE FROM notification_events WHERE issuer=$1 AND subject=$2',[owner.issuer,owner.subject]);
        await pool.query('DELETE FROM notification_source_cursors WHERE issuer=$1 AND subject=$2',[owner.issuer,owner.subject]);
        await pool.query('DELETE FROM genybuzz_events WHERE recipient_issuer=$1 AND recipient_subject=$2',[owner.issuer,owner.subject]);
        await pool.query('DELETE FROM cloud_device_credentials WHERE issuer=$1 AND subject=$2',[owner.issuer,owner.subject]);
    }
}
