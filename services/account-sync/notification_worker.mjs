// Explicitly configured server-side notification composition.
import {setTimeout as delay} from 'node:timers/promises';
import {createFcmAdapter,createApnsAdapter,createWebPushAdapter,createWnsAdapter} from './notification_transports.mjs';
import {dispatchOne,sessionCapability} from './notification_delivery.mjs';

export function createNotificationRuntime(accountStore,{encryptionKey,transports}={}) {
    if(!Buffer.isBuffer(encryptionKey)||encryptionKey.length!==32||
        !transports||typeof transports!=='object'||Array.isArray(transports))
        throw Error('invalid_notification_configuration');
    const factories={fcm:createFcmAdapter,apns:createApnsAdapter,webpush:createWebPushAdapter,wns:createWnsAdapter,'linux-session':options=>{
        if(!options||Object.keys(options).length)throw Error('invalid_session_transport_config');
        return {validate:sessionCapability};
    }};
    const adapters=Object.create(null),senders=Object.create(null);
    for(const [name,options] of Object.entries(transports)) {
        if(!Object.hasOwn(factories,name))throw Error('unsupported_notification_transport');
        adapters[name]=factories[name](options);if(adapters[name].send)senders[name]=adapters[name].send;
    }
    if(!Object.keys(adapters).length)throw Error('notification_transports_required');
    const store=accountStore?.createNotificationDelivery?.(encryptionKey);
    if(!store)throw Error('notification_schema_not_ready');
    return Object.freeze({store,senders:Object.freeze(senders),
        validateEndpoint:(transport,endpoint)=>Object.hasOwn(adapters,transport)&&adapters[transport].validate(endpoint),
        transports:Object.freeze(Object.keys(adapters)),webPushPublicKey:adapters.webpush?.publicKey||null});
}

export async function drainNotificationQueue(runtime,{limit=16,signal}={}) {
    if(!Number.isInteger(limit)||limit<1||limit>64)throw Error('invalid_notification_batch_limit');
    let processed=0;
    while(processed<limit&&!signal?.aborted) {
        if(!await dispatchOne(runtime.store,runtime.senders))break;
        processed++;
    }
    return processed;
}

// A single sequential drain loop. Only sanitized counters leave the worker.
export async function runNotificationWorker(runtime,{signal,onMetric=()=>{},idleMs=2000,now=Date.now}={}) {
    if(!signal||typeof signal.aborted!=='boolean'||!Number.isInteger(idleMs)||idleMs<1000||idleMs>60000)
        throw Error('invalid_notification_worker_configuration');
    let nextPrune=0;
    while(!signal.aborted) {
        try {
            if(now()>=nextPrune){await runtime.store.prune();nextPrune=now()+60000;}
            const processed=await drainNotificationQueue(runtime,{signal});
            onMetric({processed});
            if(processed===16)continue;
        }catch{onMetric({error:'notification_worker_cycle_failed'});}
        try{await delay(idleMs,undefined,{signal});}catch(e){if(!signal.aborted)throw e;}
    }
}
