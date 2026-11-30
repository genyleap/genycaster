import test from 'node:test';
import assert from 'node:assert/strict';
import {generateKeyPairSync,createECDH,randomBytes,verify} from 'node:crypto';
import {createFcmAdapter,createApnsAdapter,createWebPushAdapter,createWnsAdapter} from '../notification_transports.mjs';
import {wakeEnvelope} from '../notification_delivery.mjs';
const wake=wakeEnvelope('11111111-2222-4333-8444-555555555555');
const token='fake-token-12345678901234567890';
const pem=key=>key.export({format:'pem',type:'pkcs8'});
const decode=v=>JSON.parse(Buffer.from(v,'base64url'));
test('FCM signs OAuth assertion, caches access token, uses data-only payload and distinguishes expiration',async()=>{
    const pair=generateKeyPairSync('rsa',{modulusLength:2048});
    let auth=0,sends=0,status=200,detail=null;
    const adapter=createFcmAdapter({projectId:'test-project',clientEmail:'test@test-project.iam.gserviceaccount.com',
        privateKey:pem(pair.privateKey),packageName:'com.genyleap.genycaster',fetchImpl:async(url,opts)=>{
            assert.equal(opts.redirect,'error');
            if(url==='https://oauth2.googleapis.com/token'){
                auth++;
                const [h,p,s]=opts.body.get('assertion').split('.');
                assert.equal(decode(h).alg,'RS256');assert.equal(decode(p).aud,url);
                assert.ok(verify('RSA-SHA256',Buffer.from(h+'.'+p),pair.publicKey,Buffer.from(s,'base64url')));
                return Response.json({access_token:'test-bearer-token-123456789',expires_in:3600});
            }
            assert.equal(url,'https://fcm.googleapis.com/v1/projects/test-project/messages:send');sends++;
            const {message}=JSON.parse(opts.body);
            assert.equal(message.token,token);assert.equal(message.notification,undefined);
            assert.deepEqual(message.data,{...wake,version:'1'});
            assert.equal(message.android.restricted_package_name,'com.genyleap.genycaster');
            return Response.json(detail||{}, {status});
        }});
    assert.equal(await adapter.send(token,wake),'delivered');
    status=404;assert.equal(await adapter.send(token,wake),'terminal');
    detail={error:{details:[{'@type':'type.googleapis.com/google.firebase.fcm.v1.FcmError',errorCode:'UNREGISTERED'}]}};
    assert.equal(await adapter.send(token,wake),'expired');
    status=429;assert.equal(await adapter.send(token,wake),'retry');
    status=401;assert.equal(await adapter.send(token,wake),'retry');
    status=200;assert.equal(await adapter.send(token,wake),'delivered');
    assert.equal(auth,2);assert.equal(sends,6);
    assert.equal(await adapter.send('https://evil.test',wake),'terminal');
});
test('APNs signs ES256, sends generic alert only to configured topic and classifies invalidation',async()=>{
    const pair=generateKeyPairSync('ec',{namedCurve:'prime256v1'});
    let status=200,reason,firstJwt,expectedWake=wake;
    const adapter=createApnsAdapter({teamId:'TEAM123456',keyId:'KEY1234567',topic:'com.genyleap.genycaster',privateKey:pem(pair.privateKey),
        sandbox:true,request:async(origin,headers,body)=>{
            assert.equal(origin,'https://api.sandbox.push.apple.com');
            assert.equal(headers[':path'],'/3/device/'+'ab'.repeat(32));assert.equal(headers['apns-topic'],'com.genyleap.genycaster');
            assert.equal(headers['apns-push-type'],'alert');
            const raw=headers.authorization.slice(7),[h,p,s]=raw.split('.');
            assert.equal(decode(h).alg,'ES256');assert.equal(decode(p).iss,'TEAM123456');
            assert.ok(verify('sha256',Buffer.from(h+'.'+p),{key:pair.publicKey,dsaEncoding:'ieee-p1363'},Buffer.from(s,'base64url')));
            if(!firstJwt)firstJwt=raw;else assert.equal(raw,firstJwt);
            assert.deepEqual(JSON.parse(body),{aps:{alert:{'title-loc-key':'genycaster.notifications.system_title','loc-key':expectedWake.eventId?.startsWith('prove:')?'genycaster.notifications.system_verification':'genycaster.notifications.system_activity'}},...expectedWake});
            return {status,reason};
        }});
    assert.equal(await adapter.send('ab'.repeat(32),wake),'delivered');
    status=410;reason='Unregistered';assert.equal(await adapter.send('ab'.repeat(32),wake),'expired');
    status=400;reason='BadDeviceToken';assert.equal(await adapter.send('ab'.repeat(32),wake),'terminal');
    status=503;assert.equal(await adapter.send('ab'.repeat(32),wake),'retry');
    status=200;expectedWake={...wake,version:2,eventId:'prove:'+'A'.repeat(43)};
    assert.equal(await adapter.send('ab'.repeat(32),expectedWake),'delivered');
});
test('Web Push validates actual EC keys, encrypts payload, rejects arbitrary origins and redirects',async()=>{
    const vapid=createECDH('prime256v1');vapid.generateKeys();
    const client=createECDH('prime256v1');client.generateKeys();
    let status=201,requests=0;
    const adapter=createWebPushAdapter({subject:'mailto:push@example.test',publicKey:vapid.getPublicKey().toString('base64url'),
        privateKey:Buffer.concat([Buffer.alloc(32-vapid.getPrivateKey().length),vapid.getPrivateKey()]).toString('base64url'),
        fetchImpl:async(url,opts)=>{
            requests++;assert.equal(url,'https://fcm.googleapis.com/fcm/send/example');
            assert.equal(opts.redirect,'error');assert.equal(opts.method,'POST');
            assert.ok(!Buffer.from(opts.body).includes(Buffer.from(wake.subscriptionId)));
            const headers=new Headers(opts.headers);assert.equal(headers.get('content-encoding'),'aes128gcm');
            assert.match(headers.get('authorization'),/^vapid /i);
            return new Response(null,{status});
        }});
    const sub={endpoint:'https://fcm.googleapis.com/fcm/send/example',keys:{p256dh:client.getPublicKey().toString('base64url'),auth:randomBytes(16).toString('base64url')}};
    assert.equal(adapter.validate(JSON.stringify(sub)),true);
    for(const endpoint of ['http://fcm.googleapis.com/fcm/send/example','https://fcm.googleapis.com.evil.test/a','https://127.0.0.1/a','https://evil.test@fcm.googleapis.com/a','https://fcm.googleapis.com:444/a']){
        const raw=JSON.stringify({...sub,endpoint});
        assert.equal(adapter.validate(raw),false);assert.equal(await adapter.send(raw,wake),'terminal');
    }
    assert.equal(await adapter.send(JSON.stringify(sub),wake),'delivered');
    status=410;assert.equal(await adapter.send(JSON.stringify(sub),wake),'expired');
    status=503;assert.equal(await adapter.send(JSON.stringify(sub),wake),'retry');
    assert.equal(requests,3);
});

test('WNS uses configured Entra tenant, raw receipt and allowlisted channel only',async()=>{
    const tenant='11111111-2222-4333-8444-555555555555',client='22222222-2222-4333-8444-555555555555';
    let status=200,auth=0,sends=0;
    const adapter=createWnsAdapter({tenantId:tenant,clientId:client,clientSecret:'fixture-secret-only-123',
        fetchImpl:async(url,opts)=>{
            assert.equal(opts.redirect,'error');
            if(url.startsWith('https://login.microsoftonline.com/')){
                auth++;assert.equal(url,'https://login.microsoftonline.com/'+tenant+'/oauth2/v2.0/token');
                assert.equal(opts.body.get('scope'),'https://wns.windows.com/.default');
                return Response.json({access_token:'fixture-bearer-1234567890',expires_in:'3600'});
            }
            sends++;assert.equal(url,'https://db5.notify.windows.com/channel/example');
            assert.equal(opts.headers['x-wns-type'],'wns/raw');assert.deepEqual(JSON.parse(opts.body),wake);
            return new Response(null,{status});
        }});
    const endpoint='https://db5.notify.windows.com/channel/example';
    assert.equal(await adapter.send(endpoint,wake),'delivered');
    status=410;assert.equal(await adapter.send(endpoint,wake),'expired');
    status=503;assert.equal(await adapter.send(endpoint,wake),'retry');
    assert.equal(await adapter.send('https://db5.notify.windows.com.evil.test/a',wake),'terminal');
    assert.equal(adapter.validate('https://db5.notify.windows.com/?token=example'),true);
    assert.equal(auth,1);assert.equal(sends,3);
});

test('FCM activity hints are explicit, enum-only, absent from proof and legacy wakes',async()=>{
    const pair=generateKeyPairSync('rsa',{modulusLength:2048});
    const messages=[];
    const options={projectId:'test-project',clientEmail:'test@test-project.iam.gserviceaccount.com',
        privateKey:pem(pair.privateKey),packageName:'com.genyleap.genycaster',
        fetchImpl:async(url,opts)=>{
            if(url==='https://oauth2.googleapis.com/token')return Response.json({access_token:'test-bearer-token-123456789',expires_in:3600});
            messages.push(JSON.parse(opts.body).message);return Response.json({});
        }};
    const event=wakeEnvelope(wake.subscriptionId,'social:fixture');
    const enabled=createFcmAdapter({...options,activityCategories:true});
    const disabled=createFcmAdapter(options);
    for(const [adapter,payload] of [[enabled,{...event,category:'reply',actor:'secret',text:'secret'}],
        [enabled,{...event,category:'arbitrary private text'}],
        [disabled,{...event,category:'reply'}],
        [enabled,{...wake,category:'reply'}],
        [enabled,{...wakeEnvelope(wake.subscriptionId,'prove:'+'A'.repeat(43)),category:'reply'}]])
        assert.equal(await adapter.send(token,payload),'delivered');
    assert.deepEqual(messages[0].data,{...event,version:'2',category:'reply'});
    assert.ok(messages.every(m=>!m.notification&&!m.data.actor&&!m.data.text));
    assert.ok(messages.slice(1).every(m=>!Object.hasOwn(m.data,'category')));
    assert.throws(()=>createFcmAdapter({...options,activityCategories:'true'}));
});
