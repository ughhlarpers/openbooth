// Differential oracle from preserved readable sources; no device is opened.
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict'),{spawnSync}=require('node:child_process');
const [exe,destination]=process.argv.slice(2),root=process.cwd(),out=path.resolve(destination);fs.mkdirSync(out,{recursive:true});
const read=p=>fs.readFileSync(path.join(root,p),'utf8');let localNow=0;
try{
const perf='src/application/performance',files=fs.readdirSync(path.join(root,perf));
const clockDir=perf+'/0065-session-clock';const clockCode=read(perf+'/'+files.find(f=>f.startsWith('0064-')))+read(clockDir+'/class-header.jsinc')+fs.readdirSync(path.join(root,clockDir)).filter(f=>/^\d/.test(f)).sort().map(f=>read(clockDir+'/'+f)).join('\n')+read(clockDir+'/class-footer.jsinc')+';globalThis.Clock=mE;';
const context=vm.createContext({performance:{now:()=>localNow},setTimeout(){},clearTimeout(){},setInterval(){}});vm.runInContext(clockCode,context);const Clock=context.Clock;
const oracleServo=vm.runInContext('({'+read(perf+'/0148-session-engine/765-servo.method.jsinc')+'}).servo',context);
let seed=0x9c1f2026;const rand=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296);const finite=n=>Number.isFinite(n)?n:n<0?'-Infinity':'Infinity';const clone=x=>JSON.parse(JSON.stringify(x));
const clockCases=[],clockExpected=[];
for(let n=0;n<150;n++){
 const clock=new Clock(),steps=[],rows=[],callbacks=[];clock.onStep=d=>callbacks.push({kind:'step',delta:d});clock.onReference=d=>callbacks.push({kind:'reference',delta:d});let at=n*500000,offset=(rand()-.5)*2400;
 for(let i=0;i<100;i++){
  at+=i%19===0?110000:100+rand()*1500;localNow=at;let step;
  if(i%31===0){step={op:'reference',host:rand()<.3};clock.referenceChanged(step.host);}
  else if(i%4===3){step={op:'slew',dt:10+rand()*400,audioLive:rand()<.8,held:rand()<.1,peerCount:i%3};clock.audioLive=step.audioLive;clock.held=step.held;clock.peerCount=step.peerCount;clock.slew(step.dt);}
  else{if(i%23===0)offset+=(rand()-.5)*1600;const up=rand()*20+(i%11===0?600:0),down=rand()*20+(i%13===0?700:0),processing=rand()*2;step={op:'sample',times:[at,at+offset+up,at+offset+up+processing,at+up+down+processing],authority:rand()>.12};if(i%17===0)step.times[3]=at-5;clock.addSample(...step.times,step.authority);}
  steps.push(step);rows.push({offset:clock.offset,targetOffset:clock.targetOffset,rtt:finite(clock.rtt),jitter:clock.jitter,spread:finite(clock.targetSpreadMs),pending:clock.pendingCorrectionMs,synced:clock.synced,settled:clock.settled,congested:clock.congested,congestedSince:clock.congestedSince,carriedMs:clock.carriedMs,lastStepAt:finite(clock.lastStepAt),referenceFresh:clock.referenceFresh,sampleCount:clock.samples.length,targetCount:clock.targetLog.length,rttBucketCount:clock.rttMins.length,horizon:clock.horizon(),horizonWanted:clock.horizonWanted(),stepPending:clock.stepPending,callbacks:clone(callbacks)});
 }clockCases.push({steps});clockExpected.push(rows);
}
const servoCases=[],servoExpected=[];
vm.runInContext(read('src/application/session-transport/0004-event-stamp-order.scope.js')+';globalThis.orderStamp=si;',context);
const stampCases=[],stampExpected=[];
for(let i=0;i<10000;i++){const previous=i%13?{peer:rand()<.5?'aaaa':'bbbb',seq:Math.floor(rand()*1000),at:Math.floor(rand()*400)-200}:null;const next={peer:rand()<.5?'aaaa':'bbbb',seq:Math.floor(rand()*1000),at:i%3===0&&previous?previous.at:Math.floor(rand()*400)-200};stampCases.push({previous,next});stampExpected.push(context.orderStamp(previous,next));}
const cycle=[{peer:'aaaa',seq:1,at:200},{peer:'bbbb',seq:1,at:150},{peer:'aaaa',seq:2,at:100}],orders=[[0,1,2],[0,2,1],[1,0,2],[1,2,0],[2,0,1],[2,1,0]];
const originalWinners=[...new Set(orders.map(order=>{let previous=null;for(const i of order)if(context.orderStamp(previous,cycle[i]))previous=cycle[i];return previous.peer+':'+previous.seq;}))].sort();assert.deepEqual(originalWinners,['aaaa:1','aaaa:2','bbbb:1'],'Review the ordering counterexample against source');
for(let n=0;n<6000;n++){
 const now=10000+rand()*100000,deck={playing:rand()>.06,track:rand()>.06,snapDeferredNoted:rand()<.2,anchorPos:rand()*300,anchorSession:now-rand()*10000,rate:(rand()<.2?-1:1)*(.5+rand()),clockTrim:.9997+rand()*.0006,servoErr:(rand()-.5)*.04,bigErrSince:rand()<.6?now-rand()*6000:0,driftMs:0,servoAt:0,placedAt:rand()<.6?now-rand()*20000:null};
 const d={...deck},calls=[],rows=[];
 for(let k=0;k<3;k++){
  const at=now+k*800,error=(rand()-.5)*(n%2?.02:.4),sessionAtRender=at+(rand()-.5)*10;const c={contextTime:at/1000,renderedPosition:deck.anchorPos+(sessionAtRender-deck.anchorSession)/1000*deck.rate-error,renderedTrim:n%5===0?null:n%7===0?-1:1,sessionAtRender,sessionNow:at,localNow:at,lastClockStep:at-rand()*8000,targetSpreadMs:n%17===0?null:rand()*30,jitterMs:rand()*30,pendingCorrectionMs:rand()*600,correlated:rand()>.2,settled:rand()>.3,stepPending:rand()<.2,held:rand()<.15};calls.push(c);localNow=c.localNow;let action=0;
  const engine={decks:[d],clock:{ctxToSession:()=>c.sessionAtRender,correlated:c.correlated,settled:c.settled,stepPending:c.stepPending,targetSpreadMs:c.targetSpreadMs===null?Infinity:c.targetSpreadMs,jitter:c.jitterMs,pendingCorrectionMs:c.pendingCorrectionMs},lastClockStepPerf:c.lastClockStep,holdOn:c.held,now:()=>c.sessionNow,noteServo:(_,__,note)=>{action=note==='snapped'?2:3;},syncDeckWorklet:()=>{action=2;},deckNodes:[{port:{postMessage:()=>{action=1;}}}]};
  oracleServo.call(engine,0,c.renderedPosition,c.contextTime,c.renderedTrim===null?NaN:c.renderedTrim);
  rows.push(clone({action,engineSeen:d.engineSeen??null,clockTrim:d.clockTrim,servoErr:d.servoErr,bigErrSince:d.bigErrSince,driftMs:d.driftMs,servoAt:d.servoAt,snapDeferredNoted:d.snapDeferredNoted}));
 }servoCases.push({deck,calls});servoExpected.push(rows);
}
function compare(actual,expected,where='root'){
 if(typeof expected==='number'){assert.ok(typeof actual==='number'&&Math.abs(actual-expected)<=2e-8+Math.abs(expected)*1e-12,`${where}: ${actual} != ${expected}`);return;}
 if(expected===null||typeof expected!=='object'){assert.equal(actual,expected,where);return;}
 assert.deepEqual(Object.keys(actual).sort(),Object.keys(expected).sort(),where);for(const key of Object.keys(expected))compare(actual[key],expected[key],where+'.'+key);
}
 for(const [kind,fixture,expected] of [['clock',clockCases,clockExpected],['servo',servoCases,servoExpected],['stamp',stampCases,stampExpected]]){
  const input=path.join(out,kind+'-fixture.json'),result=path.join(out,kind+'-actual.json');fs.writeFileSync(input,JSON.stringify(fixture));const p=spawnSync(exe,['--'+kind+'-fixture',input,result],{encoding:'utf8',timeout:120000});assert.equal(p.status,0,p.stderr);compare(JSON.parse(fs.readFileSync(result,'utf8')),expected,kind);
 }
 const result={status:'PASS',clockSequences:150,clockSteps:15000,servoStates:6000,servoCalls:18000,stampComparisons:10000,orderingCounterexample:{events:cycle,sourceWinnersByDeliveryOrder:originalWinners,nativeJournalWinner:'bbbb:1',journalPermutationsTestedSeparately:6},scope:'Actual C++ clock/servo policy and pairwise stamp predicate against preserved JavaScript oracle; no audio device, network or live synchronization claimed'};fs.writeFileSync(path.join(out,'result.json'),JSON.stringify(result,null,2));console.log(JSON.stringify(result,null,2));
}catch(e){fs.writeFileSync(path.join(out,'result.json'),JSON.stringify({status:'FAIL',message:e.message},null,2));throw e;}
