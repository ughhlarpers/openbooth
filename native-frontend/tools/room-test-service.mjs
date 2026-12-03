// Isolated acceptance fixture only; never copied into the desktop runtime.
import {randomBytes} from 'node:crypto';
import {startPrivateService} from '../../services/private/server.mjs';
const metricsToken=process.argv.includes('--metrics')?randomBytes(24).toString('hex'):'';
const testNetwork=process.argv.includes('--delayed-relay')?{delayMs:75,jitterMs:20}:null;
const service=await startPrivateService({graceMs:1000,maxPeers:process.argv.includes('--four-dj')?4:2,metricsToken,testNetwork});
console.log(JSON.stringify({url:service.url,...(metricsToken?{metricsToken}:{}),...(testNetwork?{testNetwork}:{})}));
process.stdin.resume();
process.stdin.on('end',async()=>{await service.close();process.exit(0);});
process.on('SIGTERM',async()=>{await service.close();process.exit(0);});
