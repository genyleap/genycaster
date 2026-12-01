// Opt-in configuration shared by the API and standalone worker. No secrets
// are read from public deployment configuration or command-line arguments.
import {readFile,stat} from 'node:fs/promises';
import {createNotificationRuntime} from './notification_worker.mjs';
import {createIndexedNotificationSource} from './notification_ingestion.mjs';

export async function loadNotificationConfiguration(path,accountStore,deployment) {
    if(!path)return null;
    const metadata=await stat(path);
    if(!metadata.isFile()||metadata.size>65536||(metadata.mode&0o077)!==0)
        throw Error('notification_config_permissions');
    const config=JSON.parse(await readFile(path,'utf8'));
    if(config.version!==1||typeof config.encryptionKey!=='string'||!/^[0-9a-f]{64}$/.test(config.encryptionKey)
        ||!Array.isArray(config.sources)||!Array.isArray(config.enrollment))
        throw Error('invalid_notification_config');
    const runtime=createNotificationRuntime(accountStore,{encryptionKey:Buffer.from(config.encryptionKey,'hex'),transports:config.transports});
    const names=new Set(), primaryNetworks=new Set();
    const sources=config.sources.map(source=>{
        const provider=source.provider??null;
        const name=source.network+':'+(provider??'legacy');
        if(!['farcaster','hypersnap'].includes(source.network)||names.has(name)||
            (provider!==null&&(!runtime.store.sourceReady||!['farcaster','hypersnap'].includes(provider)))||
            (source.network==='hypersnap'&&provider==='farcaster'))throw Error('invalid_notification_source');
        if([...names].some(n=>n.startsWith(source.network+':')&&(n.endsWith(':legacy')||provider===null)))
            throw Error('mixed_legacy_notification_source');
        names.add(name);
        const primary=!primaryNetworks.has(source.network);
        primaryNetworks.add(source.network);
        return createIndexedNotificationSource({network:source.network,
            issuer:source.network==='farcaster'?deployment.openProofIssuer:'hypersnap:native-registry',
            origin:source.origin,provider,primary,apiKey:source.apiKey??''});
    });
    if(new Set(config.enrollment).size!==config.enrollment.length||config.enrollment.some(t=>!['fcm','webpush','linux-session','apns','wns'].includes(t)||!runtime.transports.includes(t)))
        throw Error('invalid_notification_enrollment');
    const enabled=Object.freeze([...config.enrollment]);
    // Limit a first device trial to explicitly selected, authenticated
    // principals. Omitted means unrestricted enrollment; [] means nobody.
    const pilot=config.enrollmentPrincipals;
    if(pilot!==undefined&&(!Array.isArray(pilot)||pilot.length>1000||
        new Set(pilot).size!==pilot.length||pilot.some(p=>typeof p!=='string'||
            !/^(farcaster|hypersnap):[1-9][0-9]{0,19}$/.test(p)||
            BigInt(p.split(':')[1])>18446744073709551615n)))
        throw Error('invalid_notification_enrollment_principals');
    const subjects=pilot===undefined?null:new Set(pilot);
    // A transport can graduate from the principal pilot independently.
    // Authentication, device ownership and endpoint proof remain mandatory.
    const publicTransports=config.publicEnrollmentTransports??[];
    if(!Array.isArray(publicTransports)||new Set(publicTransports).size!==publicTransports.length||
        publicTransports.some(t=>!enabled.includes(t)))
        throw Error('invalid_public_notification_enrollment');
    const publicEnrollment=new Set(publicTransports);
    const canEnroll=(owner,transport)=>subjects===null||subjects.has(owner.subject)||publicEnrollment.has(transport);
    // Enrollment can remain disabled while testing transport credentials.
    return {runtime,sources,api:Object.freeze({store:runtime.store,canEnroll,
        sourcesFor:owner=>sources.filter(s=>s.provider&&owner.issuer===s.issuer&&owner.subject.startsWith(s.network+':')).map(s=>s.provider),
        validateEndpoint:(transport,endpoint)=>enabled.includes(transport)&&runtime.validateEndpoint(transport,endpoint),
        sendProof:async(transport,endpoint,wake)=>{
            if(!enabled.includes(transport))return 'terminal';
            return runtime.senders[transport](endpoint,wake,{signal:AbortSignal.timeout(12000)});
        },
        transports:enabled,webPushPublicKey:enabled.includes('webpush')?runtime.webPushPublicKey:null})};
}
