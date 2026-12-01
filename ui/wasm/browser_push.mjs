// Browser permission, PushManager and verified cloud session are separate
// authorities. The page never persists an authentication cookie or CSRF token.
import {deployment} from './deployment_config.mjs';
export const allKinds=Object.freeze(['reply','mention','reaction','recast','follow','quote','buzz']);
const uuid=s=>typeof s==='string'&&/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(s);
const validReceipt=s=>typeof s==='string'&&/^[A-Za-z0-9:_-]{1,192}$/.test(s);
const validKinds=v=>Array.isArray(v)&&v.length>0&&new Set(v).size===v.length&&v.every(k=>allKinds.includes(k));
const validPrincipal=(network,fid)=>['farcaster','hypersnap'].includes(network)&&typeof fid==='string'&&/^[1-9][0-9]{0,19}$/.test(fid);
const targetOk=t=>t&&((t.kind==='inbox'&&t.id==='')||(t.kind==='cast'&&/^0x[0-9a-f]{40}$/.test(t.id))
    ||(t.kind==='profile'&&typeof t.id==='string'&&/^[1-9][0-9]{0,19}$/.test(t.id)&&BigInt(t.id)<=18446744073709551615n));
export function createPushBindingStore(environment=globalThis) {
    function open() {
        return new Promise((resolve,reject)=>{
            const request=environment.indexedDB.open('genycaster-push-v1',1);
            request.onupgradeneeded=()=>request.result.createObjectStore('binding');
            request.onsuccess=()=>resolve(request.result);request.onerror=()=>reject(Error('push_storage_unavailable'));
            request.onblocked=()=>reject(Error('push_storage_unavailable'));
        });
    }
    async function access(mode,value,key="active") {
        const db=await open();
        try{return await new Promise((resolve,reject)=>{
            const tx=db.transaction('binding',mode),store=tx.objectStore('binding');
            const request=mode==='readonly'?store.get(key):value?store.put(value,key):store.delete(key);
            tx.oncomplete=()=>resolve(request.result);tx.onerror=()=>reject(Error('push_storage_unavailable'));
            tx.onabort=()=>reject(Error('push_storage_unavailable'));
        });}finally{db.close();}
    }
    async function setForegroundBadge(count,seenAt) {
        const db=await open();
        try{
            return await new Promise((resolve,reject)=>{
                const tx=db.transaction('binding','readwrite'),store=tx.objectStore('binding');
                const local=store.get('active');
                let accepted=false;
                local.onsuccess=()=>{
                    if(local.result?.id){
                        const prior=store.get('badge');
                        prior.onsuccess=()=>{
                            const last=prior.result;
                            if(last?.id===local.result.id&&last.seenAt>seenAt)return;
                            store.put({id:local.result.id,seenAt,observedAt:Date.now()},'badge');
                            accepted=true;
                        };
                    }
                };
                tx.oncomplete=()=>resolve(accepted);
                tx.onerror=reject;tx.onabort=reject;
            });
        }finally{db.close();}
    }
    return {get:()=>access('readonly'),set:value=>access('readwrite',value),setForegroundBadge,
        setLanguage:tag=>access('readwrite',tag,'language')};
}
export function createBrowserPushClient({environment=globalThis,fetchImpl=environment.fetch.bind(environment),
    binding=createPushBindingStore(environment)}={}) {
    let prepared=null,revision=0,waitingForProof=false,pendingAttempt=null;
    const sleep=ms=>new Promise(resolve=>(environment.setTimeout||globalThis.setTimeout)(resolve,ms));
    const proofs=new Map();
    environment.navigator?.serviceWorker?.addEventListener?.('message',event=>{
        const data=event.data;
        if(!waitingForProof||data?.type!=='genycaster-push-proof'||!uuid(data.id)
            ||typeof data.secret!=='string'||!/^[A-Za-z0-9_-]{43}$/.test(data.secret)
            ||!event.source?.scriptURL||event.source.scriptURL.split('?')[0]!==new URL('genycaster-sw.js',environment.location.href).href)return;
        if(proofs.size>=8)proofs.delete(proofs.keys().next().value);
        proofs.set(data.id,data.secret);
    });
    async function waitForProof(id,op) {
        const until=Date.now()+65000;
        while(Date.now()<until){
            check(op);
            if(proofs.has(id))return proofs.get(id);
            await sleep(250);
        }
        throw Error('push_proof_timeout');
    }
    const supported=()=>environment.isSecureContext===true&&environment.location?.origin===deployment.publicOrigin
        &&typeof environment.Notification?.requestPermission==='function'&&!!environment.navigator?.serviceWorker
        &&!!environment.PushManager&&!!environment.indexedDB;
    const request=async(path,opts={})=>{
        const response=await fetchImpl('/api/v1/cloud/'+path,{credentials:'same-origin',cache:'no-store',
            redirect:'error',signal:AbortSignal.timeout(12000),...opts});
        if(!response.ok){
            if(response.status===429)throw Error('push_retry_later');
            throw Error(response.status===401?'push_account_unavailable':'push_service_unavailable');
        }
        const raw=await response.text();if(raw.length>4096)throw Error('push_service_unavailable');
        return JSON.parse(raw);
    };
    const session=async(network,fid)=>{
        const body=await request('session');
        const issuer=network==='hypersnap'?'hypersnap:native-registry':deployment.openProofIssuer;
        if(!validPrincipal(network,fid)||body.issuer!==issuer||body.subject!==network+':'+fid
            ||body.fid!==fid||body.auth_source!=='device'||!/^[A-Za-z0-9_-]{43}$/.test(body.csrf_token||''))
            throw Error('push_account_unavailable');
        return body;
    };
    const check=op=>{if(op!==revision)throw Error('push_account_changed');};
    const headers=csrf=>({'content-type':'application/json','x-genycaster-csrf':csrf});
    const state=(values={})=>({supported:supported(),available:false,enabled:false,registered:false,
        permission:environment.Notification?.permission||'unsupported',kinds:[...allKinds],sources:[],source:'all',previewSupported:false,previewEnabled:false,...values});
    async function activeWorker(op) {
        const sw=environment.navigator.serviceWorker;
        const root=new URL('/',environment.location.origin).href;
        const expected=new URL('/genycaster-sw.js',root).href;
        const deadline=Date.now()+10000;
        // Loader registration is asynchronous on WebKit. Prefer its existing
        // registration; never wait indefinitely on serviceWorker.ready.
        let reg=await sw.getRegistration(root);check(op);
        if(!reg&&typeof sw.register==='function'){
            reg=await sw.register(expected+'?mode=push',{scope:'/',updateViaCache:'none'});
            check(op);
        }
        while(reg&&!reg.active&&Date.now()<deadline){
            await sleep(250);check(op);
            reg=await sw.getRegistration(root);check(op);
        }
        if(!reg?.active||!reg.pushManager)return null;
        if(reg.active.scriptURL&&reg.active.scriptURL.split('?')[0]!==expected)return null;
        return reg;
    }
    async function refresh(network,fid) {
        const op=++revision;prepared=null;
        if(!supported())return state();
        try{
            const account=await session(network,fid);
            const [config,current]=await Promise.all([request('push/config'),request('push/current?transport=webpush')]);
            check(op);
            if(!config.transports?.includes('webpush')||!/^[A-Za-z0-9_-]{87}$/.test(config.webPushPublicKey||''))return state({reason:'enrollment_unavailable'});
            const reg=await activeWorker(op);
            check(op);
            if(!reg)return state({reason:'worker_unavailable'});
            const sub=await reg.pushManager.getSubscription(),local=await binding.get();
            check(op);
            const remote=current.subscription;
            const registered=uuid(remote?.id)&&local?.id===remote.id&&local?.subject===account.subject;
            const enabled=environment.Notification.permission==='granted'&&!!sub&&registered;
            const sources=Array.isArray(config.sources)?config.sources.filter(s=>s==='farcaster'||s==='hypersnap'):[];
            const previewSupported=config.preview===true;
            const previewEnabled=registered&&previewSupported&&/^[A-Za-z0-9_-]{43}$/.test(local?.previewCapability||'');
            prepared={network,fid,reg,publicKey:config.webPushPublicKey,remote,enabled,registered,sources,previewSupported,previewEnabled};
            return state({available:true,enabled,registered,previewSupported,previewEnabled,remoteRegistered:uuid(remote?.id),sources,source:remote?.source||'all',kinds:validKinds(remote?.kinds)?remote.kinds:[...allKinds]});
        }catch(error){return state({error:'unavailable',reason:error?.message==='push_account_unavailable'?'account_unavailable':'refresh_failed'});}
    }
    async function register(p,kinds,op,allowSubscribe) {
        if(!validKinds(kinds))throw Error('push_invalid_preferences');
        const account=await session(p.network,p.fid);check(op);
        let sub=await p.reg.pushManager.getSubscription();check(op);
        // A different local owner must not reuse a browser subscription.
        const old=await binding.get();check(op);
        const attemptMatches=()=>pendingAttempt?.subject===account.subject&&
            pendingAttempt.endpoint===sub?.toJSON().endpoint;
        const currentOwner=old?.subject===account.subject&&old?.id===p.remote?.id;
        if(sub&&!currentOwner&&!attemptMatches()) {
            if(!allowSubscribe)throw Error('push_account_changed');
            await sub.unsubscribe();sub=null;check(op);
        }
        if(!sub&&allowSubscribe) {
            const key=Uint8Array.from(environment.atob(p.publicKey.replace(/-/g,'+').replace(/_/g,'/')),c=>c.charCodeAt(0));
            sub=await p.reg.pushManager.subscribe({userVisibleOnly:true,applicationServerKey:key});
        }
        if(!sub)throw Error('push_subscription_unavailable');
        check(op);
        const json=sub.toJSON(),endpoint=JSON.stringify({endpoint:json.endpoint,keys:json.keys});
        if(attemptMatches()&&pendingAttempt.retryAt>Date.now())throw Error('push_retry_later');
        pendingAttempt={subject:account.subject,endpoint:json.endpoint,retryAt:currentOwner?0:Date.now()+95000};
        const subscription={transport:'webpush',endpoint,kinds};
        let result;
        waitingForProof=true;proofs.clear();
        try{
            result=await request('push/subscriptions',{method:'POST',headers:headers(account.csrf_token),
                body:JSON.stringify(subscription)});
            check(op);
            if(uuid(result.challengeId)){
                pendingAttempt.retryAt=Date.now()+95000;
                const secret=await waitForProof(result.challengeId,op);
                const current=await session(p.network,p.fid);check(op);
                result=await request('push/confirm',{method:'POST',headers:headers(current.csrf_token),
                    body:JSON.stringify({id:result.challengeId,secret,subscription})});
            }
            check(op);
        }catch(error){
            if(op===revision&&pendingAttempt&&error?.message==='push_retry_later')pendingAttempt.retryAt=Date.now()+95000;
            throw error;
        }finally{waitingForProof=false;proofs.clear();}
        if(!uuid(result.id))throw Error('push_service_unavailable');
        const previewCapability=old?.id===result.id&&old?.subject===account.subject?old.previewCapability:null;
        await binding.set({id:result.id,subject:account.subject,...(previewCapability?{previewCapability}:{})});
        if(op!==revision){
            // A late registration must not resurrect local opt-in after sign-out.
            const current=await binding.get();
            if(current?.id===result.id&&current?.subject===account.subject)await binding.set(null);
            check(op);
        }
        pendingAttempt=null;
        p.remote={id:result.id,kinds,source:p.remote?.id===result.id?p.remote.source||'all':'all'};p.enabled=true;p.registered=true;p.previewEnabled=!!previewCapability;
        return state({available:true,enabled:true,registered:true,kinds,sources:p.sources,source:p.remote.source,previewSupported:p.previewSupported,previewEnabled:p.previewEnabled});
    }
    function enable(kinds,allowPermissionPrompt=true) {
        const p=prepared,op=++revision;
        if(!p||!supported())return Promise.resolve(state());
        // The permission request is made synchronously in the original user
        // gesture; no automatic prompt during page load or account restore.
        const currentPermission=environment.Notification.permission;
        if(currentPermission!=='granted'&&!allowPermissionPrompt)
            return Promise.resolve(state({available:true,permission:currentPermission,previewSupported:p.previewSupported,sources:p.sources}));
        const permission=currentPermission==='granted'?'granted':environment.Notification.requestPermission();
        return Promise.resolve(permission).then(result=>{
            check(op);
            if(result!=='granted')return state({available:true,permission:result});
            return register(p,kinds,op,true);
        }).catch(error=>state({available:true,enabled:p.enabled,registered:!!p.registered,remoteRegistered:uuid(p.remote?.id),
            previewSupported:p.previewSupported,previewEnabled:p.previewEnabled,sources:p.sources,error:'registration_failed',
            reason:error?.message==='push_retry_later'?'retry_later':'registration_failed'}));
    }
    function preferences(kinds) {
        const p=prepared,op=++revision;
        if(!p?.enabled)return Promise.resolve(state({available:!!p}));
        return register(p,kinds,op,false).catch(()=>state({available:true,enabled:p.enabled,registered:uuid(p.remote?.id),kinds:p.remote?.kinds,previewSupported:p.previewSupported,previewEnabled:p.previewEnabled,error:'registration_failed'}));
    }
    async function setSource(source) {
        const p=prepared,op=++revision;
        if(!p?.enabled||!p.sources.length||!(source==='all'||p.sources.includes(source)))return state({error:'unavailable'});
        try{
            const account=await session(p.network,p.fid);check(op);
            const result=await request('push/source',{method:'POST',headers:headers(account.csrf_token),
                body:JSON.stringify({transport:'webpush',source})});check(op);
            if(result.source!==source)throw Error('push_source_failed');
            p.remote.source=source;
            return state({available:true,enabled:true,registered:true,kinds:p.remote.kinds,sources:p.sources,source,previewSupported:p.previewSupported,previewEnabled:p.previewEnabled});
        }catch{return state({available:true,enabled:p.enabled,registered:uuid(p.remote?.id),
            kinds:p.remote?.kinds,sources:p.sources,source:p.remote?.source||'all',previewSupported:p.previewSupported,previewEnabled:p.previewEnabled,error:'unavailable'});}
    }
    async function closeAlerts(reg) {
        try{for(const alert of await reg?.getNotifications?.()||[])
            if(alert.tag?.startsWith('genycaster-inbox'))alert.close();}catch{}
    }
    async function setPreview(enabled) {
        const p=prepared,op=++revision;
        const resultState=(error)=>state({available:!!p,enabled:!!p?.enabled,registered:uuid(p?.remote?.id),
            kinds:p?.remote?.kinds||[...allKinds],sources:p?.sources||[],source:p?.remote?.source||'all',
            previewSupported:!!p?.previewSupported,previewEnabled:!!p?.previewEnabled,...(error?{error}:{})});
        if(!p?.enabled||(enabled&&!p.previewSupported)||typeof enabled!=='boolean')return resultState('unavailable');
        try{
            const local=await binding.get();check(op);
            if(local?.id!==p.remote.id||local?.subject!==p.network+':'+p.fid)throw Error('push_account_changed');
            if(!enabled){
                // Remove the local read capability before any remote request.
                await binding.set({id:local.id,subject:local.subject});check(op);
                p.previewEnabled=false;await closeAlerts(p.reg);check(op);
            }
            const account=await session(p.network,p.fid);check(op);
            const result=await request('push/preview',{method:'POST',headers:headers(account.csrf_token),
                body:JSON.stringify({transport:'webpush',enabled})});check(op);
            if(result.id!==local.id||result.enabled!==enabled)throw Error('push_preview_failed');
            if(enabled){
                if(!/^[A-Za-z0-9_-]{43}$/.test(result.capability||''))throw Error('push_preview_failed');
                await binding.set({id:local.id,subject:local.subject,previewCapability:result.capability});
                if(op!==revision){
                    const latest=await binding.get();
                    if(latest?.previewCapability===result.capability)await binding.set(null);
                    check(op);
                }
                p.previewEnabled=true;
            }
            return resultState();
        }catch{return resultState('unavailable');}
    }
    async function disable(network=prepared?.network,fid=prepared?.fid) {
        const p=prepared,op=++revision;pendingAttempt=null;
        // The local gate goes first, even if config/permission changed or
        // there is no prepared client after restart. Retire any remote binding
        // using the verified current account, never the previous account.
        await binding.set(null);check(op);if(p){p.enabled=false;p.previewEnabled=false;}
        try{await environment.navigator?.clearAppBadge?.();}catch{}
        try{
            const reg=p?.reg??await environment.navigator?.serviceWorker?.getRegistration(environment.location.href);
            await closeAlerts(reg);
            const sub=await reg?.pushManager?.getSubscription();
            check(op);if(sub)await sub.unsubscribe();
        }catch{}
        check(op);
        let failed=false;
        try{
            const account=await session(network,fid);check(op);
            const current=await request('push/current?transport=webpush');check(op);
            if(uuid(current.subscription?.id))await request('push/subscriptions?id='+current.subscription.id,
                {method:'DELETE',headers:headers(account.csrf_token)});
        }catch{failed=true;}
        check(op);if(p)p.remote=null;
        return state({available:!!p,...(failed?{error:'unavailable'}:{})});
    }
    async function clear() {
        ++revision;prepared=null;pendingAttempt=null;waitingForProof=false;proofs.clear();
        try{await binding.set(null);}catch{}
        try{await environment.navigator?.clearAppBadge?.();}catch{}
        try{
            const reg=await environment.navigator?.serviceWorker?.getRegistration(environment.location.href);
            await closeAlerts(reg);
            const sub=await reg?.pushManager?.getSubscription();if(sub)await sub.unsubscribe();
        }catch{}
    }
    async function resolveActivation(network,fid,receipt) {
        if(!uuid(receipt?.subscriptionId)||!validReceipt(receipt?.eventId))return null;
        const op=revision;
        try{
            const account=await session(network,fid),local=await binding.get();
            check(op);
            if(local?.id!==receipt.subscriptionId||local?.subject!==account.subject)return null;
            const query=new URLSearchParams({id:receipt.subscriptionId,event:receipt.eventId});
            const result=await request('push/target?'+query);
            check(op);return targetOk(result.target)?result.target:null;
        }catch{return null;}
    }
    async function setForegroundBadge(count,seenAt) {
        if(!Number.isInteger(count)||count<0||count>100||!Number.isSafeInteger(seenAt)||seenAt<0)return;
        try{await binding.setForegroundBadge?.(count,seenAt);}catch{}
    }
    async function setLanguage(tag) {
        if(typeof tag==='string'&&/^(system|[a-z]{2,3})$/.test(tag))
            await binding.setLanguage?.(tag);
    }
    return {refresh,enable,preferences,setSource,setPreview,disable,clear,resolveActivation,supported,setLanguage,setForegroundBadge};
}
