// Local acceptance fixture. Keep the guest's old TCP streams open while
// dropping their traffic, and admit fresh connections for automatic recovery.
import {createConnection,createServer} from 'node:net';
import {createInterface} from 'node:readline';
import {startPrivateService} from '../../services/private/server.mjs';

const service=await startPrivateService();
const upstreamPort=Number(new URL(service.url).port);
const streams=new Set();
const proxy=createServer(downstream=>{
  const upstream=createConnection({host:'127.0.0.1',port:upstreamPort});
  const pair={downstream,upstream,stalled:false};
  streams.add(pair);
  const close=()=>{
    streams.delete(pair);
    upstream.destroy();
    downstream.destroy();
  };
  for(const [source,destination] of [[downstream,upstream],[upstream,downstream]]){
    source.on('data',chunk=>{
      if(!pair.stalled)destination.write(chunk);
    });
    source.once('error',close);
    source.once('close',close);
  }
});
await new Promise(resolve=>proxy.listen(0,'127.0.0.1',resolve));
console.log(JSON.stringify({host:service.url,guest:`http://127.0.0.1:${proxy.address().port}`}));

const commands=createInterface({input:process.stdin});
commands.on('line',line=>{
  if(line!=='stall')return;
  for(const pair of streams)pair.stalled=true;
  console.log(JSON.stringify({stalled:streams.size}));
});
commands.on('close',async()=>{
  for(const {upstream,downstream} of streams){upstream.destroy();downstream.destroy();}
  await Promise.all([service.close(),new Promise(resolve=>proxy.close(resolve))]);
});
