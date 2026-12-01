// Trusted notification boundary; no social signer credentials or public event injection.
import {createCipheriv,createDecipheriv,createHash,createHmac,timingSafeEqual,randomBytes,randomUUID} from 'node:crypto';

import {serverDeployment} from '../deployment_config.mjs';

export const kinds=Object.freeze(['reply','mention','reaction','recast','follow','quote','buzz']);
const transports=new Set(['fcm','apns','wns','webpush','linux-session']);
const validFid=v=>typeof v==='string' && /^[1-9][0-9]{0,19}$/.test(v) && BigInt(v)<=18446744073709551615n;
const validOwner=o=>typeof o?.issuer==='string' && o.issuer.length>0
    && /^(farcaster|hypersnap):[1-9][0-9]{0,19}$/.test(o?.subject||'') && validFid(o.subject.split(':')[1]);
const exact=(v,k)=>v && typeof v==='object' && !Array.isArray(v) && Object.keys(v).sort().join(',')===k;

export function normalizeSubscription(input) {
    if(!exact(input,'endpoint,kinds,transport') || !transports.has(input.transport)
        || !Array.isArray(input.kinds) || !input.kinds.length || input.kinds.length>kinds.length
        || new Set(input.kinds).size!==input.kinds.length || input.kinds.some(k=>!kinds.includes(k))
        || typeof input.endpoint!=='string' || !input.endpoint.length || Buffer.byteLength(input.endpoint)>4096
        || /[\x00-\x1f\x7f]/.test(input.endpoint)) throw new Error('invalid_subscription');
    return {transport:input.transport,endpoint:input.endpoint,kinds:[...input.kinds].sort()};
}
// Plain text only, with no URLs as navigation or media authority. Bound
// code points and UTF-8 bytes before storing any optional preview.
export function previewText(value,limit) {
    if(typeof value!=='string')return '';
    const clean=value.replace(/[\u0000-\u001f\u007f-\u009f\u202a-\u202e\u2066-\u2069]/gu,' ').replace(/\s+/gu,' ').trim();
    return Array.from(clean).slice(0,limit).join('');
}
// Only public profile-raster origins accepted by the existing media
// gateway. No query credentials, arbitrary hosts or client-visible URL.
export function previewAvatar(value) {
    if(typeof value!=='string'||value.length>768)return '';
    try{
        const url=new URL(value);
        const hosts=['imagedelivery.net','cdn.warpcast.com','wrpcd.net','cdn.farcaster.xyz',
            new URL(serverDeployment().mediaPublicOrigin).hostname,'res.cloudinary.com','i.imgur.com','pbs.twimg.com'];
        if(url.protocol!=='https:'||url.port||url.username||url.password||url.search||url.hash||
            !hosts.some(host=>url.hostname===host||host==='wrpcd.net'&&url.hostname.endsWith('.'+host)))return '';
        return url.href;
    }catch{return '';}
}
export function normalizePreview(value) {
    if(!exact(value,'actor,text')&&!exact(value,'actor,avatar,text'))return null;
    const actor=previewText(value.actor,80),text=previewText(value.text,240);
    const avatar=actor?previewAvatar(value.avatar):'';
    return actor||text?{actor,text,...(avatar?{avatar}:{})}:null;
}
export function normalizeEvent(event,now=Date.now()) {
    if(!exact(event,'eventId,kind,occurredAt,targetId,targetKind') || !kinds.includes(event.kind)
        || typeof event.eventId!=='string' || event.eventId.startsWith('prove:') || !/^[A-Za-z0-9:_-]{1,192}$/.test(event.eventId)
        || !Number.isSafeInteger(event.occurredAt) || event.occurredAt<0 || event.occurredAt>now+300_000
        || typeof event.targetId!=='string' || !['cast','profile','inbox'].includes(event.targetKind)
        || (event.targetKind==='cast' && !/^0x[0-9a-f]{40}$/.test(event.targetId))
        || (event.targetKind==='profile' && !validFid(event.targetId))
        || (event.targetKind==='inbox' && event.targetId!=='')) throw new Error('invalid_notification_event');
    return {...event};
}
// A generic wake is safe on the lock screen. The authenticated inbox is authoritative.
export function wakeEnvelope(subscriptionId,eventId) {
    if(typeof subscriptionId!=='string' || !/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(subscriptionId))
        throw new Error('invalid_subscription_id');
    if(eventId===undefined)return {version:1,kind:'inbox-wake',subscriptionId};
    if(typeof eventId!=='string'||!/^[A-Za-z0-9:_-]{1,192}$/.test(eventId))
        throw Error('invalid_notification_event_id');
    return {version:2,kind:'inbox-wake',subscriptionId,eventId};
}
// Only a bounded numeric summary crosses the desktop capability boundary.
export function notificationBadge(row) {
    if(!row||typeof row.cursor!=='string'||row.cursor.length>4096)return null;
    let value;try{value=JSON.parse(row.cursor);}catch{return null;}
    const seenAt=Number(row.seen);
    if(value?.v!==1||!Number.isSafeInteger(value.at)||value.at<=0||
        !Number.isSafeInteger(seenAt)||seenAt<0||!Array.isArray(value.times)||value.times.length>100||
        value.times.some(t=>!Number.isSafeInteger(t)||t<0||t>value.at+300000))return null;
    return {count:value.times.filter(t=>t>seenAt).length,observedAt:value.at,seenAt};
}
export function retryDelay(attempt) {
    if(!Number.isInteger(attempt)||attempt<1||attempt>8)throw new Error('invalid_attempt');
    return Math.min(3600,30*2**(attempt-1));
}
export function createEndpointCipher(key) {
    if(!Buffer.isBuffer(key)||key.length!==32)throw new Error('notification_key_required');
    return {
        // Domain-separated device capability, stable across session
        // rotation but invalidated by deletion/replacement of the subscription.
        presentationCapability(row) {
            return createHmac('sha256',key).update(JSON.stringify(
                ['notification-presentation-v1',row.issuer,row.subject,row.id,row.transport])).digest('base64url');
        },
        encrypt(value,binding) {
            const iv=randomBytes(12), c=createCipheriv('aes-256-gcm',key,iv);
            c.setAAD(Buffer.from(binding));
            return Buffer.concat([iv,c.update(value,'utf8'),c.final(),c.getAuthTag()]).toString('base64url');
        },
        decrypt(value,binding) {
            const raw=Buffer.from(value,'base64url'), c=createDecipheriv('aes-256-gcm',key,raw.subarray(0,12));
            c.setAAD(Buffer.from(binding)); c.setAuthTag(raw.subarray(-16));
            return Buffer.concat([c.update(raw.subarray(12,-16)),c.final()]).toString('utf8');
        }
    };
}
const binding=r=>JSON.stringify([r.issuer,r.subject,r.id,r.transport]);
// A Web Push destination is unique by its URL, independent of key order
// or submitted encryption keys. The strict adapter validates the JSON first.
const digest=(transport,endpoint)=>createHash('sha256').update(JSON.stringify([
    transport,transport==='webpush'?JSON.parse(endpoint).endpoint:endpoint])).digest('hex');

const sha=value=>createHash('sha256').update(value).digest('hex');
const requestDigest=sub=>sha(JSON.stringify([sub.transport,sub.endpoint,sub.kinds]));
const proofFormat=value=>typeof value==='string'&&/^[A-Za-z0-9_-]{43}$/.test(value);
// A local session endpoint is a randomly generated read-only capability,
// not a network destination. There is no external token to prove.
export const sessionCapability=value=>proofFormat(value)&&Buffer.from(value,'base64url').length===32
    &&Buffer.from(value,'base64url').toString('base64url')===value;

export function createDeliveryStore(pool,cipher,{buzzReady=false,proofReady=false,sourceReady=false,previewReady=false}={}) {
    async function badgeFor(row) {
        const snapshot=await pool.query(`SELECT c.cursor,
            COALESCE((SELECT floor(extract(epoch FROM x.read_at)*1000)::bigint::text FROM notifications x
              WHERE x.issuer=$1 AND x.subject=$2 AND x.id='00000000-0000-4000-8000-000000000001'::uuid
              AND x.source='genycaster' AND x.kind='seen_watermark' AND x.deleted_at IS NULL),'0') AS seen
            FROM notification_source_cursors c WHERE c.issuer=$1 AND c.subject=$2 AND c.source=$3`,
            [row.issuer,row.subject,row.subject.split(':')[0]+'-indexed-v2']);
        return notificationBadge(snapshot.rows[0]);
    }

    return {
        sourceReady,previewReady,
        async beginProof(owner,sessionHash,input,validateEndpoint) {
            const sub=normalizeSubscription(input);
            if(!proofReady||!validOwner(owner)||!['fcm','webpush','apns','wns'].includes(sub.transport)
                ||validateEndpoint(sub.transport,sub.endpoint)!==true)
                throw Error('transport_unavailable');
            const id=randomUUID(),secret=randomBytes(32).toString('base64url');
            const endpointDigest=digest(sub.transport,sub.endpoint);
            const client=await pool.connect();
            try {
                await client.query('BEGIN');
                const params=[sessionHash,owner.issuer,owner.subject];
                const sql="SELECT device_key FROM account_sessions WHERE token_hash=$1 AND issuer=$2 AND subject=$3 AND expires_at>now() AND auth_source='device' AND device_key IS NOT NULL";
                const session=await client.query(sql,params);
                if(session.rowCount!==1)throw Error('invalid_notification_owner');
                const key=session.rows[0].device_key;
                const device=await client.query('SELECT public_key FROM cloud_device_credentials WHERE issuer=$1 AND subject=$2 AND public_key=$3 AND revoked_at IS NULL FOR UPDATE',[owner.issuer,owner.subject,key]);
                if(device.rowCount!==1||(await client.query(sql,params)).rowCount!==1)throw Error('invalid_notification_owner');
                // Limit challenges per device and per destination; never send a
                // verification push to an endpoint owned by another session.
                const conflict=await client.query('SELECT 1 FROM notification_subscriptions WHERE endpoint_digest=$1 AND session_hash<>$2',[endpointDigest,sessionHash]);
                if(conflict.rowCount)throw Error('endpoint_proof_limit');
                await client.query("DELETE FROM notification_endpoint_proofs WHERE expires_at<=now() AND (endpoint_digest=$1 OR (issuer=$2 AND subject=$3 AND device_key=$4 AND transport=$5))",
                    [endpointDigest,owner.issuer,owner.subject,key,sub.transport]);
                const row=await client.query("INSERT INTO notification_endpoint_proofs(id,issuer,subject,device_key,session_hash,transport,endpoint_digest,request_digest,proof_digest,expires_at) VALUES($1,$2,$3,$4,$5,$6,$7,$8,$9,now()+interval '90 seconds') ON CONFLICT DO NOTHING",
                    [id,owner.issuer,owner.subject,key,sessionHash,sub.transport,endpointDigest,requestDigest(sub),sha(secret)]);
                if(row.rowCount!==1)throw Error('endpoint_proof_limit');
                await client.query('COMMIT');
                return {id,secret};
            }catch(e){await client.query('ROLLBACK');throw e;}finally{client.release();}
        },
        async register(owner,sessionHash,input,validateEndpoint,proof) {
            if(!validOwner(owner)||! /^[0-9a-f]{64}$/.test(sessionHash||''))throw new Error('invalid_notification_owner');
            const sub=normalizeSubscription(input);
            // No URL/token transport is enabled until its adapter supplies a strict validator.
            if(typeof validateEndpoint!=='function'||validateEndpoint(sub.transport,sub.endpoint)!==true)
                throw new Error('transport_unavailable');
            const id=randomUUID(), row={issuer:owner.issuer,subject:owner.subject,id,transport:sub.transport};
            const client=await pool.connect();
            try {
                await client.query('BEGIN');
                const params=[sessionHash,owner.issuer,owner.subject];
                const sessionSql="SELECT device_key FROM account_sessions WHERE token_hash=$1 AND issuer=$2 AND subject=$3 AND expires_at>now() AND auth_source='device' AND device_key IS NOT NULL";
                const session=await client.query(sessionSql,params);
                if(session.rowCount!==1)throw new Error('invalid_notification_owner');
                const device=await client.query('SELECT public_key FROM cloud_device_credentials WHERE issuer=$1 AND subject=$2 AND public_key=$3 AND revoked_at IS NULL FOR UPDATE',
                    [owner.issuer,owner.subject,session.rows[0].device_key]);
                // Serialize with device retirement and session rotation. Re-read
                // the session AFTER the lock to reject a superseded cookie.
                if(device.rowCount!==1||(await client.query(sessionSql,params)).rowCount!==1)
                    throw new Error('invalid_notification_owner');
                const endpointDigest=digest(sub.transport,sub.endpoint);
                const prior=await client.query('SELECT id,endpoint_digest,endpoint_encrypted FROM notification_subscriptions WHERE session_hash=$1 AND transport=$2',
                    [sessionHash,sub.transport]);
                const previous=prior.rows[0];
                const same=previous?.endpoint_digest===endpointDigest &&
                    cipher.decrypt(previous.endpoint_encrypted,binding({...row,id:previous.id}))===sub.endpoint;
                if(sub.transport==='linux-session'&&(!sessionCapability(sub.endpoint)||proof!==undefined))
                    throw Error('invalid_subscription');
                if(proofReady&&sub.transport!=='linux-session'&&(!same||proof!==undefined)) {
                    if(!proof||!proofFormat(proof.secret))throw Error('endpoint_proof_required');
                    wakeEnvelope(proof.id);
                    const consumed=await client.query(`DELETE FROM notification_endpoint_proofs
                        WHERE id=$1 AND session_hash=$2 AND issuer=$3 AND subject=$4 AND device_key=$5
                          AND transport=$6 AND request_digest=$7 AND proof_digest=$8 AND expires_at>now()`,
                        [proof.id,sessionHash,owner.issuer,owner.subject,session.rows[0].device_key,
                            sub.transport,requestDigest(sub),sha(proof.secret)]);
                    if(consumed.rowCount!==1)throw Error('invalid_endpoint_proof');
                }
                if(prior.rows[0]?.endpoint_digest===endpointDigest) {
                    const existingId=prior.rows[0].id;
                    await client.query('UPDATE notification_subscriptions SET kinds=$2,endpoint_encrypted=$3 WHERE id=$1',
                        [existingId,sub.kinds,cipher.encrypt(sub.endpoint,binding({...row,id:existingId}))]);
                    // Never deliver a category disabled after it was queued.
                    await client.query('DELETE FROM notification_deliveries d USING notification_events e WHERE d.subscription_id=$1 AND d.issuer=e.issuer AND d.subject=e.subject AND d.event_id=e.event_id AND NOT(e.kind=ANY($2::text[])) AND d.delivered_at IS NULL',
                        [existingId,sub.kinds]);
                    await client.query('COMMIT');return existingId;
                }
                const sourceMode=sourceReady?(await client.query('SELECT source_mode FROM notification_subscriptions WHERE session_hash=$1 AND transport=$2',[sessionHash,sub.transport])).rows[0]?.source_mode||'all':'all';
                await client.query('DELETE FROM notification_subscriptions WHERE session_hash=$1 AND transport=$2',[sessionHash,sub.transport]);
                await client.query('INSERT INTO notification_subscriptions(id,issuer,subject,session_hash,transport,endpoint_digest,endpoint_encrypted,kinds) VALUES($1,$2,$3,$4,$5,$6,$7,$8)',
                    [id,owner.issuer,owner.subject,sessionHash,sub.transport,endpointDigest,cipher.encrypt(sub.endpoint,binding(row)),sub.kinds]);
                if(sourceReady&&sourceMode!=='all')await client.query('UPDATE notification_subscriptions SET source_mode=$2 WHERE id=$1',[id,sourceMode]);
                await client.query('COMMIT'); return id;
            }catch(e){await client.query('ROLLBACK');throw e;}finally{client.release();}
        },
        async active(owner,sessionHash,id) {
            if(!validOwner(owner))return false; wakeEnvelope(id);
            const r=await pool.query('SELECT 1 FROM notification_subscriptions n JOIN account_sessions s ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject WHERE n.id=$1 AND n.session_hash=$2 AND n.issuer=$3 AND n.subject=$4 AND s.expires_at>now()',[id,sessionHash,owner.issuer,owner.subject]);
            return r.rowCount===1;
        },
        async current(owner,sessionHash,transport) {
            if(!validOwner(owner)||!transports.has(transport))return null;
            const r=await pool.query(`SELECT n.id,n.kinds${sourceReady?",n.source_mode AS source":""} FROM notification_subscriptions n JOIN account_sessions s
                ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                WHERE n.session_hash=$1 AND n.issuer=$2 AND n.subject=$3 AND n.transport=$4 AND s.expires_at>now()`,
                [sessionHash,owner.issuer,owner.subject,transport]);
            const row=r.rows[0];
            if(row&&previewReady&&transport==='fcm')
                return {...row,presentationCapability:cipher.presentationCapability({...owner,id:row.id,transport})};
            return row||null;
        },
        async activeBadge(owner,sessionHash,id,eventId) {
            if(!previewReady||!validOwner(owner)||typeof eventId!=='string'||eventId.startsWith('prove:'))return null;
            try{wakeEnvelope(id,eventId);}catch{return null;}
            const r=await pool.query(`SELECT floor(extract(epoch FROM e.occurred_at)*1000)::bigint::text AS occurred
                FROM notification_subscriptions n JOIN account_sessions s
                  ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                JOIN notification_deliveries d ON d.subscription_id=n.id AND d.issuer=n.issuer AND d.subject=n.subject
                JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id
                WHERE n.id=$1 AND n.session_hash=$2 AND n.issuer=$3 AND n.subject=$4 AND n.transport='webpush'
                  AND e.event_id=$5 AND s.expires_at>now() AND s.auth_source='device' AND d.attempts>0 AND d.terminal_at IS NULL
                  AND e.kind=ANY(n.kinds) AND e.occurred_at>now()-interval '10 minutes'
                  ${sourceReady?"AND (e.kind='buzz' OR n.source_mode='all' OR d.source_provider=n.source_mode)":""}`,
                [id,sessionHash,owner.issuer,owner.subject,eventId]);
            if(r.rowCount!==1)return null;
            const badge=await badgeFor(owner);
            return badge&&badge.observedAt>=Number(r.rows[0].occurred)?badge:null;
        },
        async readPresentation(capability,id,eventId) {
            if(!previewReady||!sessionCapability(capability))return null;
            try{wakeEnvelope(id,eventId);}catch{return null;}
            if(typeof eventId!=='string'||eventId.startsWith('prove:'))return null;
            const r=await pool.query(`SELECT n.issuer,n.subject,n.id,n.transport,
                floor(extract(epoch FROM e.occurred_at)*1000)::bigint::text AS occurred
                FROM notification_subscriptions n JOIN account_sessions s
                  ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                JOIN notification_deliveries d ON d.subscription_id=n.id AND d.issuer=n.issuer AND d.subject=n.subject
                JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id
                WHERE n.id=$1 AND n.transport='fcm' AND e.event_id=$2
                  AND s.expires_at>now() AND s.auth_source='device' AND d.attempts>0
                  AND d.terminal_at IS NULL AND e.kind=ANY(n.kinds)
                  AND e.occurred_at>now()-interval '10 minutes'
                  ${sourceReady?"AND (e.kind='buzz' OR n.source_mode='all' OR d.source_provider=n.source_mode)":""}`,
                [id,eventId]);
            const row=r.rows[0];if(!row)return null;
            if(!timingSafeEqual(Buffer.from(capability),Buffer.from(cipher.presentationCapability(row))))return null;
            const badge=await badgeFor(row);
            // A poll may dispatch a fresh event before its complete source
            // snapshot commits. Never clear or overwrite a badge with that
            // older observation.
            return badge&&badge.observedAt>=Number(row.occurred)?{badge}:{};
        },
        async setPreview(owner,sessionHash,transport,enabled) {
            if(!previewReady||!validOwner(owner)||!['fcm','webpush','linux-session'].includes(transport)||typeof enabled!=='boolean')
                return null;
            const capability=enabled?randomBytes(32).toString('base64url'):null;
            const r=await pool.query(`UPDATE notification_subscriptions n SET
                preview_digest=$5::char(64),preview_granted_at=CASE WHEN $5::char(64) IS NULL THEN NULL ELSE now() END
                FROM account_sessions s WHERE n.session_hash=$1 AND n.issuer=$2 AND n.subject=$3
                AND n.transport=$4 AND s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                AND s.expires_at>now() AND s.auth_source='device' RETURNING n.id`,
                [sessionHash,owner.issuer,owner.subject,transport,capability?sha(capability):null]);
            return r.rowCount===1?{id:r.rows[0].id,enabled,capability}:null;
        },
        async readPreview(capability,id,eventId) {
            if(!previewReady||!sessionCapability(capability))return null;
            try{wakeEnvelope(id,eventId);}catch{return null;}
            if(typeof eventId!=='string'||eventId.startsWith('prove:'))return null;
            const r=await pool.query(`SELECT n.issuer,n.subject,e.kind,e.event_id,e.preview_encrypted
                FROM notification_subscriptions n JOIN account_sessions s
                  ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                JOIN notification_deliveries d ON d.subscription_id=n.id AND d.issuer=n.issuer AND d.subject=n.subject
                JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id
                WHERE n.id=$1 AND n.preview_digest=$2 AND e.event_id=$3
                  AND s.expires_at>now() AND s.auth_source='device' AND d.attempts>0
                  AND d.terminal_at IS NULL AND e.kind=ANY(n.kinds)
                  AND e.occurred_at>=n.preview_granted_at AND e.occurred_at>now()-interval '10 minutes'
                  ${sourceReady?"AND (e.kind='buzz' OR n.source_mode='all' OR d.source_provider=n.source_mode)":""}`,
                [id,sha(capability),eventId]);
            const row=r.rows[0];if(!row)return null;
            let preview=null;
            if(row.preview_encrypted)try{
                preview=normalizePreview(JSON.parse(cipher.decrypt(row.preview_encrypted,
                    JSON.stringify(['preview',row.issuer,row.subject,row.event_id]))));
            }catch{}
            return {category:row.kind,...(preview||{})};
        },
        async setSource(owner,sessionHash,transport,mode) {
            if(!sourceReady||!validOwner(owner)||!transports.has(transport)||!['all','farcaster','hypersnap'].includes(mode))
                return false;
            const client=await pool.connect();
            try {
                await client.query('BEGIN');
                const r=await client.query(`UPDATE notification_subscriptions n SET source_mode=$5,source_changed_at=CASE WHEN n.source_mode<>$5 THEN now() ELSE n.source_changed_at END
                    FROM account_sessions s WHERE n.session_hash=$1 AND n.issuer=$2 AND n.subject=$3 AND n.transport=$4
                    AND s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject AND s.expires_at>now()
                    AND s.auth_source='device' RETURNING n.id`,[sessionHash,owner.issuer,owner.subject,transport,mode]);
                if(r.rowCount!==1){await client.query('ROLLBACK');return false;}
                // Retire unmatched pending work; keep completed deliveries for deduplication.
                if(mode!=='all')await client.query(`UPDATE notification_deliveries d SET terminal_at=now(),lease_id=NULL,lease_until=NULL FROM notification_events e
                    WHERE d.subscription_id=$1 AND d.issuer=e.issuer AND d.subject=e.subject AND d.event_id=e.event_id
                    AND d.delivered_at IS NULL AND e.kind<>'buzz' AND d.source_provider IS DISTINCT FROM $2`,
                    [r.rows[0].id,mode]);
                await client.query('COMMIT');return true;
            }catch(e){await client.query('ROLLBACK');throw e;}finally{client.release();}
        },
        async target(owner,sessionHash,id,eventId) {
            if(!validOwner(owner))return null;
            wakeEnvelope(id,eventId);
            const r=await pool.query(`SELECT e.target_kind AS kind,e.target_id AS id
                FROM notification_subscriptions n JOIN account_sessions s
                  ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                JOIN notification_deliveries d ON d.subscription_id=n.id AND d.issuer=n.issuer AND d.subject=n.subject
                JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id
                WHERE n.id=$1 AND n.session_hash=$2 AND n.issuer=$3 AND n.subject=$4 AND e.event_id=$5
                  AND s.expires_at>now() AND e.kind=ANY(n.kinds) AND d.attempts>0
                  AND d.terminal_at IS NULL AND e.occurred_at>now()-interval '24 hours'`,
                [id,sessionHash,owner.issuer,owner.subject,eventId]);
            return r.rows[0]||null;
        },
        async revoke(owner,sessionHash,id) {
            if(!validOwner(owner))return false; wakeEnvelope(id);
            const r=await pool.query('DELETE FROM notification_subscriptions WHERE id=$1 AND session_hash=$2 AND issuer=$3 AND subject=$4',[id,sessionHash,owner.issuer,owner.subject]);
            return r.rowCount===1;
        },
        async sourceOwners(issuer,network,source,after='',limit=16,provider=null) {
            if(!['farcaster','hypersnap'].includes(network)||typeof issuer!=='string'||
                typeof after!=='string'||!Number.isInteger(limit)||limit<1||limit>64)
                throw Error('invalid_notification_source_query');
            const r=await pool.query(`SELECT n.issuer,n.subject,
                COALESCE(c.cursor,'') AS cursor,
                floor(extract(epoch FROM min(n.created_at))*1000)::bigint::text AS first_subscribed_ms
                FROM notification_subscriptions n JOIN account_sessions s
                  ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                LEFT JOIN notification_source_cursors c ON c.issuer=n.issuer AND c.subject=n.subject AND c.source=$3
                WHERE n.issuer=$1 AND n.subject LIKE $2 AND n.subject>$4 AND s.expires_at>now()
                AND (n.transport='linux-session' OR EXISTS(SELECT 1 FROM unnest(n.kinds) k WHERE k<>'buzz'))
                ${sourceReady&&provider&&source.endsWith("-"+provider)?"AND (n.source_mode='all' OR n.source_mode=$6)":""}
                GROUP BY n.issuer,n.subject,c.cursor ORDER BY n.subject LIMIT $5`,
                [issuer,network+':%',source,after,limit,...(sourceReady&&provider&&source.endsWith("-"+provider)?[provider]:[])]);
            return r.rows;
        },
        async ingest(owner,source,expectedCursor,nextCursor,events,provider=null) {
            if(!validOwner(owner)||typeof source!=='string'||!/^[a-z][a-z0-9-]{0,63}$/.test(source)
                ||typeof expectedCursor!=='string'||expectedCursor.length>4096||typeof nextCursor!=='string'
                ||nextCursor.length>4096||!Array.isArray(events)||events.length>100)throw new Error('invalid_notification_batch');
            if(provider!==null&&(!sourceReady||!['farcaster','hypersnap'].includes(provider)))throw Error('invalid_notification_provider');
            const normalized=events.map(e=>{
                const {preview,...event}=e;
                return {event:normalizeEvent(event),preview:previewReady?normalizePreview(preview):null};
            }), client=await pool.connect();
            try {
                await client.query('BEGIN');
                await client.query("INSERT INTO notification_source_cursors(issuer,subject,source,cursor) VALUES($1,$2,$3,'') ON CONFLICT DO NOTHING",[owner.issuer,owner.subject,source]);
                const c=await client.query('SELECT cursor FROM notification_source_cursors WHERE issuer=$1 AND subject=$2 AND source=$3 FOR UPDATE',[owner.issuer,owner.subject,source]);
                if(c.rows[0]?.cursor!==expectedCursor){await client.query('ROLLBACK');return false;}
                for(const {event:e,preview} of normalized) {
                    const inserted=await client.query('INSERT INTO notification_events(issuer,subject,event_id,kind,occurred_at,target_kind,target_id) VALUES($1,$2,$3,$4,to_timestamp($5::double precision/1000),$6,$7) ON CONFLICT DO NOTHING',[owner.issuer,owner.subject,e.eventId,e.kind,e.occurredAt,e.targetKind,e.targetId]);
                    if(previewReady&&preview&&inserted.rowCount===1) {
                        const encrypted=cipher.encrypt(JSON.stringify(preview),JSON.stringify(['preview',owner.issuer,owner.subject,e.eventId]));
                        // Never persist details for an owner without an active,
                        // pre-existing opt-in on the matching source/category.
                        await client.query(`UPDATE notification_events e SET preview_encrypted=$4
                            WHERE e.issuer=$1 AND e.subject=$2 AND e.event_id=$3 AND EXISTS(
                                SELECT 1 FROM notification_subscriptions n JOIN account_sessions s
                                ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                                WHERE n.issuer=e.issuer AND n.subject=e.subject AND n.preview_digest IS NOT NULL
                                AND s.expires_at>now() AND e.occurred_at>=n.preview_granted_at AND e.kind=ANY(n.kinds)
                                ${sourceReady?"AND (n.source_mode='all' OR n.source_mode=$5)":""})`,
                            [owner.issuer,owner.subject,e.eventId,encrypted,...(sourceReady?[provider]:[])]);
                    }
                    if(sourceReady&&provider&&e.occurredAt>Date.now()-300_000)await client.query(`INSERT INTO notification_deliveries(subscription_id,issuer,subject,event_id,source_provider)
                        SELECT n.id,n.issuer,n.subject,$3,$6 FROM notification_subscriptions n JOIN account_sessions s ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                        WHERE n.issuer=$1 AND n.subject=$2 AND $4=ANY(n.kinds) AND s.expires_at>now()
                        AND floor(extract(epoch FROM n.created_at)*1000)<=$5::bigint AND (n.source_mode='all' OR n.source_mode=$6)
                        AND floor(extract(epoch FROM n.source_changed_at)*1000)<=$5::bigint
                        ON CONFLICT DO NOTHING`,[owner.issuer,owner.subject,e.eventId,e.kind,e.occurredAt,provider]);
                    else if(inserted.rowCount===1&&e.occurredAt>Date.now()-300_000)await client.query(`INSERT INTO notification_deliveries(subscription_id,issuer,subject,event_id) SELECT n.id,n.issuer,n.subject,$3 FROM notification_subscriptions n JOIN account_sessions s ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject WHERE n.issuer=$1 AND n.subject=$2 AND $4=ANY(n.kinds) AND s.expires_at>now() AND floor(extract(epoch FROM n.created_at)*1000)<=$5::bigint ${sourceReady?"AND n.source_mode='all'":""} ON CONFLICT DO NOTHING`,[owner.issuer,owner.subject,e.eventId,e.kind,e.occurredAt]);
                }
                await client.query('UPDATE notification_source_cursors SET cursor=$4,updated_at=now() WHERE issuer=$1 AND subject=$2 AND source=$3',[owner.issuer,owner.subject,source,nextCursor]);
                await client.query('COMMIT');return true;
            }catch(e){await client.query('ROLLBACK');throw e;}finally{client.release();}
        },
        async prune() {
            if(previewReady)await pool.query(`UPDATE notification_events SET preview_encrypted=NULL
                WHERE (issuer,subject,event_id) IN (SELECT issuer,subject,event_id FROM notification_events
                WHERE preview_encrypted IS NOT NULL AND occurred_at<=now()-interval '10 minutes' LIMIT 256)`);
            if(proofReady)await pool.query("DELETE FROM notification_endpoint_proofs WHERE id IN (SELECT id FROM notification_endpoint_proofs WHERE expires_at<=now() LIMIT 256)");
            await pool.query("DELETE FROM notification_subscriptions WHERE id IN (SELECT n.id FROM notification_subscriptions n JOIN account_sessions s ON s.token_hash=n.session_hash WHERE s.expires_at<=now() LIMIT 256)");
            await pool.query("DELETE FROM notification_events e WHERE (issuer,subject,event_id) IN (SELECT issuer,subject,event_id FROM notification_events WHERE created_at<now()-interval '7 days' LIMIT 256)");
            await pool.query("UPDATE notification_deliveries SET terminal_at=now(),lease_id=NULL,lease_until=NULL WHERE (subscription_id,event_id) IN (SELECT d.subscription_id,d.event_id FROM notification_deliveries d JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id WHERE d.delivered_at IS NULL AND d.terminal_at IS NULL AND (d.lease_until IS NULL OR d.lease_until<now()) AND (d.attempts>=8 OR e.occurred_at<=now()-interval '5 minutes') LIMIT 256)");
        },
        async sessionPoll(capability,ack=null) {
            if(!sessionCapability(capability))return null;
            const key=digest('linux-session',capability);
            const active=await pool.query(`SELECT n.id,n.issuer,n.subject FROM notification_subscriptions n JOIN account_sessions s
                ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                WHERE n.transport='linux-session' AND n.endpoint_digest=$1 AND s.expires_at>now()`,[key]);
            if(active.rowCount!==1)return null;
            const row=active.rows[0],subscription=row.id;
            const badge=await badgeFor(row);
            const idle={subscriptionId:subscription,wake:null,...(badge?{badge}:{})};
            if(ack){
                // A lease receipt authorizes only this subscription's delivery.
                await pool.query(`UPDATE notification_deliveries d SET delivered_at=now(),lease_id=NULL,lease_until=NULL
                    FROM notification_subscriptions n JOIN account_sessions s
                    ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
                    WHERE d.subscription_id=n.id AND n.id=$1 AND n.endpoint_digest=$2
                    AND s.expires_at>now() AND d.event_id=$3 AND d.lease_id=$4
                    AND d.lease_until>now() AND d.delivered_at IS NULL AND d.terminal_at IS NULL`,
                    [subscription,key,ack.eventId,ack.leaseId]);
            }
            const lease=await this.lease(subscription);
            if(!lease)return idle;
            // Reuse the same current-consent/category/age checks as outbound transports.
            const destination=await this.destination(lease);
            if(!destination||destination.transport!=='linux-session'||destination.endpoint!==capability){
                await this.settle(lease,'terminal');
                return idle;
            }
            return {...idle,wake:wakeEnvelope(subscription,lease.event_id),leaseId:lease.lease_id,...(previewReady?{}:{category:destination.category})};
        },
        async lease(sessionId=null) {
            const id=randomUUID();
            const r=await pool.query("WITH candidate AS (SELECT d.subscription_id,d.event_id FROM notification_deliveries d JOIN notification_subscriptions n ON n.id=d.subscription_id AND n.issuer=d.issuer AND n.subject=d.subject JOIN account_sessions s ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id WHERE (($2::uuid IS NULL AND n.transport<>'linux-session') OR ($2::uuid IS NOT NULL AND n.transport='linux-session' AND n.id=$2)) AND e.occurred_at>now()-interval '5 minutes' AND d.delivered_at IS NULL AND d.terminal_at IS NULL AND d.attempts<8 AND d.next_attempt_at<=now() AND (d.lease_until IS NULL OR d.lease_until<now()) AND s.expires_at>now() ORDER BY d.next_attempt_at LIMIT 1 FOR UPDATE OF d SKIP LOCKED) UPDATE notification_deliveries d SET lease_id=$1,lease_until=now()+interval '60 seconds',attempts=d.attempts+1 FROM candidate c WHERE d.subscription_id=c.subscription_id AND d.event_id=c.event_id RETURNING d.subscription_id,d.event_id,d.attempts,d.lease_id",[id,sessionId]);
            return r.rows[0]||null;
        },
        async destination(lease) {
            const r=await pool.query('SELECT n.id,n.issuer,n.subject,n.transport,n.endpoint_encrypted,e.kind AS category'+(sourceReady?',n.source_mode,d.source_provider':'')+' FROM notification_deliveries d JOIN notification_subscriptions n ON n.id=d.subscription_id AND n.issuer=d.issuer AND n.subject=d.subject JOIN account_sessions s ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject JOIN notification_events e ON e.issuer=d.issuer AND e.subject=d.subject AND e.event_id=d.event_id WHERE d.subscription_id=$1 AND d.event_id=$2 AND d.lease_id=$3 AND d.lease_until>now() AND s.expires_at>now() AND e.kind=ANY(n.kinds) AND e.occurred_at>now()-interval \'5 minutes\'',[lease.subscription_id,lease.event_id,lease.lease_id]);
            const row=r.rows[0];
            if(!row)return null;
            if(sourceReady&&row.category!=='buzz'&&row.source_mode!=='all'&&row.source_provider!==row.source_mode)return null;
            if(lease.event_id.startsWith('buzz:')) {
                if(!buzzReady)return null;
                const consent=await pool.query(`SELECT 1 FROM genybuzz_events b JOIN genybuzz_preferences p
                    ON p.issuer=b.recipient_issuer AND p.subject=b.recipient_subject
                    WHERE b.id::text=$1 AND b.recipient_issuer=$2 AND b.recipient_subject=$3
                    AND b.seen_at IS NULL AND b.expires_at>now() AND p.enabled=true
                    AND NOT EXISTS (SELECT 1 FROM notifications x WHERE x.issuer=$2 AND x.subject=$3
                        AND x.id='00000000-0000-4000-8000-000000000003'::uuid
                        AND x.deleted_at IS NULL AND x.payload->>'mood'='dnd')
                    AND NOT EXISTS (SELECT 1 FROM notifications m
                        WHERE m.id='00000000-0000-4000-8000-000000000005'::uuid
                        AND m.deleted_at IS NULL AND m.source='genycaster' AND m.kind='muted_profiles'
                        AND ((m.issuer=b.recipient_issuer AND m.subject=b.recipient_subject
                            AND (m.payload->'muted_fids') ? split_part(b.sender_subject,':',2))
                         OR (m.issuer=b.sender_issuer AND m.subject=b.sender_subject
                            AND (m.payload->'muted_fids') ? split_part(b.recipient_subject,':',2))))`,
                    [lease.event_id.slice(5),row.issuer,row.subject]);
                if(consent.rowCount!==1)return null;
            }
            return {transport:row.transport,endpoint:cipher.decrypt(row.endpoint_encrypted,binding(row)),
                ...(['linux-session','fcm'].includes(row.transport)?{category:row.category}:{})};
        },
        async settle(lease,outcome) {
            if(!['delivered','retry','expired','terminal'].includes(outcome))throw new Error('invalid_delivery_outcome');
            if(outcome==='expired') {
                await pool.query('DELETE FROM notification_subscriptions n USING notification_deliveries d WHERE n.id=d.subscription_id AND d.subscription_id=$1 AND d.event_id=$2 AND d.lease_id=$3',[lease.subscription_id,lease.event_id,lease.lease_id]);return;
            }
            await pool.query("UPDATE notification_deliveries SET lease_id=NULL,lease_until=NULL,delivered_at=CASE WHEN $4='delivered' THEN now() ELSE delivered_at END,terminal_at=CASE WHEN $4='terminal' OR ($4='retry' AND attempts>=8) THEN now() ELSE terminal_at END,next_attempt_at=now()+($5::integer*interval '1 second') WHERE subscription_id=$1 AND event_id=$2 AND lease_id=$3",[lease.subscription_id,lease.event_id,lease.lease_id,outcome,retryDelay(lease.attempts)]);
        }
    };
}
// One lease per attempt. Adapters must enforce TLS, destination policy and a
// timeout shorter than the lease; provider responses never enter client logs.
export async function dispatchOne(store,adapters) {
    const lease=await store.lease();if(!lease)return false;
    let outcome='retry';
    try {
        const destination=await store.destination(lease);
        const send=destination&&Object.hasOwn(adapters,destination.transport)?adapters[destination.transport]:null;
        if(!destination)outcome='terminal';
        else if(typeof send==='function') {
            const wake=wakeEnvelope(lease.subscription_id,lease.event_id);
            // Only the FCM adapter may opt into an allowlisted activity hint.
            if(!store.previewReady&&destination.transport==='fcm'&&wake.version===2&&kinds.includes(destination.category))
                wake.category=destination.category;
            const result=await send(destination.endpoint,wake,{signal:AbortSignal.timeout(20_000)});
            if(['delivered','retry','expired','terminal'].includes(result))outcome=result;
        }
    }catch{}
    await store.settle(lease,outcome);return true;
}
