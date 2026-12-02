// Compare C++ columns to the existing production painter's actual sampling body.
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const {spawnSync}=require('node:child_process');
const [exe,destination]=process.argv.slice(2),root=path.resolve(__dirname,'../..');
const out=path.resolve(destination);fs.mkdirSync(out,{recursive:true});
const source=fs.readFileSync(path.join(root,'src/application/performance/0748-accurate-waveform-painter.scope.js'),'utf8');
const at=source.indexOf('    const b = (w, k) => {');if(at<0)throw Error('Painter structure changed; review required');
const context={Vn:new Float32Array(3)};vm.createContext(context);
vm.runInContext(source.slice(0,at)+'return Array.from(Vn.subarray(0,y*3));}}',context);
let seed=0x10103;const random=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed/2**32;};
const data=Uint8Array.from({length:8192*3},()=>Math.floor(random()*115));
// Include tie/zero cases, negative visible times and fractional 150 Hz windows.
data.fill(0,0,9);data.set([30,30,30,114,0,0,0,114,0,0,0,114],9);
const windows=Array.from({length:2048},(_,i)=>{
 const start=i<12?i/150:(random()*58-3),end=start+(i%2?random()/150:random()*.5+.0001);
 return {start,end,amplitude:20+Math.floor(random()*200)};
});
const fixture=path.join(out,'fixture.json'),result=path.join(out,'columns.json');
fs.writeFileSync(fixture,JSON.stringify({threeBand:Buffer.from(data).toString('base64'),windows}));
const processResult=spawnSync(exe,['--wave-columns',fixture,result],{timeout:20000,windowsHide:true});
if(processResult.error)throw processResult.error;if(processResult.status!==0)throw Error('Native sampling failed '+processResult.status);
const columns=JSON.parse(fs.readFileSync(result,'utf8'));let maxError=0;
for(let i=0;i<windows.length;i++){
 const w=windows[i],expected=context.Jv(null,0,1,0,w.amplitude,{rb3Band:data},null,w.start,w.end-w.start,'3band');
 for(let ch=0;ch<3;ch++){const error=Math.abs(expected[ch]-columns[i][ch]);maxError=Math.max(maxError,error);if(error>1e-5)throw Error(`Column ${i}/${ch} differs ${error}`);}
}
const evidence={status:'PASS',windows:windows.length,bandSamples:windows.length*3,maxError,reference:'Actual production 0748 sampling body',audioDeviceOpened:false};
fs.writeFileSync(path.join(out,'result.json'),JSON.stringify(evidence,null,2));console.log(evidence);
