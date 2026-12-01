import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {createECDH} from 'node:crypto';
import {loadNotificationConfiguration} from '../notification_config.mjs';

test('desktop pilot config limits enrollment to exact network and uint64 subject',async()=>{
    const dir=await mkdtemp(join(tmpdir(),'genycaster-push-config-'));
    const path=join(dir,'config.json');
    const store={createNotificationDelivery:key=>{assert.equal(key.length,32);return {};}};
    const config={version:1,encryptionKey:'ab'.repeat(32),
        transports:{'linux-session':{}},sources:[],enrollment:['linux-session']};
    const load=async(patch)=>{
        await writeFile(path,JSON.stringify({...config,...patch}),{mode:0o600});
        return loadNotificationConfiguration(path,store,{openProofIssuer:'https://identity.test'});
    };
    try{
        const pilot=await load({enrollmentPrincipals:['farcaster:42','hypersnap:18446744073709551615']});
        assert.equal(pilot.api.canEnroll({subject:'farcaster:42'}),true);
        assert.equal(pilot.api.canEnroll({subject:'hypersnap:42'}),false);
        assert.equal(pilot.api.canEnroll({subject:'hypersnap:18446744073709551615'}),true);
        assert.equal((await load({enrollmentPrincipals:[]})).api.canEnroll({subject:'farcaster:42'}),false);
        assert.equal((await load({})).api.canEnroll({subject:'farcaster:42'}),true);
        const ec=createECDH('prime256v1');ec.generateKeys();
        const webpush={subject:'mailto:push@example.test',publicKey:ec.getPublicKey().toString('base64url'),
            privateKey:Buffer.concat([Buffer.alloc(32-ec.getPrivateKey().length),ec.getPrivateKey()]).toString('base64url')};
        const phased=await load({transports:{'linux-session':{},webpush},enrollment:['linux-session','webpush'],
            enrollmentPrincipals:['farcaster:42'],publicEnrollmentTransports:['webpush']});
        assert.equal(phased.api.canEnroll({subject:'hypersnap:77'},'webpush'),true);
        assert.equal(phased.api.canEnroll({subject:'hypersnap:77'},'linux-session'),false);
        assert.equal(phased.api.canEnroll({subject:'farcaster:42'},'linux-session'),true);
        await assert.rejects(load({publicEnrollmentTransports:['webpush']}),/invalid_public_notification_enrollment/);
        for(const bad of [null,'farcaster:42',['farcaster:042'],['farcaster:18446744073709551616'],
            ['farcaster:42','farcaster:42'],['other:42']])
            await assert.rejects(load({enrollmentPrincipals:bad}),/invalid_notification_enrollment_principals/);
    }finally{await rm(dir,{recursive:true,force:true});}
});
