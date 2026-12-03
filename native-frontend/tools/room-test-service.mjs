// Isolated acceptance fixture only; never copied into the desktop runtime.
import {randomBytes} from 'node:crypto';
import {startPrivateService} from '../../services/private/server.mjs';
import {startFaultProxy} from './room-fault-service.mjs';
const metricsToken=process.argv.includes('--metrics')?randomBytes(24).toString('hex'):'';
const testNetwork=process.argv.includes('--delayed-relay')?{delayMs:75,jitterMs:20}:null;
const service=await startPrivateService({graceMs:1000,maxPeers:process.argv.includes('--four-dj')?4:2,metricsToken,testNetwork});
const withheld=(process.env.SYZYGY_TEST_WITHHOLD_DIRECT??'').split(',').map(value=>value.trim()).filter(Boolean);
if(withheld.length&&withheld.length!==2)throw new Error('SYZYGY_TEST_WITHHOLD_DIRECT requires two peer ids');
const fault=withheld.length?await startFaultProxy(service.url,withheld):null;
console.log(JSON.stringify({url:fault?.url??service.url,...(metricsToken?{metricsToken}:{}),...(testNetwork?{testNetwork}:{}),...(fault?{injectedFault:{kind:'withheld-direct-setup',pair:fault.withheldPair}}:{})}));
process.stdin.resume();
const close=async()=>{if(fault)await fault.close();await service.close();process.exit(0);};
process.stdin.on('end',close);
process.on('SIGTERM',close);
