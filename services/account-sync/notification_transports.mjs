// Outbound transports. Destinations are fixed or explicitly allowlisted.
import {createPrivateKey,sign,ECDH,createECDH} from 'node:crypto';
import {connect} from 'node:http2';
import {generateRequestDetails} from 'web-push';
import {wakeEnvelope,kinds} from './notification_delivery.mjs';

const b64=v=>Buffer.from(JSON.stringify(v)).toString('base64url');
function jwt(header,body,key,algorithm,options={}) {
    const data=b64(header)+'.'+b64(body);
    return data+'.'+sign(algorithm,Buffer.from(data),{key,...options}).toString('base64url');
}
const tokenOk=v=>typeof v==='string'&&/^[A-Za-z0-9:_-]{20,4096}$/.test(v);
const appleToken=v=>typeof v==='string'&&/^(?:[0-9a-f]{2}){16,128}$/.test(v);
const retry=s=>s===401||s===403||s===408||s===429||s>=500;
const deadline=signal=>signal?AbortSignal.any([signal,AbortSignal.timeout(12000)]):AbortSignal.timeout(12000);
async function json(response) {
    if(!response.body)return {};
    const reader=response.body.getReader(),chunks=[];let size=0;
    try {
        for(;;){const {done,value}=await reader.read();if(done)break;
            size+=value.byteLength;if(size>16384){await reader.cancel();return {};}chunks.push(Buffer.from(value));}
        return JSON.parse(Buffer.concat(chunks).toString('utf8'));
    }catch{return {};}finally{reader.releaseLock();}
}
export function createFcmAdapter({projectId,clientEmail,privateKey,packageName,activityCategories=false,fetchImpl=fetch,now=Date.now}) {
    if(typeof activityCategories!=='boolean'||!/^[a-z][a-z0-9-]{4,62}$/.test(projectId||'')||
        !/^[A-Za-z0-9._+-]+@[A-Za-z0-9.-]+\.gserviceaccount\.com$/.test(clientEmail||'')||
        !/^[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+$/.test(packageName||''))throw Error('invalid_fcm_configuration');
    const key=createPrivateKey(privateKey);
    if(key.asymmetricKeyType!=='rsa'||key.asymmetricKeyDetails.modulusLength<2048)throw Error('invalid_fcm_key');
    let cached=null,pending=null;
    async function access(signal) {
        if(cached&&cached.expires>now()+60000)return cached.value;
        if(!pending)pending=(async()=>{
            const iat=Math.floor(now()/1000),aud='https://oauth2.googleapis.com/token';
            const assertion=jwt({alg:'RS256',typ:'JWT'},{iss:clientEmail,scope:'https://www.googleapis.com/auth/firebase.messaging',aud,iat,exp:iat+3600},key,'RSA-SHA256');
            const r=await fetchImpl(aud,{method:'POST',redirect:'error',signal,
                body:new URLSearchParams({grant_type:'urn:ietf:params:oauth:grant-type:jwt-bearer',assertion})});
            const v=await json(r);
            if(!r.ok||typeof v.access_token!=='string'||!/^[A-Za-z0-9._~+\/-]{20,8192}={0,2}$/.test(v.access_token)
                ||!Number.isFinite(v.expires_in)||v.expires_in<60)throw Error('fcm_auth_failed');
            cached={value:v.access_token,expires:now()+Math.min(v.expires_in,3600)*1000};return cached.value;
        })().finally(()=>{pending=null;});
        return pending;
    }
    return {validate:tokenOk,async send(token,wake,{signal}={}){
        if(!tokenOk(token))return 'terminal';
        const hint=wakeEnvelope(wake.subscriptionId,wake.eventId),limit=deadline(signal),bearer=await access(limit);
        if(activityCategories&&hint.version===2&&!hint.eventId.startsWith('prove:')&&kinds.includes(wake.category))
            hint.category=wake.category;
        // Data-only: native receiver must check local account binding before showing.
        const r=await fetchImpl('https://fcm.googleapis.com/v1/projects/'+projectId+'/messages:send',{
            method:'POST',redirect:'error',signal:limit,headers:{authorization:'Bearer '+bearer,'content-type':'application/json'},
            body:JSON.stringify({message:{token,data:{...hint,version:String(hint.version)},
                android:{priority:'HIGH',ttl:'300s',restricted_package_name:packageName}}})});
        const result=await json(r);
        if(r.ok)return 'delivered';
        if(r.status===401)cached=null;
        if(r.status===404&&Array.isArray(result?.error?.details)&&result.error.details.some(d=>d?.['@type']==='type.googleapis.com/google.firebase.fcm.v1.FcmError'&&d.errorCode==='UNREGISTERED'))return 'expired';
        return retry(r.status)?'retry':'terminal';
    }};
}
export function apnsRequest(origin,headers,body,signal) {
    return new Promise((resolve,reject)=>{
        const session=connect(origin,{minVersion:'TLSv1.2'});let stream,finished=false;
        const finish=(error,result)=>{
            if(finished)return;finished=true;signal.removeEventListener('abort',abort);
            stream?.destroy();session.destroy();if(error)reject(error);else resolve(result);
        };
        const abort=()=>finish(Error('apns_timeout'));
        session.on('error',e=>finish(e));signal.addEventListener('abort',abort,{once:true});
        if(signal.aborted){abort();return;}
        try{stream=session.request(headers);}catch(e){finish(e);return;}
        let status=0,bytes=0;const chunks=[];
        stream.on('response',h=>{status=Number(h[':status']);});
        stream.on('data',chunk=>{bytes+=chunk.length;if(bytes>16384)finish(Error('apns_response_limit'));else chunks.push(chunk);});
        stream.on('error',e=>finish(e));
        stream.on('end',()=>{let result={};try{result=JSON.parse(Buffer.concat(chunks).toString('utf8'));}catch{}finish(null,{status,reason:result.reason});});
        stream.end(body);
    });
}
export function createApnsAdapter({teamId,keyId,privateKey,topic,sandbox=false,request=apnsRequest,now=Date.now}) {
    if(!/^[A-Z0-9]{10}$/.test(teamId||'')||!/^[A-Z0-9]{10}$/.test(keyId||'')||
        !/^[A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)+$/.test(topic||'')||typeof sandbox!=='boolean')throw Error('invalid_apns_configuration');
    const key=createPrivateKey(privateKey);
    if(key.asymmetricKeyType!=='ec'||key.asymmetricKeyDetails.namedCurve!=='prime256v1')throw Error('invalid_apns_key');
    const origin=sandbox?'https://api.sandbox.push.apple.com':'https://api.push.apple.com';
    let cached='',issued=0;
    return {validate:appleToken,async send(token,wake,{signal}={}){
        if(!appleToken(token))return 'terminal';
        const hint=wakeEnvelope(wake.subscriptionId,wake.eventId),time=Math.floor(now()/1000);
        if(!cached||time-issued>=2700){issued=time;cached=jwt({alg:'ES256',kid:keyId},{iss:teamId,iat:time},key,'sha256',{dsaEncoding:'ieee-p1363'});}
        const result=await request(origin,{':method':'POST',':path':'/3/device/'+token,authorization:'bearer '+cached,
            'apns-topic':topic,'apns-push-type':'alert','apns-priority':'10','apns-expiration':String(time+(hint.eventId?.startsWith('prove:')?90:300)),
            'apns-collapse-id':hint.subscriptionId},JSON.stringify({aps:{alert:{'title-loc-key':'genycaster.notifications.system_title','loc-key':hint.eventId?.startsWith('prove:')?'genycaster.notifications.system_verification':'genycaster.notifications.system_activity'}},...hint}),deadline(signal));
        if(result.status===200)return 'delivered';
        if(result.status===410&&result.reason==='Unregistered')return 'expired';
        if(result.status===403&&result.reason==='ExpiredProviderToken')cached='';
        return retry(result.status)?'retry':'terminal';
    }};
}
const webHosts=new Set(['fcm.googleapis.com','updates.push.services.mozilla.com','web.push.apple.com']);
function decode64(v,length) {
    if(typeof v!=='string'||!/^[A-Za-z0-9_-]+$/.test(v))throw Error('invalid_webpush_key');
    const d=Buffer.from(v,'base64url');
    if(d.length!==length||d.toString('base64url')!==v)throw Error('invalid_webpush_key');
    return d;
}
function webSubscription(raw) {
    if(typeof raw!=='string'||Buffer.byteLength(raw)>4096)throw Error('invalid_webpush_subscription');
    const v=JSON.parse(raw),url=new URL(v.endpoint);
    if(Object.keys(v).sort().join(',')!=='endpoint,keys'||Object.keys(v.keys).sort().join(',')!=='auth,p256dh'
        ||url.protocol!=='https:'||url.username||url.password||url.port||url.hash||!webHosts.has(url.hostname)
        ||url.pathname==='/'||url.href!==v.endpoint)throw Error('invalid_webpush_endpoint');
    ECDH.convertKey(decode64(v.keys.p256dh,65),'prime256v1');decode64(v.keys.auth,16);return v;
}
export function createWebPushAdapter({subject,publicKey,privateKey,fetchImpl=fetch}) {
    if(typeof subject!=='string'||!/^mailto:[^\s@]+@[^\s@]+$/.test(subject))throw Error('invalid_vapid_subject');
    const ec=createECDH('prime256v1');ec.setPrivateKey(decode64(privateKey,32));
    if(!ec.getPublicKey().equals(decode64(publicKey,65)))throw Error('invalid_vapid_key_pair');
    const vapidDetails={subject,publicKey,privateKey};
    return {publicKey,validate(raw){try{webSubscription(raw);return true;}catch{return false;}},
        async send(raw,wake,{signal}={}){
            let sub;try{sub=webSubscription(raw);}catch{return 'terminal';}
            const details=generateRequestDetails(sub,JSON.stringify(wakeEnvelope(wake.subscriptionId,wake.eventId)),{vapidDetails,TTL:300,urgency:'normal',contentEncoding:'aes128gcm'});
            if(details.endpoint!==sub.endpoint)throw Error('webpush_endpoint_changed');
            const r=await fetchImpl(details.endpoint,{method:details.method,headers:details.headers,body:details.body,redirect:'error',signal:deadline(signal)});
            await r.body?.cancel();
            if(r.ok)return 'delivered';
            if(r.status===404||r.status===410)return 'expired';
            return retry(r.status)?'retry':'terminal';
        }};
}

// Windows App SDK / Entra WNS raw delivery. NSIS distribution does not
// imply a registered COM activation identity; enable only after qualification.
function wnsChannel(raw) {
    if(typeof raw!=='string'||raw.length>4096)throw Error('invalid_wns_channel');
    const url=new URL(raw);
    if(url.protocol!=='https:'||url.username||url.password||url.port||url.hash||
        !/^(?:[a-z0-9-]+\.)+notify\.windows\.com$/.test(url.hostname)||(url.pathname==='/'&&!url.searchParams.get('token'))||url.href!==raw)
        throw Error('invalid_wns_channel');
    return url.href;
}
export function createWnsAdapter({tenantId,clientId,clientSecret,fetchImpl=fetch,now=Date.now}) {
    const guid=v=>typeof v==='string'&&/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i.test(v);
    if(!guid(tenantId)||!guid(clientId)||typeof clientSecret!=='string'||clientSecret.length<16||clientSecret.length>4096)
        throw Error('invalid_wns_configuration');
    let cached=null,pending=null;
    async function access(signal) {
        if(cached&&cached.expires>now()+60000)return cached.value;
        if(!pending)pending=(async()=>{
            const r=await fetchImpl('https://login.microsoftonline.com/'+tenantId+'/oauth2/v2.0/token',
                {method:'POST',redirect:'error',signal,body:new URLSearchParams({
                    grant_type:'client_credentials',client_id:clientId,client_secret:clientSecret,scope:'https://wns.windows.com/.default'})});
            const v=await json(r),seconds=Number(v.expires_in);
            if(!r.ok||typeof v.access_token!=='string'||!/^[A-Za-z0-9._~+\/-]{20,8192}={0,2}$/.test(v.access_token)
                ||!Number.isFinite(seconds)||seconds<60)throw Error('wns_auth_failed');
            cached={value:v.access_token,expires:now()+Math.min(seconds,3600)*1000};return cached.value;
        })().finally(()=>{pending=null;});
        return pending;
    }
    return {validate(raw){try{wnsChannel(raw);return true;}catch{return false;}},
        async send(raw,wake,{signal}={}){
            let url;try{url=wnsChannel(raw);}catch{return 'terminal';}
            const limit=deadline(signal),bearer=await access(limit);
            const r=await fetchImpl(url,{method:'POST',redirect:'error',signal:limit,
                headers:{authorization:'Bearer '+bearer,'content-type':'application/octet-stream',
                    'x-wns-type':'wns/raw','x-wns-ttl':'300','x-wns-cache-policy':'no-cache'},
                body:JSON.stringify(wakeEnvelope(wake.subscriptionId,wake.eventId))});
            await r.body?.cancel();
            if(r.status===401)cached=null;
            if(r.status===404||r.status===410)return 'expired';
            if(r.status===200) {
                const notificationStatus=r.headers.get('x-wns-notificationstatus');
                return notificationStatus==='dropped'||notificationStatus==='channelthrottled'?'retry':'delivered';
            }
            return retry(r.status)||r.status===406?'retry':'terminal';
        }};
}
