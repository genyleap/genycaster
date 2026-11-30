import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {createAccountApi} from '../server.mjs';
const issuer='https://identity.test',origin='https://genycaster.xyz';
const id='11111111-2222-4333-8444-555555555555';
const token='A'.repeat(43),csrf='B'.repeat(43),hash=createHash('sha256').update(token).digest('hex');
const data={transport:'fcm',endpoint:'test-opaque',kinds:['reply']};
async function exercise(enabled,run) {
    const calls=[];
    const store={
        cloudDevicesReady:()=>true,
        getSession:async h=>h===hash?{issuer,subject:'farcaster:42',csrf_token:csrf,auth_source:'device',device_key:'c'.repeat(64)}:null
    };
    const delivery={store:{
        register:async(o,h,v,validate)=>{calls.push(['register',o.subject,h]);assert.equal(validate(v.transport,v.endpoint),true);return id;},
        active:async(o,h,i)=>{calls.push(['active',o.subject,h]);return i===id;},
        revoke:async(o,h,i)=>{calls.push(['revoke',o.subject,h]);return i===id;}
    },validateEndpoint:(t,e)=>t==='fcm'&&e==='test-opaque'};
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
        assert.equal(registered.status,200);assert.deepEqual(await registered.json(),{id});
        assert.deepEqual(await (await req('push/active?id='+id)).json(),{active:true});
        assert.deepEqual(await (await req('push/subscriptions?id='+id,'DELETE')).json(),{revoked:true});
        assert.deepEqual(calls,[['register','farcaster:42',hash],['active','farcaster:42',hash],['revoke','farcaster:42',hash]]);
    });
});
