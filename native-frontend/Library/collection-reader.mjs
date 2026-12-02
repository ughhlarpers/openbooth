import fs from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import {readMasterDbWithWal,readPlainMasterDb} from './collection-db.mjs';
import {collectionCueColor} from './collection-colors.mjs';
import {yn,rf,O2,g2} from './rekordbox-analysis.mjs';

const MAX_DB=256*1024*1024,MAX_WAL=128*1024*1024;
const plain=Buffer.from('SQLite format 3\0');
async function signature(file){try{const s=await fs.stat(file,{bigint:true});return `${s.dev}:${s.ino}:${s.size}:${s.mtimeNs}:${s.ctimeNs}`;}catch(e){if(e.code==='ENOENT')return null;throw e;}}
async function readBounded(file,max){const handle=await fs.open(file,'r');try{const s=await handle.stat();if(!s.isFile()||s.size>max)throw Error('Collection file exceeds supported size');return await handle.readFile();}finally{await handle.close();}}
export async function readSqliteSnapshot(file,walFile=file+'-wal'){
  for(let attempt=0;attempt<3;attempt++){
    const before=await Promise.all([signature(file),walFile?signature(walFile):null]);
    if(!before[0])throw Error('Collection database is unavailable');
    const db=await readBounded(file,MAX_DB),wal=before[1]?await readBounded(walFile,MAX_WAL):null;
    const after=await Promise.all([signature(file),walFile?signature(walFile):null]);
    if(before.some((s,i)=>s!==after[i]))continue;
    if(wal?.length>=32){
      const pageSize=wal.readUInt32BE(8),stride=24+pageSize;
      if(![0x377f0682,0x377f0683].includes(wal.readUInt32BE(0))||pageSize!==4096)throw Error('Unsupported collection WAL');
      for(let at=32;at+stride<=wal.length;at+=stride)if(wal.readUInt32BE(at+4)>MAX_DB/4096)throw Error('Collection WAL size exceeds limit');
    }
    return {db,wal,stamp:after.join('|')};
  }
  throw Error('Collection is changing; refresh again when the database settles');
}
export async function collectionSnapshot(file){
  const {db,wal,stamp}=await readSqliteSnapshot(file);
  const data=db.subarray(0,16).equals(plain)?readPlainMasterDb(applyPlainWal(db,wal)):await readMasterDbWithWal(db,wal);
  return {...data,sourceKind:'collection',sourceStamp:stamp,database:file};
}
// Plain SQLite is useful for unencrypted collections and deterministic fixtures.
// Apply only the last committed prefix; a newer uncommitted page must not hide
// the previous committed version of that same page.
export function applyPlainWal(db,wal){
  if(!wal?.length)return db;if(wal.length<32)throw Error('Incomplete collection WAL header');
  const size=wal.readUInt32BE(8),stride=size+24,salt=wal.subarray(16,24);let commit=-1,count=0;
  for(let at=32;at+stride<=wal.length;at+=stride)if(wal.subarray(at+8,at+16).equals(salt)&&wal.readUInt32BE(at)>0&&wal.readUInt32BE(at+4)>0){commit=at;count=wal.readUInt32BE(at+4);}
  if(commit<0)return db;const out=Buffer.alloc(count*size);db.copy(out,0,0,out.length);
  for(let at=32;at<=commit;at+=stride){const page=wal.readUInt32BE(at);if(page>0&&page<=count&&wal.subarray(at+8,at+16).equals(salt))wal.copy(out,(page-1)*size,at+24,at+stride);}
  return out;
}
export async function collectionOptions({home=os.homedir(),platform=process.platform,appdata=process.env.APPDATA,localdata=process.env.LOCALAPPDATA}={}){
  const roaming=appdata||path.join(home,'AppData','Roaming');
  const directories=platform==='darwin'?[path.join(home,'Library','Pioneer','rekordbox'),path.join(home,'Library','Application Support','Pioneer','rekordbox')]:[path.join(roaming,'Pioneer','rekordbox'),path.join(localdata||path.join(home,'AppData','Local'),'Pioneer','rekordbox')];
  const optionsFile=platform==='darwin'?path.join(home,'Library','Application Support','Pioneer','rekordboxAgent','storage','options.json'):path.join(roaming,'Pioneer','rekordboxAgent','storage','options.json');
  let options=new Map();try{const parsed=JSON.parse((await readBounded(optionsFile,1024*1024)).toString());options=new Map((parsed.options??[]).filter(x=>Array.isArray(x)&&x.length>=2));}catch{}
  const candidates=[options.get('db-path'),...directories.map(d=>path.join(d,'master.db'))],sources=[];
  for(const file of candidates)if(typeof file==='string'&&path.isAbsolute(file))try{const real=await fs.realpath(file);if(!sources.includes(real)&&(await fs.stat(real)).isFile())sources.push(real);}catch{}
  return {sources,configuredDatabase:options.get('db-path'),analysisRoot:options.get('analysis-data-root-path')};
}
async function under(root,relative){
  const parts=String(relative).replaceAll('\\','/').split('/').filter(Boolean);
  if(!parts.length||parts.some(p=>p==='.'||p==='..'||p.includes(':')||p.includes('\0')))throw Error('Invalid collection analysis path');
  const base=await fs.realpath(root),file=await fs.realpath(path.join(base,...parts)),rel=path.relative(base,file);
  if(rel==='..'||rel.startsWith('..'+path.sep)||path.isAbsolute(rel))throw Error('Collection analysis leaves its root');return file;
}
export async function collectionTrack(database,contentId,{options}={}){
  if(typeof contentId!=='string'||!contentId.length||contentId.length>128||contentId.includes('\0'))throw Error('A stable collection track identity is required');
  const catalog=await collectionSnapshot(database),track=catalog.tracks.find(t=>t.contentId===contentId);
  if(!track)throw Error('Track is no longer in this collection; refresh the library');
  if(!path.isAbsolute(track.filePath))throw Error('Collection audio path is not absolute');
  const audio=await fs.realpath(track.filePath);if(!(await fs.stat(audio)).isFile())throw Error('Collection audio is unavailable');
  options??=await collectionOptions();const roots=[path.join(path.dirname(database),'share')];
  if(options.analysisRoot&&options.configuredDatabase&&path.resolve(options.configuredDatabase).toLowerCase()===path.resolve(database).toLowerCase())roots.push(options.analysisRoot);
  let analysis=null,analysisError='';
  if(track.analyzePath)for(const root of roots){let found=false;for(const extension of ['.DAT','.EXT','.2EX'])try{
    const file=await under(root,track.analyzePath.replace(/\.(DAT|EXT|2EX)$/i,extension));const bytes=await readBounded(file,64*1024*1024);analysis=yn(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),analysis??undefined);found=true;
  }catch(e){if(e.code!=='ENOENT')analysisError=e.message;}if(found)break;}
  let skew=0;if(/\.mp3$/i.test(audio)){const file=await fs.open(audio,'r');try{const header=Buffer.alloc(Math.min((await file.stat()).size,2*1024*1024));await file.read(header,0,header.length,0);skew=g2(header.buffer.slice(header.byteOffset,header.byteOffset+header.byteLength));}finally{await file.close();}}
  const beats=analysis?.beats??[],grid=O2(beats),prepared=beats.length>1&&grid.bpm>=20&&grid.bpm<=400;
  const analyzedCues=(analysis?.hotCues??[]).map(c=>({...c,timeSec:Math.max(0,c.timeMs/1000-skew),...(c.type===2&&c.loopTimeMs!=null?{loopTimeSec:Math.max(0,c.loopTimeMs/1000-skew)}:{})}));
  // The live database is authoritative for stored cue edits/deletions. Keep its
  // positions in the same decoder-relative timebase as exported analysis.
  const hotCues=catalog.cueTablePresent?track.cues.filter(c=>c.slot>=0&&c.slot<8).map(c=>({hotCue:c.slot+1,timeSec:Math.max(0,c.inMs/1000-skew),color:collectionCueColor(c.colorCode),comment:c.comment??'',colorCode:c.colorCode??0,...(c.outMs!=null?{loopTimeSec:Math.max(0,c.outMs/1000-skew)}:{})})):analyzedCues;
  return {...track,audio,skew,analysisError,sourceKind:'collection',sourceStamp:catalog.sourceStamp,prepared,bpm:prepared?grid.bpm:0,firstBeatSec:prepared?rf(beats[0].timeMs/1000,beats[0].beatNumber,grid.bpm,skew):0,variable:prepared&&grid.variable,beats:prepared?beats.map(b=>({...b,timeSec:Math.max(0,b.timeMs/1000-skew)})):[],hotCues,threeBand:analysis?.waveform3Band?Buffer.from(analysis.waveform3Band).toString('base64'):'',rgb:analysis?.waveformColorDetail?Buffer.from(analysis.waveformColorDetail).toString('base64'):''};
}
