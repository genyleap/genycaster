import {createDeliveryStore,createEndpointCipher} from './notification_delivery.mjs';
// The database role for this pool is restricted to the application datastore.
// No JOIN to OpenProof tables, provider credentials, or protocol signer keys.
import {randomUUID,randomBytes} from 'node:crypto';
import {proWalletMessage} from './pro_wallet_proof.mjs';
import {STREAK_START_DAY,eligibleStreakDay} from './streaks.mjs';
import {createNeynarRegistrationLedger} from './neynar_registration_store.mjs';
// Internal singleton row inside the existing per-account notifications table.
// A dedicated state endpoint owns it; ordinary notification APIs cannot write it.
const NOTIFICATION_SEEN_ROW='00000000-0000-4000-8000-000000000001';
const PROFILE_STATUS_ROW='00000000-0000-4000-8000-000000000003';
const STREAK_PREFERENCES_ROW='00000000-0000-4000-8000-000000000004';
const MUTED_PROFILES_ROW='00000000-0000-4000-8000-000000000005';
const STICKER_PACKS_ROW='00000000-0000-4000-8000-000000000006';

const COLUMNS=Object.freeze({
  drafts:'id,kind,title,content,revision,deleted_at,updated_at',
  tasks:'id,kind,schedule_at,timezone,payload,state,revision,attempt_count,executed_at,deleted_at,updated_at',
  notifications:'id,source,kind,payload,occurred_at,read_at,deleted_at,revision,updated_at',
  connections:'provider,display_name,preferred_username,provider_profile_url,manual_profile_url,publicly_visible,last_confirmed_at,updated_at',
  bookmarks:"encode(cast_hash,'hex') AS cast_hash,is_deleted,changed_seq,changed_at",
});
function normalizeRow(entity, row) {
  if (!row) return null;
  if (entity==='bookmarks') return {...row,cast_hash:'0x'+row.cast_hash};
  if (entity==='drafts' || entity==='tasks' || entity==='notifications')
    return {...row,revision:Number(row.revision)};
  return row;
}

export async function createPgStore(connectionString, {poolFactory}={}) {
  if (!connectionString) throw new Error('GENYCASTER_DATABASE_URL is required');
  const settings={connectionString, max:8, connectionTimeoutMillis:4000,
    idleTimeoutMillis:20000, statement_timeout:6000};
  const pool=poolFactory ? poolFactory(settings)
    : new (await import('pg')).Pool(settings);
  // Schema v3 is enough to keep the existing account API operational.
  // Do not require an un-applied v4 migration on a PM2 restart. The session
  // endpoints fail closed until the additive migration is applied and the
  // backend is restarted; the other account data remains available.
  const migrations=await pool.query(
    'SELECT version FROM schema_migrations WHERE version IN (3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23)');
  const versions=new Set(migrations.rows.map(row=>Number(row.version)));
  if (!versions.has(3)) {
    await pool.end();
    throw new Error('Genycaster database schema v3 is required');
  }
  const sessionsReady=versions.has(4);
  const bookmarkPreviewsReady=versions.has(5);
  const topicsReady=versions.has(6);
  const bookmarkCollectionsReady=versions.has(7);
  const secondaryCategoriesReady=versions.has(8);
  const multipleRolesReady=versions.has(9);
  const streakReady=versions.has(10);
  const feedbackReady=versions.has(11);
  const proBillingReady=versions.has(12);
  const neynarRegistrationReady=versions.has(13);
  const buzzReady=versions.has(14);
  const proWalletReady=versions.has(15);
  const proMultiProtocolQuoteReady=versions.has(16);
  const cloudDevicesReady=sessionsReady&&versions.has(17)&&versions.has(18);
  // Reserved singleton in the existing account-owned notifications table.
  // Schema v3+ already supports private JSONB settings and atomic revisions.
  const stickerPacksReady=versions.has(3);
  let buzzCleanupAt=0;
  async function pruneExpiredBuzz() {
    if(!buzzReady || Date.now()<buzzCleanupAt)return;
    buzzCleanupAt=Date.now()+60_000;
    // Bounded opportunistic cleanup, not an unbounded per-request DELETE.
    // Every inbox read independently excludes expired events.
    try {
      await pool.query(`DELETE FROM genybuzz_events WHERE id IN
        (SELECT id FROM genybuzz_events
         WHERE expires_at<now() ORDER BY expires_at LIMIT 64)`);
    }catch{} // Maintenance failure must not interrupt an authenticated inbox.
  }
  return {
    close:()=>pool.end(),
    createNotificationDelivery: key => cloudDevicesReady && versions.has(19) && versions.has(20) && versions.has(21)
        ? createDeliveryStore(pool,createEndpointCipher(key),{buzzReady,proofReady:true,sourceReady:versions.has(22),previewReady:versions.has(23)}) : null,
    proBillingReady:()=>proBillingReady,
    proMultiProtocolQuoteReady:()=>proMultiProtocolQuoteReady,
    proWalletReady:()=>proWalletReady,
    neynarRegistrationReady:()=>neynarRegistrationReady,
    buzzReady:()=>buzzReady,
    stickerPacksReady:()=>stickerPacksReady,
    neynarRegistrationLedger:neynarRegistrationReady
      ?createNeynarRegistrationLedger(pool):null,
    async getProWallets({issuer,subject}) {
      if(!proWalletReady)return [];
      const result=await pool.query(`SELECT address FROM pro_wallets
        WHERE issuer=$1 AND subject=$2 ORDER BY verified_at DESC LIMIT 20`,
        [issuer,subject]);
      return result.rows.map(row=>row.address);
    },
    async createProWalletChallenge({issuer,subject},address) {
      if(!proWalletReady)throw new Error('pro_wallet_unavailable');
      const client=await pool.connect();
      try{
        await client.query('BEGIN');
        // Serialize rate limits for one account even with concurrent clients.
        await client.query('SELECT pg_advisory_xact_lock(hashtext($1),hashtext($2))',
          ['pro_wallet_proof',issuer+'|'+subject]);
        const count=await client.query(`SELECT COUNT(*)::int AS total
          FROM pro_wallet_challenges WHERE issuer=$1 AND subject=$2
          AND created_at > now()-interval '1 hour'`,[issuer,subject]);
        if(Number(count.rows[0]?.total||0)>=8){
          await client.query('ROLLBACK');return null;
        }
        const id=randomUUID();
        const expires=new Date(Date.now()+5*60_000).toISOString();
        const nonce=randomBytes(16).toString('hex');
        const message=proWalletMessage({issuer,subject},address,nonce,expires);
        await client.query(`INSERT INTO pro_wallet_challenges
          (id,issuer,subject,address,message,expires_at)
          VALUES($1::uuid,$2,$3,$4,$5,$6::timestamptz)`,
          [id,issuer,subject,address,message,expires]);
        await client.query('COMMIT');
        return {id,message,expires_at:expires,address};
      }catch(error){
        try{await client.query('ROLLBACK');}catch{}
        throw error;
      }finally{client.release();}
    },
    async consumeProWalletChallenge({issuer,subject},id) {
      if(!proWalletReady)throw new Error('pro_wallet_unavailable');
      const result=await pool.query(`UPDATE pro_wallet_challenges SET consumed_at=now()
        WHERE id=$1::uuid AND issuer=$2 AND subject=$3
          AND consumed_at IS NULL AND expires_at>now()
        RETURNING address,message`,[id,issuer,subject]);
      return result.rows[0]||null;
    },
    async saveProWallet({issuer,subject},address) {
      if(!proWalletReady)throw new Error('pro_wallet_unavailable');
      // A signed proof is required by the HTTP handler before calling here.
      const result=await pool.query(`INSERT INTO pro_wallets
        (issuer,subject,address) VALUES($1,$2,$3)
        ON CONFLICT(issuer,subject,address)
        DO UPDATE SET verified_at=now() RETURNING address`,
        [issuer,subject,address]);
      return result.rows[0]?.address===address;
    },
    // Subscription state is authoritative even when the GENY price oracle is
    // offline. Time-based expiry is checked by PostgreSQL on every Pro write.
    async getProSubscription({issuer,subject}) {
      if(!proBillingReady)throw new Error('pro_billing_schema_unavailable');
      const result=await pool.query(
        'SELECT expires_at FROM pro_subscriptions WHERE issuer=$1 AND subject=$2',
        [issuer,subject]);
      return result.rows[0]||null;
    },
    async createProQuote({issuer,subject},quote) {
      if(!proBillingReady)throw new Error('pro_billing_schema_unavailable');
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        await client.query(
          'SELECT pg_advisory_xact_lock(hashtext($1),hashtext($2))',
          [issuer,subject]);
        const count=await client.query(
          'SELECT count(*)::integer AS pending FROM pro_quotes WHERE issuer=$1 AND subject=$2 AND status=$3 AND expires_at>now()',
          [issuer,subject,'quoted']);
        if(Number(count.rows[0]?.pending||0)>=3) {
          await client.query('ROLLBACK');
          return null;
        }
        const result=await client.query(`INSERT INTO pro_quotes
            (id,issuer,subject,price_usd_cents,geny_price_usd,
             amount_base_units,token,treasury,chain_id,created_at,expires_at)
          VALUES ($1::uuid,$2,$3,$4,$5,$6::numeric,$7,$8,$9,$10,$11)
          RETURNING id::text,price_usd_cents,geny_price_usd,
            amount_base_units::text,token,treasury,chain_id,
            created_at,expires_at,status`,
          [quote.id,issuer,subject,quote.price_usd_cents,quote.geny_price_usd,
           quote.amount_base_units,quote.token,quote.treasury,quote.chain_id,
           quote.created_at,quote.expires_at]);
        await client.query('COMMIT');
        return result.rows[0];
      }catch(error) {
        try {await client.query('ROLLBACK');}catch{}
        throw error;
      }finally {client.release();}
    },
    async getProQuote({issuer,subject},id) {
      if(!proBillingReady)throw new Error('pro_billing_schema_unavailable');
      const result=await pool.query(`SELECT id::text,price_usd_cents,
        amount_base_units::text,geny_price_usd,token,treasury,chain_id,
        created_at,expires_at,status,tx_hash FROM pro_quotes
        WHERE issuer=$1 AND subject=$2 AND id=$3::uuid`,
        [issuer,subject,id]);
      return result.rows[0]||null;
    },
    async confirmProPayment({issuer,subject},quoteId,receipt) {
      if(!proBillingReady)throw new Error('pro_billing_schema_unavailable');
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        const locked=await client.query(`SELECT id::text,status,tx_hash,
            price_usd_cents,amount_base_units::text FROM pro_quotes
          WHERE issuer=$1 AND subject=$2 AND id=$3::uuid FOR UPDATE`,
          [issuer,subject,quoteId]);
        const quote=locked.rows[0];
        if(!quote) {
          await client.query('ROLLBACK');
          return {status:'not_found'};
        }
        if(quote.status==='paid') {
          await client.query('ROLLBACK');
          return {status:quote.tx_hash===receipt.tx_hash?'already_paid':'conflict'};
        }
        // A transaction can activate exactly one quote, even across accounts.
        const payment=await client.query(`INSERT INTO pro_payments
          (tx_hash,quote_id,issuer,subject,price_usd_cents,
           amount_base_units,payer,block_number,block_hash)
          VALUES ($1,$2::uuid,$3,$4,$5,$6::numeric,$7,$8::bigint,$9)
          ON CONFLICT DO NOTHING RETURNING tx_hash`,
          [receipt.tx_hash,quote.id,issuer,subject,quote.price_usd_cents,
           quote.amount_base_units,receipt.payer,receipt.block_number,
           receipt.block_hash]);
        if(!payment.rowCount) {
          await client.query('ROLLBACK');
          return {status:'conflict'};
        }
        await client.query(`UPDATE pro_quotes SET status='paid',tx_hash=$2,
          paid_at=now() WHERE id=$1::uuid`,[quote.id,receipt.tx_hash]);
        const renewed=await client.query(`INSERT INTO pro_subscriptions
          (issuer,subject,expires_at,updated_at)
          VALUES ($1,$2,now()+interval '30 days',now())
          ON CONFLICT(issuer,subject) DO UPDATE SET
            expires_at=GREATEST(pro_subscriptions.expires_at,now())+
              interval '30 days',
            updated_at=now()
          RETURNING expires_at`,[issuer,subject]);
        await client.query('COMMIT');
        return {status:'paid',expires_at:renewed.rows[0].expires_at};
      }catch(error) {
        try {await client.query('ROLLBACK');}catch{}
        throw error;
      }finally {client.release();}
    },
    feedbackReady:()=>feedbackReady,
    async submitFeedback(owner, item) {
      if (!feedbackReady) throw new Error('feedback_schema_unavailable');
      // Serialize quota checks for this verified identity. A naked COUNT
      // inside INSERT can otherwise admit >10 reports when parallel requests
      // read the same snapshot. The transaction releases the lock on exit.
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        await client.query(
          'SELECT pg_advisory_xact_lock(hashtext($1),hashtext($2))',
          [owner.issuer,owner.subject]);
        // The only writable fields come from validated input. Ownership,
        // status, points and timestamps are always server-assigned.
        const result=await client.query(`INSERT INTO feedback_reports
            (id,issuer,subject,category,sentiment,message,platform,app_version,route)
          SELECT $1::uuid,$2,$3,$4,$5,$6,$7,$8,$9
          WHERE (SELECT count(*) FROM feedback_reports
              WHERE issuer=$2 AND subject=$3 AND created_at > now()-interval '24 hours') < 10
          RETURNING id,category,status,points_awarded,created_at,message`,
          [randomUUID(),owner.issuer,owner.subject,item.category,item.sentiment,
           item.message,item.platform,item.appVersion,item.route]);
        await client.query('COMMIT');
        return result.rows[0] || null;
      } catch(error) {
        try {await client.query('ROLLBACK');} catch {}
        throw error;
      } finally {
        client.release();
      }
    },
    async getFeedbackOverview(owner) {
      if (!feedbackReady) throw new Error('feedback_schema_unavailable');
      const [counts,reports]=await Promise.all([
        pool.query(`SELECT count(*)::integer AS total,
          count(*) FILTER(WHERE status IN ('accepted','resolved'))::integer AS accepted,
          count(*) FILTER(WHERE status='resolved')::integer AS resolved,
          count(*) FILTER(WHERE status='rejected')::integer AS rejected,
          coalesce(sum(points_awarded),0)::integer AS points
          FROM feedback_reports WHERE issuer=$1 AND subject=$2`,
          [owner.issuer,owner.subject]),
        pool.query(`SELECT id,category,message,status,review_note,points_awarded,created_at,updated_at
          FROM feedback_reports WHERE issuer=$1 AND subject=$2
          ORDER BY created_at DESC LIMIT 30`,[owner.issuer,owner.subject])
      ]);
      return {stats:counts.rows[0],reports:reports.rows};
    },
    // A reserved account-owned notification record, distinct from notifications
    // displayed to users. No schema changes or additional database privileges.
    async getPublicProfileStatus({fid,issuer,subject,network}) {
      const result=await pool.query(`SELECT payload,revision::text,updated_at
        FROM notifications WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
          AND source='genycaster' AND kind='profile_status'
          AND deleted_at IS NULL
          AND (payload->>'visible')::boolean=true
          AND payload->>'mood'<>'none' LIMIT 1`,
        [issuer,subject,PROFILE_STATUS_ROW]);
      return result.rows[0] ? {...result.rows[0].payload,
        fid:String(fid),network,revision:result.rows[0].revision,
        updated_at:result.rows[0].updated_at} : null;
    },
    // Curated profile classifications are public only after owner opt-in.
    // Custom links and account identifiers never enter this projection.
    async getPublicProfileExtras({fid,issuer,subject,network}) {
      const extra=secondaryCategoriesReady
        ? 'secondary_categories' : "'[]'::jsonb AS secondary_categories";
      const roles=multipleRolesReady
        ? 'roles' : "CASE WHEN profession='' THEN '[]'::jsonb ELSE jsonb_build_array(profession) END AS roles";
      const result=await pool.query(`SELECT category,profession,${extra},${roles}
        FROM profile_extras WHERE issuer=$1 AND subject=$2
          AND publicly_visible=true LIMIT 1`,[issuer,subject]);
      if(!result.rows[0])return null;
      const {category,profession,secondary_categories,roles:roleValues}=result.rows[0];
      return {fid:String(fid),network,category,profession,
        secondary_categories,roles:roleValues};
    },
    async getOwnProfileStatus({issuer,subject,fid}) {
      const result=await pool.query(`SELECT payload,revision::text,updated_at
        FROM notifications WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
          AND source='genycaster' AND kind='profile_status'
          AND deleted_at IS NULL LIMIT 1`,
        [issuer,subject,PROFILE_STATUS_ROW]);
      return result.rows[0] ? {...result.rows[0].payload,
        fid:String(fid),revision:result.rows[0].revision,
        updated_at:result.rows[0].updated_at} : null;
    },
    async putProfileStatus({issuer,subject,fid},item) {
      // First write requires revision=0; later writes MUST produce an INSERT
      // candidate so ON CONFLICT can perform the revision-checked UPDATE.
      // Previously WHERE $5=0 suppressed ALL updates once revision became 1.
      // The EXISTS gate also prevents a stale nonzero revision from creating
      // a missing row, without bypassing the optimistic concurrency check.
      const result=await pool.query(`INSERT INTO notifications
          (issuer,subject,id,source,kind,payload,occurred_at,revision)
          SELECT $1,$2,$3::uuid,'genycaster','profile_status',$4::jsonb,now(),1
          WHERE $5::bigint=0 OR EXISTS (
            SELECT 1 FROM notifications
            WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
              AND source='genycaster' AND kind='profile_status'
              AND deleted_at IS NULL
          )
          ON CONFLICT(issuer,subject,id) DO UPDATE SET
            payload=EXCLUDED.payload,occurred_at=now(),read_at=NULL,
            updated_at=now(),revision=notifications.revision+1
          WHERE notifications.revision=$5::bigint
            AND notifications.source='genycaster'
            AND notifications.kind='profile_status'
            AND notifications.deleted_at IS NULL
          RETURNING payload,revision::text,updated_at`,
          [issuer,subject,PROFILE_STATUS_ROW,JSON.stringify({
            mood:item.mood,note:item.note,visible:item.visible
          }),item.revision]);
      return result.rows[0] ? {...result.rows[0].payload,
        fid:String(fid),revision:result.rows[0].revision,
        updated_at:result.rows[0].updated_at} : null;
    },
    streakReady:()=>streakReady,
    async getPublicActivitySource(fid,issuer) {
      const result=await pool.query(`SELECT n.payload->>'activity_source' AS activity_source,
        (SELECT c.preferred_username FROM connections c
          WHERE c.issuer=n.issuer AND c.subject=n.subject
            AND c.provider='github' AND c.publicly_visible=true
            AND c.last_confirmed_at IS NOT NULL LIMIT 1) AS github_login
        FROM notifications n WHERE n.issuer=$1 AND n.subject=$2
          AND n.id=$3::uuid AND n.source='genycaster'
          AND n.kind='streak_preferences' AND n.deleted_at IS NULL LIMIT 1`,
        [issuer,'farcaster:'+fid,STREAK_PREFERENCES_ROW]);
      const row=result.rows[0];
      const github=typeof row?.github_login==='string' &&
        /^[A-Za-z0-9](?:[A-Za-z0-9-]{0,37}[A-Za-z0-9])?$/.test(row.github_login)
          ?row.github_login:'';
      return {activity_source:row?.activity_source==='github' && github
        ?'github':'casts',github_login:github};
    },
    async getStreakPreferences({issuer,subject}) {
      const result=await pool.query(`SELECT payload,revision::text FROM notifications
        WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
          AND source='genycaster' AND kind='streak_preferences'
          AND deleted_at IS NULL LIMIT 1`,[issuer,subject,STREAK_PREFERENCES_ROW]);
      const row=result.rows[0];
      return {activity_source:row?.payload?.activity_source==='github'?'github':'casts',
        leaderboard_visible:row?.payload?.leaderboard_visible===true,
        revision:Number(row?.revision||0)};
    },
    async putStreakPreferences({issuer,subject},item) {
      const payload=JSON.stringify({activity_source:item.activity_source,
        leaderboard_visible:item.leaderboard_visible});
      const result=await pool.query(`INSERT INTO notifications
          (issuer,subject,id,source,kind,payload,occurred_at,revision)
        SELECT $1,$2,$3::uuid,'genycaster','streak_preferences',$4::jsonb,now(),1
        WHERE $5::bigint=0 OR EXISTS (
          SELECT 1 FROM notifications WHERE issuer=$1 AND subject=$2
          AND id=$3::uuid AND source='genycaster'
          AND kind='streak_preferences' AND deleted_at IS NULL)
        ON CONFLICT(issuer,subject,id) DO UPDATE SET
          payload=EXCLUDED.payload,updated_at=now(),
          occurred_at=now(),revision=notifications.revision+1
        WHERE notifications.revision=$5::bigint
          AND notifications.source='genycaster'
          AND notifications.kind='streak_preferences'
          AND notifications.deleted_at IS NULL
        RETURNING revision::text`,
        [issuer,subject,STREAK_PREFERENCES_ROW,payload,item.revision]);
      if(!result.rows[0])return null;
      return {activity_source:item.activity_source,
        leaderboard_visible:item.leaderboard_visible,
        revision:Number(result.rows[0].revision)};
    },
    async listStreakLeaderboard(kind) {
      if(!streakReady)throw new Error('streak_migration_required');
      // Only explicitly opted-in accounts. A leader's current run can
      // end yesterday; until UTC day-end it must not be reset.
      // Rank all eligible accounts in PostgreSQL before applying LIMIT.
      const result=await pool.query(`WITH eligible AS (
          SELECT issuer,subject FROM notifications
          WHERE id=$1::uuid AND source='genycaster'
            AND kind='streak_preferences' AND deleted_at IS NULL
            AND payload->>'leaderboard_visible'='true'
        ), daily AS (
          SELECT DISTINCT e.issuer,e.subject,e.credited_on AS day
          FROM streak_cast_events e
          INNER JOIN eligible u ON e.issuer=u.issuer AND e.subject=u.subject
          WHERE e.credited_on >= ((now() AT TIME ZONE 'UTC')::date-730)
            AND e.credited_on >= $3::date
            AND ($2::text='activity' OR e.kind='cast')
        ), numbered AS (
          SELECT issuer,subject,day,
            day-(row_number() OVER
              (PARTITION BY issuer,subject ORDER BY day))::int AS grp
          FROM daily
        ), runs AS (
          SELECT issuer,subject,max(day) AS last_day,
            count(*)::int AS days FROM numbered
          GROUP BY issuer,subject,grp
        ), ranked AS (
          SELECT issuer,subject,
            max(CASE WHEN last_day>=((now() AT TIME ZONE 'UTC')::date-1)
              THEN days ELSE 0 END)::int AS current,
            max(days)::int AS longest,sum(days)::int AS total
          FROM runs GROUP BY issuer,subject
        )
        SELECT substring(subject from 11) AS fid,current,longest,total
        FROM ranked WHERE current>0
        ORDER BY current DESC,longest DESC,total DESC,
          substring(subject from 11)::bigint ASC
        LIMIT 100`,[STREAK_PREFERENCES_ROW,kind,STREAK_START_DAY]);
      return result.rows.map((row,i)=>({
        rank:i+1,fid:String(row.fid),current:Number(row.current),
        longest:Number(row.longest),total:Number(row.total)}));
    },
    async listStreakEvents({issuer,subject}) {
      if(!streakReady)throw new Error('streak_migration_required');
      // A prolific day cannot evict older active days from the bounded read.
      const result=await pool.query(`SELECT DISTINCT ON (credited_on,kind)
          credited_on::text AS day,kind
        FROM streak_cast_events
        WHERE issuer=$1 AND subject=$2
          AND credited_on>=((now() AT TIME ZONE 'UTC')::date-730)
          AND credited_on >= $3::date
        ORDER BY credited_on DESC,kind LIMIT 1462`,[issuer,subject,STREAK_START_DAY]);
      return result.rows;
    },
    async recordStreakCast({issuer,subject},hash,kind,day) {
      if(!streakReady)throw new Error('streak_migration_required');
      if(!eligibleStreakDay(day))throw new Error('streak_before_feature_launch');
      const result=await pool.query(`INSERT INTO streak_cast_events
          (issuer,subject,cast_hash,kind,credited_on)
        VALUES($1,$2,decode(substr($3,3),'hex'),$4,$5::date)
        ON CONFLICT(issuer,subject,cast_hash) DO NOTHING
        RETURNING credited_on::text AS day`,[issuer,subject,hash,kind,day]);
      return {recorded:result.rowCount===1};
    },
    bookmarkPreviewsReady:()=>bookmarkPreviewsReady,
    topicsReady:()=>topicsReady,
    bookmarkCollectionsReady:()=>bookmarkCollectionsReady,
    async listTopics() {
      if(!topicsReady) throw new Error('topics_not_ready');
      const result=await pool.query(`SELECT id::text,slug,sort_order,
           (SELECT count(*)::integer FROM cast_topics WHERE topic_id=topics.id) AS cast_count
         FROM topics WHERE is_active=true ORDER BY sort_order ASC,id ASC LIMIT 500`);
      return result.rows;
    },
    async assignCastTopics({fid},castHash,slugs) {
      if(!topicsReady) throw new Error('topics_not_ready');
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        // Lock this immutable cast identity across concurrent requests. Lock
        // does not depend on existing rows, so two devices cannot interleave
        // different sets of tags against one cast.
        await client.query('SELECT pg_advisory_xact_lock(hashtext($1))',[castHash]);
        const topics=await client.query(
          'SELECT id,slug FROM topics WHERE is_active=true AND slug=ANY($1::text[])',
          [slugs]);
        if(topics.rows.length!==slugs.length) {
          await client.query('ROLLBACK');return null;
        }
        const other=await client.query(
          'SELECT 1 FROM cast_topics WHERE cast_hash=decode(substr($1,3),\'hex\') AND author_fid<>$2 LIMIT 1',
          [castHash,fid]);
        if(other.rowCount) {await client.query('ROLLBACK');return null;}
        await client.query('DELETE FROM cast_topics WHERE cast_hash=decode(substr($1,3),\'hex\') AND author_fid=$2',
          [castHash,fid]);
        for(const row of topics.rows)
          await client.query(`INSERT INTO cast_topics(cast_hash,topic_id,author_fid)
             VALUES(decode(substr($1,3),'hex'),$2,$3)`,[castHash,row.id,fid]);
        await client.query('COMMIT');
        return {cast_hash:castHash,topics:slugs};
      }catch(e){await client.query('ROLLBACK');throw e;}
      finally{client.release();}
    },
    async listTopicCasts(slug,limit,offset,authorFid=null) {
      if(!topicsReady) throw new Error('topics_not_ready');
      const authorClause=authorFid===null?'':' AND ct.author_fid=$4::bigint';
      const params=authorFid===null?[slug,limit,offset]:[slug,limit,offset,authorFid];
      const result=await pool.query(`SELECT '0x'||encode(ct.cast_hash,'hex') AS cast_hash,
           ct.author_fid::text,ct.created_at
         FROM cast_topics ct INNER JOIN topics t ON t.id=ct.topic_id
         WHERE t.slug=$1 AND t.is_active=true${authorClause}
         ORDER BY ct.created_at DESC,ct.cast_hash DESC LIMIT $2 OFFSET $3`,
         params);
      return result.rows;
    },
    async listBookmarkCollections({issuer,subject}) {
      if(!bookmarkCollectionsReady) throw new Error('bookmark_collections_not_ready');
      const result=await pool.query(`SELECT c.id::text,c.name,c.revision::text,c.sort_order,
           (SELECT count(*)::integer FROM bookmark_collection_items i
            WHERE i.issuer=c.issuer AND i.subject=c.subject
              AND i.collection_id=c.id) AS item_count
         FROM bookmark_collections c
         WHERE c.issuer=$1 AND c.subject=$2
         ORDER BY c.sort_order,c.created_at,c.id LIMIT 50`,[issuer,subject]);
      return result.rows;
    },
    async putBookmarkCollection({issuer,subject},change) {
      if(!bookmarkCollectionsReady) throw new Error('bookmark_collections_not_ready');
      const fields='id::text,name,revision::text,sort_order';
      if(change.action==='create') {
        const client=await pool.connect();
        try {
          await client.query('BEGIN');
          await client.query('SELECT pg_advisory_xact_lock(hashtext($1))',
                             [issuer+':'+subject+':bookmark-collections']);
          const old=await client.query(`SELECT ${fields} FROM bookmark_collections
            WHERE issuer=$1 AND subject=$2 AND id=$3::uuid`,
            [issuer,subject,change.id]);
          if(old.rows.length) {
            await client.query('COMMIT');
            return old.rows[0].name===change.name?old.rows[0]:null;
          }
          const total=await client.query(`SELECT count(*)::integer AS n
            FROM bookmark_collections WHERE issuer=$1 AND subject=$2`,
            [issuer,subject]);
          if(total.rows[0].n>=50){await client.query('ROLLBACK');return null;}
          const result=await client.query(`INSERT INTO bookmark_collections
            (issuer,subject,id,name) VALUES($1,$2,$3::uuid,$4)
            ON CONFLICT DO NOTHING RETURNING ${fields}`,
            [issuer,subject,change.id,change.name]);
          await client.query('COMMIT');
          return result.rows[0]||null;
        }catch(e){await client.query('ROLLBACK');throw e;}
        finally{client.release();}
      }
      if(change.action==='rename') {
        try {
          const result=await pool.query(`UPDATE bookmark_collections
            SET name=$4,revision=revision+1,updated_at=now()
            WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
              AND revision=$5::bigint RETURNING ${fields}`,
            [issuer,subject,change.id,change.name,change.expected_revision]);
          return result.rows[0]||null;
        }catch(error) {
          if(error?.code==='23505')return null; // duplicate name is a conflict
          throw error;
        }
      }
      if(change.action==='delete') {
        const result=await pool.query(`DELETE FROM bookmark_collections
          WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
            AND revision=$4::bigint RETURNING id::text`,
          [issuer,subject,change.id,change.expected_revision]);
        return result.rows[0]||null;
      }
      return null;
    },
    async listBookmarkCollectionItems({issuer,subject},id) {
      if(!bookmarkCollectionsReady) throw new Error('bookmark_collections_not_ready');
      const result=await pool.query(`SELECT '0x'||encode(i.cast_hash,'hex') AS cast_hash,
           i.added_at
         FROM bookmark_collection_items i
         JOIN bookmarks b ON b.openproof_issuer=i.issuer
           AND b.openproof_subject=i.subject AND b.cast_hash=i.cast_hash
         WHERE i.issuer=$1 AND i.subject=$2 AND i.collection_id=$3::uuid
           AND b.is_deleted=false ORDER BY i.added_at DESC,i.cast_hash DESC LIMIT 500`,
         [issuer,subject,id]);
      return result.rows;
    },
    async listBookmarkMemberships({issuer,subject}) {
      if(!bookmarkCollectionsReady)throw new Error('bookmark_collections_not_ready');
      const result=await pool.query(`SELECT i.collection_id::text AS collection_id,
           '0x'||encode(i.cast_hash,'hex') AS cast_hash
         FROM bookmark_collection_items i
         JOIN bookmarks b ON b.openproof_issuer=i.issuer
           AND b.openproof_subject=i.subject AND b.cast_hash=i.cast_hash
         WHERE i.issuer=$1 AND i.subject=$2 AND b.is_deleted=false
         ORDER BY i.added_at DESC,i.cast_hash DESC LIMIT 500`,
         [issuer,subject]);
      return result.rows;
    },
    async putBookmarkCollectionItem({issuer,subject},change) {
      if(!bookmarkCollectionsReady) throw new Error('bookmark_collections_not_ready');
      const params=[issuer,subject,change.collection_id,change.cast_hash.slice(2)];
      if(change.remove) {
        await pool.query(`DELETE FROM bookmark_collection_items
          WHERE issuer=$1 AND subject=$2 AND collection_id=$3::uuid
            AND cast_hash=decode($4,'hex')`,params);
        return {collection_id:change.collection_id,cast_hash:change.cast_hash,removed:true};
      }
      const result=await pool.query(`INSERT INTO bookmark_collection_items
         (issuer,subject,collection_id,cast_hash)
         SELECT c.issuer,c.subject,c.id,b.cast_hash
         FROM bookmark_collections c JOIN bookmarks b
           ON b.openproof_issuer=c.issuer AND b.openproof_subject=c.subject
         WHERE c.issuer=$1 AND c.subject=$2 AND c.id=$3::uuid
           AND b.cast_hash=decode($4,'hex') AND b.is_deleted=false
         FOR UPDATE OF b,c
         ON CONFLICT DO NOTHING
         RETURNING collection_id::text`,params);
      if(!result.rowCount) {
        const already=await pool.query(`SELECT 1 FROM bookmark_collection_items i
          JOIN bookmarks b ON b.openproof_issuer=i.issuer
            AND b.openproof_subject=i.subject AND b.cast_hash=i.cast_hash
          WHERE i.issuer=$1 AND i.subject=$2 AND i.collection_id=$3::uuid
            AND i.cast_hash=decode($4,'hex') AND b.is_deleted=false`,params);
        if(!already.rowCount)return null;
      }
      return {collection_id:change.collection_id,cast_hash:change.cast_hash,removed:false};
    },
    cloudDevicesReady:()=>cloudDevicesReady,
    async enrollCloudDevice({issuer,subject},publicKey) {
      if(!cloudDevicesReady)throw new Error('account_devices_not_ready');
      const result=await pool.query(`INSERT INTO cloud_device_credentials(issuer,subject,public_key)
        VALUES($1,$2,$3) ON CONFLICT(issuer,subject,public_key)
        DO UPDATE SET last_used_at=now() WHERE cloud_device_credentials.revoked_at IS NULL`,[issuer,subject,publicKey]);
      if(result.rowCount!==1)throw Object.assign(new Error('device_revoked'),{status:401});
    },
    async hasCloudDeviceHistory({issuer,subject}) {
      if(!cloudDevicesReady)return false;
      const result=await pool.query(`SELECT 1 FROM cloud_device_credentials
        WHERE issuer=$1 AND subject=$2 LIMIT 1`,[issuer,subject]);
      return result.rowCount>0;
    },
    async revokeCloudDevice({issuer,subject},publicKey) {
      if(!cloudDevicesReady)throw new Error('account_devices_not_ready');
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        // Never let an unauthenticated, self-generated key mark an arbitrary
        // principal as migrated or allocate database rows. If enrollment is
        // still in flight, the receipt remains in the client's durable outbox.
        const retired=await client.query(`UPDATE cloud_device_credentials
          SET revoked_at=COALESCE(revoked_at,now())
          WHERE issuer=$1 AND subject=$2 AND public_key=$3`,
          [issuer,subject,publicKey]);
        if(retired.rowCount!==1){await client.query('ROLLBACK');return false;}
        await client.query(`DELETE FROM account_sessions WHERE issuer=$1 AND subject=$2 AND device_key=$3`,
          [issuer,subject,publicKey]);
        await client.query('COMMIT');
        return true;
      }catch(error){await client.query('ROLLBACK');throw error;}
      finally{client.release();}
    },
    async touchCloudDevice({issuer,subject},publicKey) {
      if(!cloudDevicesReady)return false;
      const result=await pool.query(`UPDATE cloud_device_credentials SET last_used_at=now()
        WHERE issuer=$1 AND subject=$2 AND public_key=$3
          AND revoked_at IS NULL AND last_used_at>now()-interval '90 days'`,[issuer,subject,publicKey]);
      return result.rowCount===1;
    },
    async createSession({issuer,subject,deviceKey,authSource='legacy'},tokenHash,csrfToken) {
      if(!sessionsReady)throw new Error('account_sessions_not_ready');
      if(deviceKey) {
        if(!cloudDevicesReady||authSource!=='device')throw new Error('account_devices_not_ready');
        // FK and row locking serialize creation against device revocation.
        const client=await pool.connect();
        try {
          await client.query('BEGIN');
          const device=await client.query(`SELECT public_key FROM cloud_device_credentials
            WHERE issuer=$1 AND subject=$2 AND public_key=$3
              AND revoked_at IS NULL AND last_used_at>now()-interval '90 days' FOR UPDATE`,[issuer,subject,deviceKey]);
          if(device.rowCount!==1)throw new Error('device_not_enrolled');
          // Insert the replacement first, transfer existing device subscriptions,
          // then retire the old cookies. A real device revoke still cascades.
          await client.query(`INSERT INTO account_sessions
            (issuer,subject,token_hash,csrf_token,expires_at,device_key,auth_source)
            VALUES ($1,$2,$3,$4,now()+interval '30 days',$5,'device')`,
            [issuer,subject,tokenHash,csrfToken,deviceKey]);
          if(versions.has(19)) await client.query(`UPDATE notification_subscriptions n SET session_hash=$4
            FROM account_sessions s WHERE n.session_hash=s.token_hash AND n.issuer=s.issuer AND n.subject=s.subject
            AND s.issuer=$1 AND s.subject=$2 AND s.device_key=$3 AND s.token_hash<>$4 AND s.expires_at>now()`,
            [issuer,subject,deviceKey,tokenHash]);
          await client.query(`DELETE FROM account_sessions
            WHERE issuer=$1 AND subject=$2 AND device_key=$3 AND token_hash<>$4`,[issuer,subject,deviceKey,tokenHash]);
          await client.query('COMMIT');
        }catch(error){await client.query('ROLLBACK');throw error;}
        finally{client.release();}
      }else if(cloudDevicesReady) {
        await pool.query(`INSERT INTO account_sessions
          (issuer,subject,token_hash,csrf_token,expires_at,auth_source)
          VALUES ($1,$2,$3,$4,now()+interval '30 days',$5)`,
          [issuer,subject,tokenHash,csrfToken,authSource]);
      }else await pool.query(`INSERT INTO account_sessions
          (issuer,subject,token_hash,csrf_token,expires_at)
          VALUES ($1,$2,$3,$4,now()+interval '30 days')`,
        [issuer,subject,tokenHash,csrfToken]);
    },
    async getSession(tokenHash) {
      if(!sessionsReady)return null;
      const result=await pool.query(cloudDevicesReady
        ?`SELECT issuer,subject,csrf_token,auth_source,device_key
          FROM account_sessions s WHERE token_hash=$1 AND expires_at>now()
            AND (device_key IS NULL OR EXISTS(SELECT 1 FROM cloud_device_credentials d
              WHERE d.issuer=s.issuer AND d.subject=s.subject AND d.public_key=s.device_key AND d.revoked_at IS NULL))`
        :`SELECT issuer,subject,csrf_token
          FROM account_sessions WHERE token_hash=$1 AND expires_at>now()`,[tokenHash]);
      return result.rows[0]||null;
    },
    async revokeSession(tokenHash,owner) {
      if(!sessionsReady)return;
      if(cloudDevicesReady&&owner?.deviceKey&&owner.authSource==='device') {
        // A concurrent cookie rotation cannot make logout miss the device.
        await this.revokeCloudDevice(owner,owner.deviceKey);
      }
      await pool.query('DELETE FROM account_sessions WHERE token_hash=$1',[tokenHash]);
    },
    async getDraft({issuer,subject},id) {
      const result=await pool.query(`SELECT ${COLUMNS.drafts}
          FROM drafts WHERE issuer=$1 AND subject=$2 AND id=$3`,
        [issuer,subject,id]);
      return normalizeRow('drafts',result.rows[0]);
    },
    // Canonical, revision-checked per-account Sticker library. The HTTP
    // handler validates pack IDs and checks verified Pro before adding one.
    async getStickerPacks({issuer,subject}) {
      if(!stickerPacksReady)throw new Error('sticker_library_unavailable');
      const result=await pool.query(`SELECT payload,revision::text
        FROM notifications WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
          AND source='genycaster' AND kind='sticker_packs'
          AND deleted_at IS NULL LIMIT 1`,
        [issuer,subject,STICKER_PACKS_ROW]);
      const row=result.rows[0];
      return {pack_ids:Array.isArray(row?.payload?.pack_ids)?row.payload.pack_ids:[],
        revision:Number(row?.revision||0)};
    },
    async putStickerPacks({issuer,subject},{pack_ids,revision}) {
      if(!stickerPacksReady)throw new Error('sticker_library_unavailable');
      const result=await pool.query(`INSERT INTO notifications
          (issuer,subject,id,source,kind,payload,occurred_at,revision)
          SELECT $1,$2,$3::uuid,'genycaster','sticker_packs',$4::jsonb,now(),1
          WHERE $5::bigint=0 OR EXISTS (
            SELECT 1 FROM notifications
             WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
               AND source='genycaster' AND kind='sticker_packs'
               AND deleted_at IS NULL)
          ON CONFLICT(issuer,subject,id) DO UPDATE SET
            payload=EXCLUDED.payload,revision=notifications.revision+1,
            updated_at=now()
          WHERE notifications.revision=$5::bigint
            AND notifications.source='genycaster'
            AND notifications.kind='sticker_packs'
            AND notifications.deleted_at IS NULL
          RETURNING payload,revision::text`,
        [issuer,subject,STICKER_PACKS_ROW,
         JSON.stringify({pack_ids}),revision]);
      const row=result.rows[0];
      return row?{pack_ids:row.payload.pack_ids,
        revision:Number(row.revision)}:null;
    },
    // GenyCaster-owned moderation preferences are private, owner-scoped,
    // revision-checked and independent from protocol Follow messages.
    async getMutedProfiles({issuer,subject}) {
      const result=await pool.query(`SELECT payload,revision::text
        FROM notifications WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
          AND source='genycaster' AND kind='muted_profiles'
          AND deleted_at IS NULL LIMIT 1`,
        [issuer,subject,MUTED_PROFILES_ROW]);
      const row=result.rows[0];
      return {muted_fids:Array.isArray(row?.payload?.muted_fids)
        ?row.payload.muted_fids:[],revision:Number(row?.revision||0)};
    },
    async putMutedProfiles({issuer,subject},{muted_fids,revision}) {
      const result=await pool.query(`INSERT INTO notifications
          (issuer,subject,id,source,kind,payload,occurred_at,revision)
          SELECT $1,$2,$3::uuid,'genycaster','muted_profiles',$4::jsonb,now(),1
          WHERE $5::bigint=0 OR EXISTS (
             SELECT 1 FROM notifications
             WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
               AND source='genycaster' AND kind='muted_profiles'
               AND deleted_at IS NULL)
          ON CONFLICT (issuer,subject,id) DO UPDATE SET
            payload=EXCLUDED.payload,updated_at=now(),
            revision=notifications.revision+1
          WHERE notifications.revision=$5::bigint
            AND notifications.source='genycaster'
            AND notifications.kind='muted_profiles'
            AND notifications.deleted_at IS NULL
          RETURNING payload,revision::text`,
        [issuer,subject,MUTED_PROFILES_ROW,
         JSON.stringify({muted_fids}),revision]);
      const row=result.rows[0];
      return row?{muted_fids:row.payload.muted_fids,
        revision:Number(row.revision)}:null;
    },
    // GenyBuzz is private app data. An absent preference means explicitly OFF.
    async getBuzzPreferences({issuer,subject}) {
      if(!buzzReady)throw new Error('buzz_unavailable');
      const result=await pool.query(
        'SELECT enabled,revision::text FROM genybuzz_preferences WHERE issuer=$1 AND subject=$2',
        [issuer,subject]);
      const row=result.rows[0];
      return {enabled:row?.enabled===true,revision:Number(row?.revision||0)};
    },
    // Resolve public profile recipients exclusively from their consented,
    // verified account keys. No FID-range inference, cross-account joins,
    // or client-controlled issuer. Zero or two matches have one response.
    async resolveBuzzTarget(fid, accountIssuer, context) {
      if(!buzzReady)throw new Error('buzz_unavailable');
      const isNative=BigInt(fid)>=4294967296n;
      const matches=await pool.query(`SELECT issuer,subject
        FROM genybuzz_preferences WHERE enabled=true AND (
          (issuer=$1 AND subject=$2)
          ${isNative?'OR (issuer=$3 AND subject=$4)':''}
        ) LIMIT 2`,
        isNative
          ?[accountIssuer,'farcaster:'+fid,'hypersnap:native-registry','hypersnap:'+fid]
          :[accountIssuer,'farcaster:'+fid]);
      if(matches.rows.length!==1)return null;
      const identity=matches.rows[0];
      const authorized=identity.issuer===accountIssuer
        && identity.subject==='farcaster:'+fid
        || isNative && identity.issuer==='hypersnap:native-registry'
           && identity.subject==='hypersnap:'+fid;
      return authorized?{issuer:identity.issuer,subject:identity.subject,context}:null;
    },
    async putBuzzPreferences({issuer,subject},{enabled,revision}) {
      if(!buzzReady)throw new Error('buzz_unavailable');
      const result=await pool.query(`INSERT INTO genybuzz_preferences
        (issuer,subject,enabled,revision) SELECT $1,$2,$3,1
        WHERE $4::bigint=0 OR EXISTS (
          SELECT 1 FROM genybuzz_preferences WHERE issuer=$1 AND subject=$2)
        ON CONFLICT (issuer,subject) DO UPDATE SET
          enabled=EXCLUDED.enabled,revision=genybuzz_preferences.revision+1,
          updated_at=now()
        WHERE genybuzz_preferences.revision=$4::bigint
        RETURNING enabled,revision::text`,
        [issuer,subject,enabled,revision]);
      const row=result.rows[0];
      return row?{enabled:row.enabled===true,revision:Number(row.revision)}:null;
    },
    async sendBuzz(sender,recipient) {
      if(!buzzReady)throw new Error('buzz_unavailable');
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        // Acquire locks in canonical order. Both directions and concurrent
        // recipients share the same recipient/sender budgets without deadlocks.
        const keys=[
          sender.issuer+'|'+sender.subject,
          recipient.issuer+'|'+recipient.subject
        ].sort();
        for(const key of [...new Set(keys)])
          await client.query('SELECT pg_advisory_xact_lock(hashtext($1),hashtext($2))',
            ['genybuzz',key]);
        const consent=await client.query(
          'SELECT enabled FROM genybuzz_preferences WHERE issuer=$1 AND subject=$2',
          [recipient.issuer,recipient.subject]);
        if(consent.rows[0]?.enabled!==true) {
          await client.query('ROLLBACK');
          return {status:'not_available'};
        }
        // Respect the recipient's private Do Not Disturb status even when
        // the profile note is not public. No notification bypass is allowed.
        const status=await client.query(`SELECT payload->>'mood' AS mood
          FROM notifications WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
            AND source='genycaster' AND kind='profile_status'
            AND deleted_at IS NULL LIMIT 1`,
          [recipient.issuer,recipient.subject,PROFILE_STATUS_ROW]);
        if(status.rows[0]?.mood==='dnd') {
          await client.query('ROLLBACK');
          return {status:'not_available'};
        }
        // App-owned mutes deny Buzz in both directions, regardless of the
        // transport used to render the sending entry point.
        const preferences=await client.query(`SELECT issuer,subject,payload
          FROM notifications WHERE id=$5::uuid
            AND source='genycaster' AND kind='muted_profiles'
            AND deleted_at IS NULL AND
            ((issuer=$1 AND subject=$2) OR (issuer=$3 AND subject=$4))`,
          [sender.issuer,sender.subject,recipient.issuer,recipient.subject,
           MUTED_PROFILES_ROW]);
        const senderFid=String(sender.fid);
        const targetFid=recipient.subject.split(':')[1];
        if(preferences.rows.some(row=>{
          const other=row.issuer===sender.issuer && row.subject===sender.subject
            ?targetFid:senderFid;
          return Array.isArray(row.payload?.muted_fids)
            && row.payload.muted_fids.includes(other);
        })) {
          await client.query('ROLLBACK');
          return {status:'not_available'};
        }
        const limits=await client.query(`SELECT
          (SELECT COUNT(*)::int FROM genybuzz_events
           WHERE sender_issuer=$1 AND sender_subject=$2
             AND recipient_issuer=$3 AND recipient_subject=$4
             AND created_at>now()-interval '6 hours') AS pair_count,
          (SELECT COUNT(*)::int FROM genybuzz_events
           WHERE sender_issuer=$1 AND sender_subject=$2
             AND created_at>now()-interval '1 hour') AS sender_count,
          (SELECT COUNT(*)::int FROM genybuzz_events
           WHERE recipient_issuer=$3 AND recipient_subject=$4
             AND created_at>now()-interval '1 hour') AS recipient_count,
          (SELECT COUNT(*)::int FROM genybuzz_events
           WHERE sender_issuer=$1 AND sender_subject=$2
             AND created_at>now()-interval '24 hours') AS sender_day_count,
          (SELECT COUNT(*)::int FROM genybuzz_events
           WHERE recipient_issuer=$3 AND recipient_subject=$4
             AND created_at>now()-interval '24 hours') AS recipient_day_count`,
          [sender.issuer,sender.subject,recipient.issuer,recipient.subject]);
        const limit=limits.rows[0]||{};
        // Transactional per-identity and per-recipient budgets also protect
        // opted-in people against a caller using multiple verified accounts.
        if(Number(limit.pair_count)>=1 || Number(limit.sender_count)>=4
           || Number(limit.recipient_count)>=4
           || Number(limit.sender_day_count)>=12
           || Number(limit.recipient_day_count)>=12) {
          await client.query('ROLLBACK');
          return {status:'rate_limited'};
        }
        const id=randomUUID();
        await client.query(`INSERT INTO genybuzz_events
          (id,sender_issuer,sender_subject,recipient_issuer,
           recipient_subject,context)
          VALUES($1::uuid,$2,$3,$4,$5,$6)`,
          [id,sender.issuer,sender.subject,recipient.issuer,recipient.subject,
           recipient.context]);
        // Only a server-accepted Buzz can enter the push ledger. Keep the
        // canonical event and its outbox atomic; no public event injection.
        if(versions.has(19)) await client.query(`WITH event AS (
            INSERT INTO notification_events(issuer,subject,event_id,kind,occurred_at,target_kind,target_id)
            SELECT $1,$2,$3,'buzz',now(),'inbox',''
            WHERE EXISTS(SELECT 1 FROM notification_subscriptions n JOIN account_sessions s
              ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
              WHERE n.issuer=$1 AND n.subject=$2 AND 'buzz'=ANY(n.kinds) AND s.expires_at>now())
            ON CONFLICT DO NOTHING RETURNING issuer,subject,event_id
          ) INSERT INTO notification_deliveries(subscription_id,issuer,subject,event_id)
          SELECT n.id,e.issuer,e.subject,e.event_id FROM event e JOIN notification_subscriptions n
            ON n.issuer=e.issuer AND n.subject=e.subject
          JOIN account_sessions s ON s.token_hash=n.session_hash AND s.issuer=n.issuer AND s.subject=n.subject
          WHERE 'buzz'=ANY(n.kinds) AND s.expires_at>now() ON CONFLICT DO NOTHING`,
          [recipient.issuer,recipient.subject,'buzz:'+id]);
        await client.query('COMMIT');
        return {status:'sent',id};
      }catch(error) {
        try{await client.query('ROLLBACK');}catch{}
        throw error;
      }finally{client.release();}
    },
    async listBuzzInbox({issuer,subject}) {
      if(!buzzReady)throw new Error('buzz_unavailable');
      await pruneExpiredBuzz();
      // Disabled users receive nothing, including delayed inbox polling.
      const consent=await pool.query(
        'SELECT enabled FROM genybuzz_preferences WHERE issuer=$1 AND subject=$2',
        [issuer,subject]);
      if(consent.rows[0]?.enabled!==true)return [];
      const mood=await pool.query(`SELECT payload->>'mood' AS mood
        FROM notifications WHERE issuer=$1 AND subject=$2 AND id=$3::uuid
          AND source='genycaster' AND kind='profile_status'
          AND deleted_at IS NULL LIMIT 1`,[issuer,subject,PROFILE_STATUS_ROW]);
      if(mood.rows[0]?.mood==='dnd')return [];
      const result=await pool.query(`SELECT id::text,sender_subject,context,
          created_at FROM genybuzz_events
        WHERE recipient_issuer=$1 AND recipient_subject=$2
          AND seen_at IS NULL AND expires_at>now()
        ORDER BY created_at ASC LIMIT 20`,[issuer,subject]);
      return result.rows.map(row=>({
        id:row.id,sender_fid:String(row.sender_subject.split(':')[1]),
        sender_kind:String(row.sender_subject.split(':')[0]),
        context:row.context,created_at:row.created_at
      }));
    },
    async ackBuzz({issuer,subject},id) {
      if(!buzzReady)throw new Error('buzz_unavailable');
      await pool.query(`UPDATE genybuzz_events SET seen_at=now()
        WHERE id=$1::uuid AND recipient_issuer=$2 AND recipient_subject=$3
          AND seen_at IS NULL AND expires_at>now()`,
        [id,issuer,subject]);
    },
    async getNotificationSeen({issuer,subject}) {
      const result=await pool.query(`SELECT
          (EXTRACT(EPOCH FROM read_at)*1000)::bigint::text AS seen_at_ms
          FROM notifications
          WHERE issuer=$1 AND subject=$2 AND id=$3 AND source='genycaster'
            AND kind='seen_watermark'`,
        [issuer,subject,NOTIFICATION_SEEN_ROW]);
      return result.rows[0]?.seen_at_ms||'0';
    },
    async putNotificationSeen({issuer,subject},milliseconds) {
      // Monotonic under simultaneous writes from two devices: older requests
      // cannot mark notifications unread again or overwrite a newer watermark.
      const result=await pool.query(`INSERT INTO notifications
          (issuer,subject,id,source,kind,payload,occurred_at,read_at)
          VALUES ($1,$2,$3,'genycaster','seen_watermark','{}'::jsonb,
              'epoch'::timestamptz,to_timestamp($4::double precision/1000))
          ON CONFLICT (issuer,subject,id) DO UPDATE SET
            source='genycaster',kind='seen_watermark',
            read_at=GREATEST(COALESCE(notifications.read_at,'epoch'::timestamptz),
                             EXCLUDED.read_at),
            revision=notifications.revision+1,updated_at=now()
          RETURNING (EXTRACT(EPOCH FROM read_at)*1000)::bigint::text AS seen_at_ms`,
        [issuer,subject,NOTIFICATION_SEEN_ROW,milliseconds]);
      return result.rows[0].seen_at_ms;
    },
    async getProfileExtras({issuer,subject}) {
      const extra=secondaryCategoriesReady
        ? 'secondary_categories' : "'[]'::jsonb AS secondary_categories";
      const roleField=multipleRolesReady
        ? 'roles' : "CASE WHEN profession='' THEN '[]'::jsonb ELSE jsonb_build_array(profession) END AS roles";
      const result=await pool.query(`SELECT category,profession,links,publicly_visible,
          revision,updated_at,${extra},${roleField} FROM profile_extras WHERE issuer=$1 AND subject=$2`,
        [issuer,subject]);
      const record=result.rows[0];
      return record ? {...record,revision:Number(record.revision)} : null;
    },
    async putProfileExtras({issuer,subject},item) {
      // Before the additive migration, legacy edits remain available. Never
      // acknowledge a secondary selection without persisting it.
      const secondary=item.secondary_categories || [];
      const roles=item.roles || (item.profession?[item.profession]:[]);
      if(!multipleRolesReady && roles.length>1)
        throw new Error('profile_multiple_roles_migration_required');
      if (!secondaryCategoriesReady && secondary.length)
        throw new Error('profile_secondary_categories_migration_required');
      const extra=secondaryCategoriesReady ? ',secondary_categories' : '';
      const argument=secondaryCategoriesReady ? ',$7::jsonb' : '';
      const update=secondaryCategoriesReady
        ? ',secondary_categories=EXCLUDED.secondary_categories' : '';
      const roleColumn=multipleRolesReady ? ',roles' : '';
      const roleArgument=multipleRolesReady ? ',$8::jsonb' : '';
      const roleUpdate=multipleRolesReady ? ',roles=EXCLUDED.roles' : '';
      const visibilityArgument='$'+(7+Number(secondaryCategoriesReady)
        +Number(multipleRolesReady));
      const roleReturning=multipleRolesReady
        ? 'roles' : "CASE WHEN profession='' THEN '[]'::jsonb ELSE jsonb_build_array(profession) END AS roles";
      const returning=secondaryCategoriesReady
        ? 'secondary_categories' : "'[]'::jsonb AS secondary_categories";
      const result=await pool.query(`INSERT INTO profile_extras
          (issuer,subject,category,profession,links,publicly_visible,revision${extra}${roleColumn})
        SELECT $1,$2,$3,$4,$5::jsonb,${visibilityArgument}::boolean,1${argument}${roleArgument}
        WHERE $6::bigint=0 OR EXISTS (
          SELECT 1 FROM profile_extras WHERE issuer=$1 AND subject=$2
            AND revision=$6
        )
        ON CONFLICT (issuer,subject) DO UPDATE SET
          category=EXCLUDED.category,profession=EXCLUDED.profession,
          links=EXCLUDED.links,publicly_visible=EXCLUDED.publicly_visible${update}${roleUpdate},
          revision=profile_extras.revision+1,updated_at=now()
        WHERE profile_extras.revision=$6
        RETURNING category,profession,links,publicly_visible,revision,updated_at,${returning},${roleReturning}`,
        [issuer,subject,item.category,item.profession,JSON.stringify(item.links),
         item.revision,...(secondaryCategoriesReady?[JSON.stringify(secondary)]:[]),
         ...(multipleRolesReady?[JSON.stringify(roles)]:[]),item.publicly_visible===true]);
      const record=result.rows[0];
      return record ? {...record,revision:Number(record.revision)} : null;
    },
    async listUpdates() {
      const result=await pool.query('SELECT release_id,title,description,changes,published_at FROM app_updates WHERE visible=true ORDER BY published_at DESC LIMIT 100');
      return result.rows;
    },
    async list(entity,{issuer,subject}) {
      const columns=COLUMNS[entity];
      if (!columns) throw new Error('unsupported_table');
      const result=await pool.query(
        'SELECT '+columns+' FROM '+entity+' WHERE '+(
          entity==='bookmarks'?'openproof_issuer=$1 AND openproof_subject=$2':'issuer=$1 AND subject=$2'
        )+(entity==='notifications'
          ? " AND NOT (source='genycaster' AND kind IN ('seen_watermark','profile_status','streak_preferences','muted_profiles','sticker_packs'))" : '')
          +' ORDER BY '+(entity==='bookmarks'?'changed_at DESC':'updated_at DESC')+' LIMIT 500',
        [issuer,subject]);
      return result.rows.map(row=>normalizeRow(entity,row));
    },
    async listBookmarkChanges({issuer,subject},cursor) {
      const extra=bookmarkPreviewsReady
        ? ',priority,preview' : '';
      const result=await pool.query(`SELECT sequence,
            '0x'||encode(cast_hash,'hex') AS cast_hash,is_deleted,changed_at`+
            extra+`
          FROM bookmark_changes
          WHERE openproof_issuer=$1 AND openproof_subject=$2
            AND sequence>$3::bigint
          ORDER BY sequence ASC LIMIT 200`,
        [issuer,subject,cursor]);
      return result.rows;
    },
    async listBookmarkSnapshot({issuer,subject}) {
      const extra=bookmarkPreviewsReady
        ? ',priority,preview' : '';
      const rows=await pool.query(`SELECT
        '0x'||encode(cast_hash,'hex') AS cast_hash,
        is_deleted,changed_seq,changed_at`+extra+`
        FROM bookmarks WHERE openproof_issuer=$1 AND openproof_subject=$2
        ORDER BY changed_seq DESC LIMIT 500`,[issuer,subject]);
      return rows.rows;
    },
    async refreshConnections({issuer,subject},values) {
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        for (const value of values) {
          await client.query(`INSERT INTO connections
            (issuer,subject,provider,display_name,preferred_username,provider_profile_url,last_confirmed_at)
            VALUES ($1,$2,$3,NULLIF($4,''),NULLIF($5,''),$6,now())
            ON CONFLICT (issuer,subject,provider) DO UPDATE SET
              display_name=EXCLUDED.display_name,
              preferred_username=EXCLUDED.preferred_username,
              provider_profile_url=EXCLUDED.provider_profile_url,
              last_confirmed_at=now(),updated_at=now()`,
            [issuer,subject,value.provider,value.display_name,value.preferred_username,
             value.provider_profile_url]);
        }
        // The upstream request already succeeded and this is the complete
        // verified provider set. Retire revoked links; preserve user-entered
        // URLs, but never continue labeling their provider as verified.
        await client.query(`UPDATE connections
             SET last_confirmed_at=NULL,updated_at=now()
             WHERE issuer=$1 AND subject=$2 AND last_confirmed_at IS NOT NULL
               AND NOT (provider = ANY($3::text[]))`,
          [issuer,subject,values.map(value=>value.provider)]);
        await client.query('COMMIT');
      } catch(e){await client.query('ROLLBACK');throw e;}
      finally {client.release();}
    },
    async importConnectionLabels({issuer,subject},values) {
      // The account holder may carry public-facing labels across devices.
      // This is NOT an OpenProof verification or an authorization source:
      // last_confirmed_at always stays NULL for newly imported rows.
      const client=await pool.connect();
      try {
        await client.query('BEGIN');
        for(const row of values) {
          await client.query(`INSERT INTO connections
            (issuer,subject,provider,display_name,preferred_username,
             provider_profile_url,manual_profile_url)
            VALUES($1,$2,$3,NULLIF($4,''),NULLIF($5,''),$6,NULLIF($7,''))
            ON CONFLICT (issuer,subject,provider) DO UPDATE SET
              display_name=CASE WHEN connections.last_confirmed_at IS NULL
                THEN COALESCE(EXCLUDED.display_name,connections.display_name)
                ELSE connections.display_name END,
              preferred_username=CASE WHEN connections.last_confirmed_at IS NULL
                THEN COALESCE(EXCLUDED.preferred_username,connections.preferred_username)
                ELSE connections.preferred_username END,
              provider_profile_url=CASE WHEN connections.last_confirmed_at IS NULL
                THEN COALESCE(EXCLUDED.provider_profile_url,connections.provider_profile_url)
                ELSE connections.provider_profile_url END,
              manual_profile_url=COALESCE(EXCLUDED.manual_profile_url,
                                          connections.manual_profile_url),
              updated_at=now()`,
            [issuer,subject,row.provider,row.display_name,
             row.preferred_username,row.provider_profile_url,
             row.manual_profile_url||'']);
        }
        await client.query('COMMIT');
      }catch(error){await client.query('ROLLBACK');throw error;}
      finally{client.release();}
    },
    async put(entity,{issuer,subject},item) {
      if (entity==='connections') {
        const result=await pool.query(`INSERT INTO connections
          (issuer,subject,provider,manual_profile_url,publicly_visible)
          VALUES($1,$2,$3,$4,$5)
          ON CONFLICT(issuer,subject,provider) DO UPDATE SET
            manual_profile_url=EXCLUDED.manual_profile_url,
            publicly_visible=EXCLUDED.publicly_visible,updated_at=now()
          RETURNING ${COLUMNS.connections}`,
          [issuer,subject,item.provider,item.manual_profile_url,item.publicly_visible]);
        return result.rows[0]||null;
      }
      if (entity==='bookmarks') {
        const client=await pool.connect();
        try {
          await client.query('BEGIN');
          const mutationId=item.mutation_id||randomUUID();
          const change=bookmarkPreviewsReady
            ? await client.query(`INSERT INTO bookmark_changes
              (openproof_issuer,openproof_subject,mutation_id,cast_hash,
               is_deleted,priority,preview)
              VALUES($1,$2,$3,decode($4,'hex'),$5,$6,$7::jsonb)
              ON CONFLICT (openproof_issuer,openproof_subject,mutation_id) DO NOTHING
              RETURNING sequence`,
              [issuer,subject,mutationId,item.cast_hash.slice(2),item.is_deleted,
               item.priority,item.preview === null ? null : JSON.stringify(item.preview)])
            : await client.query(`INSERT INTO bookmark_changes
              (openproof_issuer,openproof_subject,mutation_id,cast_hash,is_deleted)
              VALUES($1,$2,$3,decode($4,'hex'),$5)
              ON CONFLICT (openproof_issuer,openproof_subject,mutation_id) DO NOTHING
              RETURNING sequence`,
              [issuer,subject,mutationId,item.cast_hash.slice(2),item.is_deleted]);
          if (change.rowCount === 0) {
            const previous=await client.query(`SELECT
                '0x'||encode(cast_hash,'hex') AS cast_hash,is_deleted
              FROM bookmark_changes
              WHERE openproof_issuer=$1 AND openproof_subject=$2 AND mutation_id=$3`,
              [issuer,subject,mutationId]);
            await client.query('COMMIT');
            const original=previous.rows[0];
            // A retried idempotency key must never rewrite a newer change,
            // nor may it be reused for a different bookmarked cast.
            if (!original || original.cast_hash!==item.cast_hash
                || original.is_deleted!==item.is_deleted) return null;
            const current=await pool.query(`SELECT
                '0x'||encode(cast_hash,'hex') AS cast_hash,
                is_deleted,changed_seq,changed_at
              FROM bookmarks WHERE openproof_issuer=$1 AND openproof_subject=$2
                AND cast_hash=decode($3,'hex')`,
              [issuer,subject,item.cast_hash.slice(2)]);
            return current.rows[0]||null;
          }
          const result=bookmarkPreviewsReady
            ? await client.query(`INSERT INTO bookmarks
              (openproof_issuer,openproof_subject,cast_hash,is_deleted,changed_seq,
               priority,preview)
              VALUES($1,$2,decode($3,'hex'),$4,$5,$6,$7::jsonb)
              ON CONFLICT(openproof_issuer,openproof_subject,cast_hash) DO UPDATE
                SET is_deleted=EXCLUDED.is_deleted,changed_seq=EXCLUDED.changed_seq,
                    priority=EXCLUDED.priority,
                    preview=COALESCE(EXCLUDED.preview,bookmarks.preview),
                    changed_at=now()
              RETURNING encode(cast_hash,'hex') AS cast_hash,
                is_deleted,changed_seq,changed_at,priority,preview`,
              [issuer,subject,item.cast_hash.slice(2),item.is_deleted,
               change.rows[0].sequence,item.priority,item.preview === null ? null : JSON.stringify(item.preview)])
            : await client.query(`INSERT INTO bookmarks
              (openproof_issuer,openproof_subject,cast_hash,is_deleted,changed_seq)
              VALUES ($1,$2,decode($3,'hex'),$4,$5)
              ON CONFLICT(openproof_issuer,openproof_subject,cast_hash) DO UPDATE
                SET is_deleted=EXCLUDED.is_deleted,changed_seq=EXCLUDED.changed_seq,
                    changed_at=now()
              RETURNING encode(cast_hash,'hex') AS cast_hash,is_deleted,changed_seq,changed_at`,
              [issuer,subject,item.cast_hash.slice(2),item.is_deleted,
               change.rows[0].sequence]);
          await client.query('COMMIT');
          return {...result.rows[0],cast_hash:item.cast_hash};
        }catch(e){await client.query('ROLLBACK');throw e;}
        finally{client.release();}
      }
      const revision=Number.isSafeInteger(item.revision) && item.revision>=0?item.revision:0;
      if (entity==='drafts') {
        // Deletions are versioned tombstones. A stale device cannot resurrect
        // a published or discarded draft without first observing its revision.
        const result=await pool.query(`INSERT INTO drafts
          (issuer,subject,id,kind,title,content,deleted_at)
          SELECT $1,$2,$3,$4,$5,$6::jsonb,
            CASE WHEN $8::boolean THEN now() ELSE NULL END
          WHERE $7::bigint=0 OR EXISTS (
            SELECT 1 FROM drafts WHERE issuer=$1 AND subject=$2
              AND id=$3 AND revision=$7
          )
          ON CONFLICT(issuer,subject,id) DO UPDATE SET
            kind=EXCLUDED.kind,title=EXCLUDED.title,content=EXCLUDED.content,
            deleted_at=EXCLUDED.deleted_at,
            revision=drafts.revision+1,updated_at=now()
          WHERE drafts.revision=$7
          RETURNING ${COLUMNS.drafts}`,
          [issuer,subject,item.id,item.kind,item.title,JSON.stringify(item.content),
           revision,item.is_deleted===true]);
        return normalizeRow('drafts',result.rows[0]);
      }
      if (entity==='tasks') {
        const result=await pool.query(`INSERT INTO tasks
          (issuer,subject,id,kind,schedule_at,timezone,payload,state,idempotency_key)
          SELECT $1,$2,$3,$4,$5,$6,$7::jsonb,$8,$9
          WHERE $10::bigint=0 OR EXISTS (
            SELECT 1 FROM tasks WHERE issuer=$1 AND subject=$2
              AND id=$3 AND revision=$10
          )
          ON CONFLICT(issuer,subject,id) DO UPDATE SET
            kind=EXCLUDED.kind,schedule_at=EXCLUDED.schedule_at,
            timezone=EXCLUDED.timezone,payload=EXCLUDED.payload,state=EXCLUDED.state,
            revision=tasks.revision+1,updated_at=now()
          WHERE tasks.revision=$10 AND tasks.state IN ('draft','scheduled','cancelled')
          RETURNING ${COLUMNS.tasks}`,
          [issuer,subject,item.id,item.kind,item.schedule_at,item.timezone,
           JSON.stringify(item.payload),item.state,item.idempotency_key,revision]);
        return normalizeRow('tasks',result.rows[0]);
      }
      if (entity==='notifications') {
        const result=await pool.query(`INSERT INTO notifications
          (issuer,subject,id,source,kind,payload,occurred_at,read_at)
          SELECT $1,$2,$3,$4,$5,$6::jsonb,$7,$8
          WHERE $9::bigint=0 OR EXISTS (
            SELECT 1 FROM notifications WHERE issuer=$1 AND subject=$2
              AND id=$3 AND revision=$9
          )
          ON CONFLICT(issuer,subject,id) DO UPDATE SET
            read_at=EXCLUDED.read_at,revision=notifications.revision+1,updated_at=now()
          WHERE notifications.revision=$9
          RETURNING ${COLUMNS.notifications}`,
          [issuer,subject,item.id,item.source,item.kind,JSON.stringify(item.payload),
           item.occurred_at,item.read_at,revision]);
        return normalizeRow('notifications',result.rows[0]);
      }
      throw new Error('unsupported_table');
    }
  };
}
