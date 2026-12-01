/* Public application assets only. Never cache user API responses or credentials. */
"use strict";
const CACHE="genycaster-static-v17";
// The packager fills this slot from the reviewed Qt translation catalogs.
// Never make a network request for localization during a push callback.
const NOTIFICATION_CATALOG=/* notification-catalog:begin */null/* notification-catalog:end */;
// Safari needs Web Push but must never route WASM startup through a fetch handler.
const PUSH_ONLY=new URL(self.location.href).searchParams.get("mode")==="push";
const WASM_HASH=/^genycaster\.[0-9a-f]{20}\.wasm$/;
// Explicit allowlist: a same-origin .json/.html URL might contain personal
// account data. Never cache arbitrary paths based solely on file extension.
const PUBLIC_FILES=new Set([
    "genycaster.html","genycaster.js","qtloader.js",
    "genycaster.worker.js","genycaster.data",
    "genycaster-loader.js","genycaster-assets.json","genycaster-assets.js",
    "genycaster-sw.js","genycaster.webmanifest","genycaster-icon.svg",
    "genycaster-brand.svg","genycaster-wordmark.svg","genycaster-wordmark-dark.svg",
    "favicon.ico","favicon-16x16.png","favicon-32x32.png","favicon-48x48.png",
    "genycaster-192.png","genycaster-512.png",
    "genycaster-boot-icon.svg","intro-base.svg","intro-farcaster.svg","intro-hypersnap.svg","intro-openproof.svg","genycaster-update-icon.svg","apple-touch-icon.png",
    "apple-touch-icon-precomposed.png",
    "secure_signer_vault.mjs","farcaster_protocol.mjs",
    "browser_protocol_signer.mjs","browser_device_session.mjs","browser_account_session.mjs","browser_push.mjs",
    "browser_media_upload.mjs","client_image_optimizer.mjs",
    // Deployment authority is never stored in offline caches.
    "farcaster_recovery.mjs","recovery-phrase-dialog.mjs",
    "browser_setup_wallet.mjs","hypersnap_native_account.mjs","hypersnap_native_pow_worker.mjs","farcaster_new_account.mjs","farcaster_custody_recovery.mjs","openproof_recovery.mjs",
    "vendor/noble-secp256k1.mjs","vendor/bip39-english.mjs",
    // Cached only as first-party static code; requests still need live
    // WalletConnect relay approval and per-origin wallet consent.
    "miniapp-host-bridge.mjs","genycaster-walletconnect.mjs",
]);
const scopePath=new URL("./",self.location.href).pathname;
const allowed=(url)=>url.origin===self.location.origin &&
    url.pathname.startsWith(scopePath) &&
    (WASM_HASH.test(url.pathname.slice(scopePath.length)) ||
     PUBLIC_FILES.has(url.pathname.slice(scopePath.length)));
// The account graph is immutable; only legacy flat auth module names
// need network-only delivery. Mini App bundles retain their own cache policy.
const flatAuthModule=(relative)=>relative.endsWith(".mjs") &&
    relative!=="miniapp-host-bridge.mjs" && relative!=="genycaster-walletconnect.mjs";
const withoutQuery=(url)=>new URL(url.origin+url.pathname);
function cacheResponse(response){
    return response.ok && response.type!=="opaque" &&
        (!response.headers.get("cache-control")?.includes("no-store"));
}
self.addEventListener("install",event=>{
    if(PUSH_ONLY){self.skipWaiting();return;}
    event.waitUntil((async()=>{
        // Caching is an optional optimization, never a startup prerequisite.
        // A blocked request, offline browser, corrupt manifest or denied
        // CacheStorage must not reject the install event.
        try {
            const requestUrl=new URL("./genycaster-assets.json",self.location.href);
            const manifest=await fetch(requestUrl,{cache:"no-store"});
            if(!manifest.ok)throw new Error("Public asset manifest unavailable");
            const assets=await manifest.json();
            // Validate shape and individual entries; never infer public
            // caching eligibility merely from an arbitrary JSON manifest.
            if(!Array.isArray(assets.files) || assets.files.length>128)
                throw new Error("Invalid public asset manifest");
            const urls=[];
            const seen=new Set();
            for(const file of assets.files) {
                if(typeof file!=="string" || file.length>160 ||
                    file.startsWith("/") || file.includes("..") ||
                    file.includes("?") || file.includes("#"))continue;
                const url=new URL(file,requestUrl);
                if(!allowed(url) || WASM_HASH.test(file) || flatAuthModule(file) || seen.has(url.href))continue;
                seen.add(url.href);
                urls.push(url);
            }
            const cache=await caches.open(CACHE);
            // A cold Qt launch simultaneously downloads a ~49 MiB WASM
            // engine. Do not compete with it using 50+ parallel background
            // image/module requests; use a small bounded install queue.
            let next=0;
            const precache=async()=>{
                while(next<urls.length) {
                    const url=urls[next++];
                    try{
                        const response=await fetch(url,{cache:"no-cache"});
                        if(cacheResponse(response))await cache.put(url,response);
                    }catch{ /* optional offline cache miss */ }
                }
            };
            await Promise.all(Array.from(
                {length:Math.min(2,urls.length)},()=>precache()));
        } catch(error) {
            console.warn("[GenyCaster] Offline pre-cache skipped",error);
        }
    })());
    self.skipWaiting();
});
self.addEventListener("activate",event=>{
    event.waitUntil((async()=>{
        if(!PUSH_ONLY)await Promise.all((await caches.keys()).filter(key=>
            key.startsWith("genycaster-static-") && key!==CACHE)
            .map(key=>caches.delete(key)));
        await self.clients.claim();
    })());
});
if(!PUSH_ONLY)self.addEventListener("fetch",event=>{
    const request=event.request;
    if(request.method!=="GET" || request.credentials==="include")return;
    const url=new URL(request.url);
    // Never intercept large WebAssembly binaries. Safari/WebKit can abort the
    // streaming Response when the worker tees an ~80 MiB download into
    // CacheStorage, yielding FetchEvent.respondWith / TypeError: Load failed.
    // Let the native network/HTTP disk cache serve these immutable URLs.
    const relative=url.pathname.startsWith(scopePath)
        ? url.pathname.slice(scopePath.length) : "";
    if(relative==="genycaster.wasm" || WASM_HASH.test(relative))return;
    if(!allowed(url))return;
    // Security-sensitive modules must never fall back to another release.
    if(flatAuthModule(relative)){event.respondWith(fetch(request,{cache:"no-store"}));return;}
    const key=withoutQuery(url);
    let cacheWrite=Promise.resolve();
    const delivery=(async()=>{
        let cache;
        let saved;
        try {
            cache=await caches.open(CACHE);
            saved=await cache.match(key.href);
        } catch(error) {
            // Caching is optional: blocked storage must not prevent startup.
            cache=null;
            console.warn("[Genycaster] Static cache unavailable",error);
        }
        // WebAssembly is never handled here; all other public assets can
        // still fall back to an offline cache when available.
        try{
            // Mutable JS modules (including the signing vault) must be
            // revalidated against the current deployment after an app update;
            // stale browser HTTP cache must not retain old authorization code.
            const response=await fetch(request,{cache:"no-cache"});
            if(cache && cacheResponse(response)) {
                // Do not hold streaming compilation behind the full download
                // and disk write. waitUntil keeps the background write alive.
                cacheWrite=Promise.resolve().then(()=>cache.put(key.href,response.clone()))
                    .catch(error=>console.warn("[Genycaster] Static cache write failed",error));
            }
            return response;
        }catch(error){
            // Offline fallback for previously cached public application files.
            if(saved)return saved;
            throw error;
        }
    })();
    event.respondWith(delivery);
    event.waitUntil(delivery.then(()=>cacheWrite).catch(()=>{}));
});

// Delivery is opt-in and server-authorized. A push is only a generic wake,
// never trusted content or navigation authority. Do not cache private checks.
function notificationWake(value) {
    return value && typeof value==="object" && !Array.isArray(value)
        && ((value.version===1 && Object.keys(value).sort().join(",")==="kind,subscriptionId,version")
            || (value.version===2 && Object.keys(value).sort().join(",")==="eventId,kind,subscriptionId,version"
                && typeof value.eventId==="string" && /^[A-Za-z0-9:_-]{1,192}$/.test(value.eventId)))
        && value.kind==="inbox-wake"
        && typeof value.subscriptionId==="string"
        && /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(value.subscriptionId);
}
// Local opt-in is a separate gate from the live server session. Both
// must agree, including when every application window is closed.
async function localPushBinding(key="active") {
    if(!self.indexedDB)return null;
    const db=await new Promise((resolve,reject)=>{
        const request=self.indexedDB.open("genycaster-push-v1",1);
        request.onupgradeneeded=()=>request.result.createObjectStore("binding");
        request.onsuccess=()=>resolve(request.result);
        request.onerror=()=>reject(Error("push_storage_unavailable"));
        request.onblocked=()=>reject(Error("push_storage_unavailable"));
    });
    try{return await new Promise((resolve,reject)=>{
        const tx=db.transaction("binding","readonly"),request=tx.objectStore("binding").get(key);
        tx.oncomplete=()=>resolve(request.result||null);
        tx.onerror=()=>reject(Error("push_storage_unavailable"));
        tx.onabort=()=>reject(Error("push_storage_unavailable"));
    });}finally{db.close();}
}
async function notificationLanguage() {
    let tag="en";
    try{
        const saved=await localPushBinding("language");
        if(typeof saved==="string")tag=saved==="system"?(self.navigator?.language||"en").split("-")[0].toLowerCase():saved;
    }catch{}
    return NOTIFICATION_CATALOG?.[tag]||NOTIFICATION_CATALOG?.en||null;
}
async function notificationStillActive(value,includeBadge=false) {
    if(!notificationWake(value)||value.eventId?.startsWith("prove:"))return false;
    try {
        if((await localPushBinding())?.id!==value.subscriptionId)return false;
        const url=new URL("/api/v1/cloud/push/active",self.location.origin);
        url.searchParams.set("id",value.subscriptionId);
        if(includeBadge&&value.version===2){
            url.searchParams.set("badge","1");
            url.searchParams.set("event",value.eventId);
        }
        const response=await fetch(url,{credentials:"same-origin",cache:"no-store",
            redirect:"error",signal:AbortSignal.timeout(6000)});
        if(!response.ok)return false;
        const result=await response.json();
        return result.active===true?result:false;
    }catch{return false;}
}
// A read watermark always wins over an older count. Store only bounded
// numeric metadata scoped to the local subscription, never cast content.
async function applyNotificationBadge(wake,badge) {
    if(!Number.isInteger(badge?.count)||badge.count<0||badge.count>100||
        !Number.isSafeInteger(badge.seenAt)||badge.seenAt<0||
        !Number.isSafeInteger(badge.observedAt)||badge.observedAt<=0||
        badge.observedAt>Date.now()+300000||!self.indexedDB)return;
    try{
        const db=await new Promise((resolve,reject)=>{
            const request=self.indexedDB.open("genycaster-push-v1",1);
            request.onupgradeneeded=()=>request.result.createObjectStore("binding");
            request.onsuccess=()=>resolve(request.result);
            request.onerror=()=>reject(Error("push_storage_unavailable"));
            request.onblocked=()=>reject(Error("push_storage_unavailable"));
        });
        let accepted=false;
        try{
            await new Promise((resolve,reject)=>{
                const tx=db.transaction("binding","readwrite"),store=tx.objectStore("binding");
                const local=store.get("active"),prior=store.get("badge");
                prior.onsuccess=()=>{
                    if(local.result?.id!==wake.subscriptionId)return;
                    const last=prior.result;
                    if(last?.id===wake.subscriptionId&&(last.seenAt>badge.seenAt||
                        last.seenAt===badge.seenAt&&last.observedAt>=badge.observedAt))return;
                    store.put({id:wake.subscriptionId,seenAt:badge.seenAt,observedAt:badge.observedAt},"badge");
                    accepted=true;
                };
                tx.oncomplete=resolve;tx.onerror=reject;tx.onabort=reject;
            });
        }finally{db.close();}
        if(!accepted||(await localPushBinding())?.id!==wake.subscriptionId)return;
        if(badge.count>0)await self.navigator?.setAppBadge?.(badge.count);
        else await self.navigator?.clearAppBadge?.();
    }catch{}
}
async function privateNotificationPreview(wake,strings) {
    if(wake.version!==2)return null;
    try{
        const before=await localPushBinding();
        if(before?.id!==wake.subscriptionId||!/^[A-Za-z0-9_-]{43}$/.test(before.previewCapability||""))return null;
        const response=await fetch(new URL("/api/v1/cloud/push/preview/read",self.location.origin),{
            method:"POST",credentials:"omit",cache:"no-store",redirect:"error",
            signal:AbortSignal.timeout(4000),
            headers:{"Content-Type":"application/json","Authorization":"GenycasterPreview "+before.previewCapability},
            body:JSON.stringify({subscriptionId:wake.subscriptionId,eventId:wake.eventId})});
        if(!response.ok)return null;
        const raw=await response.text();if(raw.length>40960)return null;
        const value=JSON.parse(raw),after=await localPushBinding();
        if(after?.id!==before.id||after?.subject!==before.subject||after?.previewCapability!==before.previewCapability)return null;
        if(!["reply","mention","reaction","recast","follow","quote","buzz"].includes(value?.category))return null;
        const actor=typeof value.actor==="string"&&value.actor.length<=160?value.actor:"",
            text=typeof value.text==="string"&&value.text.length<=480?value.text:"";
        const avatar=value.avatar;
        const icon=avatar&&["image/png","image/jpeg"].includes(avatar.mime)&&typeof avatar.data==="string"&&
            avatar.data.length<=32768&&/^[A-Za-z0-9+/]+={0,2}$/.test(avatar.data)
            ?"data:"+avatar.mime+";base64,"+avatar.data:null;
        const template=strings["actor_"+value.category];
        const named=actor&&typeof template==="string"&&template.includes("%1");
        return {title:named?template.replace("%1",()=>actor):strings[value.category],
            body:named?text:([actor,text].filter(Boolean).join(" — ")||strings.activity),icon,
            capability:before.previewCapability};
    }catch{return null;}
}
// The production origin serves the same application at the scope root
// and the explicit entry point. Never deliver proof to other site pages.
function notificationAppClient(client) {
    try{
        const url=new URL(client.url),scope=new URL(self.registration.scope);
        const app=new URL("genycaster.html",scope);
        return url.origin===scope.origin&&(url.pathname===scope.pathname||url.pathname===app.pathname);
    }catch{return false;}
}
self.addEventListener("push",event=>{
    event.waitUntil((async()=>{
        let wake;
        try {
            const raw=event.data?.text();
            if(typeof raw!=="string" || raw.length>320)return;
            wake=JSON.parse(raw);
        }catch{return;}
        const strings=await notificationLanguage();
        if(!strings)return; // Unpackaged source is not a release worker.
        if(notificationWake(wake)&&wake.version===2&&wake.eventId.startsWith("prove:")){
            const secret=wake.eventId.slice(6);
            if(!/^[A-Za-z0-9_-]{43}$/.test(secret))return;
            const windows=await self.clients.matchAll({type:"window",includeUncontrolled:true});
            for(const client of windows){
                if(notificationAppClient(client))
                    client.postMessage({type:"genycaster-push-proof",id:wake.subscriptionId,secret});
            }
            // Web Push requires a user-visible notification. Never place
            // the challenge secret in notification data or activation URLs.
            await self.registration.showNotification("Genycaster",{
                body:strings.verification,tag:"genycaster-push-verification",renotify:false
            });
            return;
        }
        const status=await notificationStillActive(wake,true);
        if(!status)return;
        let preview=await privateNotificationPreview(wake,strings);
        if(preview){
            try{if((await localPushBinding())?.previewCapability!==preview.capability)preview=null;}
            catch{preview=null;}
        }
        if(!await notificationStillActive(wake))return;
        const tag=wake.version===2?"genycaster-inbox:"+wake.eventId:"genycaster-inbox";
        const existing=await self.registration.getNotifications?.()||[];
        const inbox=existing.filter(n=>n.tag?.startsWith("genycaster-inbox")).sort((a,b)=>a.timestamp-b.timestamp);
        if(inbox.some(n=>n.tag===tag)){await applyNotificationBadge(wake,status.badge);return;}
        while(inbox.length>=8)inbox.shift().close();
        if(preview){
            try{if((await localPushBinding())?.previewCapability!==preview.capability)preview=null;}
            catch{preview=null;}
        }
        await self.registration.showNotification(preview?.title||strings.title,{
            body:preview?preview.body:strings.activity,...(preview?.icon?{icon:preview.icon}:{}),tag,data:wake,renotify:false
        });
        await applyNotificationBadge(wake,status.badge);
        if(preview){
            try{
                if((await localPushBinding())?.previewCapability!==preview.capability)
                    for(const alert of await self.registration.getNotifications?.({tag})||[])alert.close();
            }catch{}
        }
    })());
});
self.addEventListener("notificationclick",event=>{
    event.notification.close();
    event.waitUntil((async()=>{
        if(!await notificationStillActive(event.notification.data))return;
        // Only the canonical application page; never a payload-supplied URL.
        const app=new URL("genycaster.html",self.registration.scope);
        const windows=await self.clients.matchAll({type:"window",includeUncontrolled:true});
        const existing=windows.find(notificationAppClient);
        const wake=event.notification.data;
        if(existing) {
            existing.postMessage({type:"genycaster-notification-activation",wake});
            await existing.focus();
        }else {
            app.searchParams.set("push-id",wake.subscriptionId);
            if(wake.version===2)app.searchParams.set("push-event",wake.eventId);
            await self.clients.openWindow(app.href);
        }
    })());
});
