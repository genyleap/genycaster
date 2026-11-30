// Run as a separate service, not a child of the Qt application or API request.
import {createPgStore} from './pg_store.mjs';
import {serverDeployment} from '../deployment_config.mjs';
import {loadNotificationConfiguration} from './notification_config.mjs';
import {runNotificationWorker} from './notification_worker.mjs';
import {runNotificationIngestion} from './notification_ingestion.mjs';

async function main() {
    const database=process.env.GENYCASTER_DATABASE_URL;
    const configPath=process.env.GENYCASTER_PUSH_CONFIG_FILE;
    if(!database||!configPath)throw Error('notification_worker_configuration_required');
    const account=await createPgStore(database);
    const controller=new AbortController();
    const stop=()=>controller.abort();
    process.once('SIGTERM',stop);process.once('SIGINT',stop);
    try {
        const config=await loadNotificationConfiguration(configPath,account,serverDeployment());
        // Counters only: no endpoints, FIDs, private keys or provider messages.
        let processed=0,events=0,errors=0;
        const onMetric=m=>{processed+=m.processed||0;events+=m.events||0;if(m.error)errors++;};
        const timer=setInterval(()=>{
            console.info(JSON.stringify({component:'notification-worker',processed,events,errors}));
            processed=events=errors=0;
        },60000);
        timer.unref();
        try {
            await Promise.all([
                runNotificationWorker(config.runtime,{signal:controller.signal,onMetric}),
                runNotificationIngestion(config.runtime.store,config.sources,{signal:controller.signal,onMetric})
            ]);
        }finally{controller.abort();clearInterval(timer);}
    }finally{process.removeListener('SIGTERM',stop);process.removeListener('SIGINT',stop);await account.close();}
}
main().catch(()=>{console.error('Notification worker unavailable; verify private configuration and schema');process.exitCode=1;});
