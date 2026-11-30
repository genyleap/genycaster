import test from 'node:test';
import assert from 'node:assert/strict';
import {createNotificationAdmission} from '../notification_admission.mjs';

test('admission bounds in-flight work and releases exactly once',()=>{
    const gate=createNotificationAdmission({maxInFlight:2});
    const a=gate.acquire('a'),b=gate.acquire('b');
    assert.ok(a&&b);assert.equal(gate.acquire('c'),null);
    a();a();const c=gate.acquire('c');assert.ok(c);
    assert.equal(gate.acquire('d'),null);b();c();
});
test('per-key and aggregate budgets refill independently',()=>{
    let t=0;
    const gate=createNotificationAdmission({now:()=>t,burst:3,perSecond:1,keyBurst:2,keyPerSecond:1});
    gate.acquire('a')();gate.acquire('a')();
    assert.equal(gate.acquire('a'),null);gate.acquire('b')();
    assert.equal(gate.acquire('c'),null);
    t=1000;assert.ok(gate.acquire('a'));assert.equal(gate.acquire('b'),null);
});
test('random keys cannot evict active buckets or grow the table indefinitely',()=>{
    let t=0;
    const gate=createNotificationAdmission({now:()=>t,maxKeys:2,keyBurst:1,keyPerSecond:0.01});
    gate.acquire('a')();gate.acquire('b')();
    assert.equal(gate.acquire('c'),null);assert.equal(gate.acquire('a'),null);
    t=101000;assert.ok(gate.acquire('c'));
});

test('proof cooldown cannot be bypassed by the idle-bucket sweep',()=>{
    let t=0;
    const gate=createNotificationAdmission({now:()=>t,keyBurst:2,keyPerSecond:1/90});
    gate.acquire('a')();gate.acquire('a')();
    t=61000;assert.equal(gate.acquire('a'),null);
    t=91000;assert.ok(gate.acquire('a'));
});
