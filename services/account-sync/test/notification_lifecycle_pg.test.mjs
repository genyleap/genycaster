import test from 'node:test';
import assert from 'node:assert/strict';
import {exerciseNotificationLifecycle} from './notification_lifecycle_fixture.mjs';
const qa=process.env.GENYCASTER_QA_DATABASE_URL;
test('real PostgreSQL: session rotation, opt-out, stale events and GenyBuzz transaction',{skip:!qa},async()=>{
    const url=new URL(qa);assert.equal(url.pathname,'/genycaster_qa');
    assert.ok(['127.0.0.1','localhost','[::1]'].includes(url.hostname));
    const pg=await import('pg');const pool=new pg.default.Pool({connectionString:qa});
    try{await exerciseNotificationLifecycle(pool);await exerciseNotificationLifecycle(pool,'hypersnap');}finally{await pool.end();}
});
