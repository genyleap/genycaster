// Process-local admission guard. No raw capability or endpoint is retained.
import {createHash} from 'node:crypto';
import {performance} from 'node:perf_hooks';

export function createNotificationAdmission({now=()=>performance.now(),maxKeys=8192,
    burst=240,perSecond=120,keyBurst=8,keyPerSecond=2,maxInFlight=32}={}) {
    const keys=new Map();
    const global={tokens:burst,at:now()};
    let active=0,nextSweep=0;
    const retentionMs=Math.max(60000,Math.ceil(keyBurst/keyPerSecond*1000));
    const refill=(bucket,capacity,rate,t)=>{
        bucket.tokens=Math.min(capacity,bucket.tokens+Math.max(0,t-bucket.at)*rate/1000);
        bucket.at=t;
    };
    return {
        acquire(value) {
            const t=now();
            if(active>=maxInFlight)return null;
            refill(global,burst,perSecond,t);
            if(global.tokens<1)return null;
            // Bound the table under random-token traffic; never evict an
            // active limit merely because an attacker submitted a new key.
            if(t>=nextSweep){
                for(const [key,bucket] of keys)if(t-bucket.at>=retentionMs)keys.delete(key);
                nextSweep=t+1000;
            }
            const key=createHash('sha256').update(value).digest('hex');
            let bucket=keys.get(key);
            if(!bucket){
                if(keys.size>=maxKeys)return null;
                bucket={tokens:keyBurst,at:t};keys.set(key,bucket);
            }
            refill(bucket,keyBurst,keyPerSecond,t);
            if(bucket.tokens<1)return null;
            global.tokens--;bucket.tokens--;active++;
            let released=false;
            return ()=>{if(!released){released=true;active--;}};
        }
    };
}
