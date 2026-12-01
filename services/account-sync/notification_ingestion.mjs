// Server-only polling for explicitly selected indexed notification sources.
// A network name is never inferred from a numeric FID or a caller-supplied URL.
import {createHash} from 'node:crypto';
import {setTimeout as delay} from 'node:timers/promises';
import {trustedOrigin} from '../deployment_config.mjs';
import {normalizeEvent,normalizePreview,previewAvatar,previewText} from './notification_delivery.mjs';

const typeMap=new Map([
    ...['cast-mention','mention','mentions'].map(k=>[k,'mention']),
    ...['cast-reply','reply','replies'].map(k=>[k,'reply']),
    ...['recast','recasts','cast-recast'].map(k=>[k,'recast']),
    ...['quote','quotes','cast-quote','cast-quoted','quote-cast'].map(k=>[k,'quote']),
    ...['reaction','like','likes'].map(k=>[k,'reaction']),
    ...['follow','follows'].map(k=>[k,'follow'])
]);
const fid=v=>{
    if(typeof v==='number'&&!Number.isSafeInteger(v))return null;
    if(typeof v!=='string'&&typeof v!=='number')return null;
    const s=String(v);return /^[1-9][0-9]{0,19}$/.test(s)&&BigInt(s)<=18446744073709551615n?s:null;
};
const hash=v=>typeof v==='string'&&/^(?:0x)?[a-fA-F0-9]{40}$/.test(v)?'0x'+v.replace(/^0x/,'').toLowerCase():null;
const timestamp=v=>{
    if(typeof v==='number')return Number.isSafeInteger(v)&&v>=0?v*1000:NaN;
    if(typeof v==='string'&&/^[0-9]{1,12}$/.test(v))return Number(v)*1000;
    return typeof v==='string'&&/^\d{4}-\d{2}-\d{2}T/.test(v)?Date.parse(v):NaN;
};
const actor=v=>fid(v?.user?.fid??v?.fid);
const profile=v=>v?.user??v;
const eventId=parts=>'social:'+createHash('sha256').update(JSON.stringify(parts)).digest('hex');

export function normalizeIndexedNotifications(raw,viewer,now=Date.now()) {
    if(!fid(viewer)||!raw||!Array.isArray(raw.notifications)||raw.notifications.length>100)
        throw Error('invalid_notification_source_response');
    const events=new Map();let oldest=Infinity;
    for(const row of raw.notifications) {
        const at=timestamp(row?.most_recent_timestamp??row?.timestamp);
        if(!Number.isSafeInteger(at)||at<0||at>now+300000)continue;
        oldest=Math.min(oldest,at);
        const kind=typeMap.get(row.type);if(!kind)continue;
        const cast=hash(row.cast?.hash),author=fid(row.cast?.author?.fid);
        const actors=new Set([actor(row.user),...['reactions','follows'].flatMap(k=>
            Array.isArray(row[k])?row[k].slice(0,100).map(actor):[])].filter(Boolean));
        if(['reply','mention','quote'].includes(kind)&&author) {
            if(author===String(viewer)||(actors.size&&!actors.has(author)))continue;
            actors.add(author);
        }
        actors.delete(String(viewer));
        if(!actors.size)continue;
        if(kind!=='follow'&&!cast)continue;
        // A provider can send grouped likes/follows. Deliver at most one
        // wake per canonical row; identity is independent of actor order.
        const sorted=[...actors].sort();
        // Replies/mentions/quotes are immutable cast identities, while
        // mutable aggregation needs its observation timestamp and actors.
        const immutable=['reply','mention','quote'].includes(kind);
        const id=eventId(immutable?[kind,cast]:[kind,cast,at,sorted]);
        const targetKind=kind==='follow'?(sorted.length===1?'profile':'inbox'):'cast';
        const targetId=targetKind==='cast'?cast:targetKind==='profile'?sorted[0]:'';
        const event=normalizeEvent({eventId:id,kind,occurredAt:at,targetKind,targetId},now);
        // Never attribute a grouped activity to an arbitrary first actor.
        const profiles=[profile(row.user),profile(row.cast?.author),
            ...['reactions','follows'].flatMap(k=>Array.isArray(row[k])?row[k].slice(0,100).map(profile):[])]
            .filter(p=>sorted.length===1&&fid(p?.fid)===sorted[0]);
        // Resolve each field independently from the same verified actor:
        // the compact envelope may have a name but the cast author has a PFP.
        const name=profiles.map(p=>[p.display_name,p.displayName,p.username]
            .map(v=>previewText(v,80)).find(Boolean)).find(Boolean)||'';
        const avatar=profiles.flatMap(p=>[p.pfp_url,p.pfpUrl])
            .map(previewAvatar).find(Boolean)||'';
        // Match the C++ codec's compact reply shape. Only use envelope
        // identity when author is absent, never override a contradictory
        // or malformed explicit author, or attribute a grouped activity.
        const ownsCast=immutable&&sorted.length===1&&
            (author===sorted[0]||(!Object.hasOwn(row.cast??{},'author')&&actor(row.user)===sorted[0]));
        const text=ownsCast?(row.cast?.text??row.text??''):'';
        const preview=normalizePreview({actor:name,text,avatar});
        events.set(id,preview?{...event,preview}:event);
    }
    const cursor=raw.next?.cursor??null;
    if(cursor!==null&&(typeof cursor!=='string'||!cursor.length||cursor.length>4096))throw Error('invalid_notification_source_cursor');
    return {events:[...events.values()],oldest,cursor};
}
async function boundedJson(response) {
    if(!response.ok||!response.body)throw Error('notification_source_unavailable');
    const reader=response.body.getReader();const chunks=[];let size=0;
    try {
        for(;;){const {done,value}=await reader.read();if(done)break;
            size+=value.byteLength;if(size>2*1024*1024){await reader.cancel();throw Error('notification_source_size');}
            chunks.push(Buffer.from(value));}
        return JSON.parse(Buffer.concat(chunks).toString('utf8'));
    }finally{reader.releaseLock();}
}
export function createIndexedNotificationSource({network,issuer,origin,provider=null,primary=true,apiKey='',fetchImpl=fetch,now=Date.now}) {
    if(!['farcaster','hypersnap'].includes(network)||
        (network==='hypersnap'?issuer!=='hypersnap:native-registry':issuer!==trustedOrigin(issuer,'notification_issuer')))
        throw Error('notification_source_principal');
    if(provider!==null&&!['farcaster','hypersnap'].includes(provider))throw Error('invalid_notification_provider');
    const base=trustedOrigin(origin,'notification_source_origin');
    if(typeof apiKey!=='string'||apiKey.length>4096||/[\x00-\x20\x7f]/.test(apiKey))throw Error('notification_source_key');
    return {name:network+'-indexed-v2'+(primary?'':'-'+provider),network,issuer,provider,
        async read(owner,{signal}={}) {
            const viewer=owner.subject?.split(':')[1];
            if(owner.issuer!==issuer||owner.subject!==network+':'+viewer||!fid(viewer))throw Error('notification_source_principal');
            const time=now(),cutoff=time-300000,seen=new Set(),events=new Map();
            let cursor=null,covered=false,badgeTimes=[];
            for(let page=0;page<5;page++){
                const url=new URL('/v2/farcaster/notifications',base);
                url.searchParams.set('fid',viewer);url.searchParams.set('limit','100');
                if(cursor)url.searchParams.set('cursor',cursor);
                const timeout=AbortSignal.timeout(8000);
                const r=await fetchImpl(url,{redirect:'error',signal:signal?AbortSignal.any([signal,timeout]):timeout,
                    headers:{accept:'application/json',...(apiKey?{'x-api-key':apiKey}:{})}});
                const normalized=normalizeIndexedNotifications(await boundedJson(r),viewer,time);
                if(page===0)badgeTimes=normalized.events.map(e=>e.occurredAt);
                for(const e of normalized.events)if(e.occurredAt>cutoff)events.set(e.eventId,e);
                if(!normalized.cursor||normalized.oldest<=cutoff){covered=true;break;}
                if(seen.has(normalized.cursor))throw Error('notification_source_cursor_loop');
                seen.add(normalized.cursor);cursor=normalized.cursor;
            }
            // Never acknowledge an incomplete fresh window as fully reconciled.
            // A saturated source still yields bounded best-effort wakes; next
            // cycle rescans the window, with ledger deduplication.
            return {events:[...events.values()].sort((a,b)=>b.occurredAt-a.occurredAt),covered,badgeTimes};
        }};
}

// Fair, bounded keyset rotation over only principals with active opt-in.
export async function runNotificationIngestion(store,sources,{signal,onMetric=()=>{},idleMs=30000,now=Date.now}={}) {
    if(!signal||!Number.isInteger(idleMs)||idleMs<1000||idleMs>300000)throw Error('notification_ingestion_configuration');
    const after=new Map();
    while(!signal.aborted) {
        for(const source of sources) {
            if(signal.aborted)break;
            try {
                const owners=await store.sourceOwners(source.issuer,source.network,source.name,after.get(source.name)||'',16,source.provider??null);
                // Bound source concurrency and process all fetched rows, not
                // only the newest 100. Advance the cursor only on the last
                // committed batch of a completely covered freshness window.
                for(let offset=0;offset<owners.length&&!signal.aborted;offset+=4) {
                    const batch=owners.slice(offset,offset+4);
                    await Promise.all(batch.map(async owner=>{
                        try {
                            const result=await source.read(owner,{signal});
                            if(signal.aborted)return;
                            const events=result.events.filter(e=>e.occurredAt>now()-300000 && e.occurredAt>=Number(owner.first_subscribed_ms));
                            let committed=0,complete=true;
                            // The cursor is local CAS state, not a provider continuation. Preserve
                            // the same first-page badge window as the client (up to 100).
                            const next=result.covered?(Array.isArray(result.badgeTimes)
                                ?JSON.stringify({v:1,at:now(),times:result.badgeTimes.slice(0,100)})
                                :String(now())):owner.cursor;
                            for(let i=0;i<Math.max(1,events.length)&&!signal.aborted;i+=100) {
                                const rows=events.slice(i,i+100);
                                const cursor=i+100>=events.length?next:owner.cursor;
                                if(!rows.length&&cursor==='')break;
                                if(!await store.ingest(owner,source.name,owner.cursor,cursor,rows,source.provider??null)){complete=false;break;}
                                committed+=rows.length;
                            }
                            onMetric({source:source.name,events:committed,covered:result.covered&&complete&&committed===events.length});
                        }catch{onMetric({source:source.name,error:'notification_source_read_failed'});}
                    }));
                    after.set(source.name,batch.at(-1).subject);
                }
                if(owners.length<16)after.delete(source.name);
            }catch{onMetric({source:source.name,error:'notification_source_cycle_failed'});}
        }
        try{await delay(idleMs,undefined,{signal});}catch(e){if(!signal.aborted)throw e;}
    }
}
