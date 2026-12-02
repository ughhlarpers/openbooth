// Isolated acceptance fixture only; never copied into the desktop runtime.
import {startPrivateService} from '../../services/private/server.mjs';
const service=await startPrivateService({graceMs:1000,maxPeers:process.argv.includes('--four-dj')?4:2});
console.log(JSON.stringify({url:service.url}));
process.stdin.resume();
process.stdin.on('end',async()=>{await service.close();process.exit(0);});
process.on('SIGTERM',async()=>{await service.close();process.exit(0);});
