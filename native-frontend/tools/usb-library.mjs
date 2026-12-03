// Read-only adapter around the recovered production PDB and ANLZ readers.
import fs from 'node:fs/promises';
import path from 'node:path';
import {parsePdb} from './rekordbox-pdb.mjs';
import {yn,rf,O2,g2} from './rekordbox-analysis.mjs';
const [operation,mount,idOrOutput,lastOutput]=process.argv.slice(2);
const root=await fs.realpath(mount);
async function bounded(name,max=64*1024*1024){const s=await fs.stat(name);if(!s.isFile()||s.size>max)throw Error('Unsupported library file size');const b=await fs.readFile(name);return b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength);}
async function resolve(relative){
 const parts=relative.replaceAll('\\','/').split('/').filter(Boolean);
 if(!parts.length||parts.some(p=>p==='..'||p==='.'||p.includes(':')||p.includes('\0')))throw Error('Invalid exported path');
 const target=await fs.realpath(path.join(root,...parts)),rel=path.relative(root,target);
 if(rel==='..'||rel.startsWith('..'+path.sep)||path.isAbsolute(rel))throw Error('Export points outside selected drive');
 return target;
}
const legacyKind='legacy-usb',oneLibraryKind='onelibrary';
const selectedKind=operation==='track'
 ?[legacyKind,oneLibraryKind].find(kind=>idOrOutput.startsWith(kind+':'))
 :undefined;
let database,sourceKind=legacyKind;
const libraryDirectories=['PIONEER/rekordbox/','rekordbox/',''];
// Browse prefers legacy when both exports exist. An identity captured from
// a catalogue is scoped to its own format, even if the other now wins browse.
if(selectedKind!==oneLibraryKind)for(const directory of libraryDirectories){
 const name=directory+'export.pdb';
 try{database=parsePdb(await bounded(await resolve(name)));break;}catch(error){if(error.code!=='ENOENT')throw error;}
}
if(!database&&selectedKind!==legacyKind)for(const directory of libraryDirectories){
 const name=directory+'exportLibrary.db';
 let file;
 try{file=await resolve(name);}catch(error){if(error.code==='ENOENT')continue;throw error;}
 let walFile=null;
 try{walFile=await resolve(name+'-wal');}catch(error){if(error.code!=='ENOENT')throw error;}
 const {readOneLibrary}=await import('./onelibrary.mjs');
 database=await readOneLibrary(file,walFile);
 sourceKind=oneLibraryKind;
 break;
}
if(!database){
 if(selectedKind)throw Error('USB export changed. Refresh the library and choose the track again');
 throw Error('No supported rekordbox USB export found on this drive');
}
if(operation==='catalog'){
 if(sourceKind===legacyKind)for(const track of database.tracks)track.contentId=legacyKind+':'+track.id;
 await fs.writeFile(idOrOutput,JSON.stringify({tracks:database.tracks,playlists:[...database.playlists.values()],entries:database.playlistEntries,health:database.health,sourceKind}),{flag:'wx'});
}else if(operation==='track'||operation==='track-file'){
 const relative=operation==='track-file'?path.relative(root,await fs.realpath(idOrOutput)).replaceAll('\\','/').toLowerCase():null;
 const numericId=Number(selectedKind===legacyKind?idOrOutput.slice(legacyKind.length+1):idOrOutput);
 const track=database.tracks.find(t=>operation==='track'?
  (selectedKind===oneLibraryKind?t.contentId===idOrOutput:t.id===numericId):t.filePath.replaceAll('\\','/').replace(/^\/+/, '').toLowerCase()===relative);
 if(!track){if(operation==='track-file'){await fs.writeFile(lastOutput,JSON.stringify({prepared:false,unlisted:true}),{flag:'wx'});process.exit(0);}throw Error('Track is no longer in this USB export');}
 const audio=await resolve(track.filePath);let analysis=null,analysisError='';
 if(track.analyzePath)for(const extension of ['.DAT','.EXT','.2EX'])try{
  const file=await resolve(track.analyzePath.replace(/\.(DAT|EXT|2EX)$/i,extension));analysis=yn(await bounded(file),analysis??undefined);
 }catch(error){if(error.code!=='ENOENT')analysisError=error.message;}
 // Preserve the existing preparation's MP3 origin conversion, not a new guess.
 let skew=0;if(/\.mp3$/i.test(audio)){const file=await fs.open(audio,'r');try{const header=Buffer.alloc(Math.min((await file.stat()).size,2*1024*1024));await file.read(header,0,header.length,0);skew=g2(header.buffer.slice(header.byteOffset,header.byteOffset+header.byteLength));}finally{await file.close();}}
 const beats=analysis?.beats??[],grid=O2(beats);
 const ready=beats.length>1&&grid.bpm>=20&&grid.bpm<=400;
 const data={...track,audio,skew,analysisError,prepared:ready,
  bpm:ready?grid.bpm:0,firstBeatSec:ready?rf(beats[0].timeMs/1000,beats[0].beatNumber,grid.bpm,skew):0,
  variable:ready&&grid.variable,beats:ready?beats.map(b=>({...b,timeSec:Math.max(0,b.timeMs/1000-skew)})):[],
  hotCues:(analysis?.hotCues??[]).map(c=>({...c,timeSec:Math.max(0,c.timeMs/1000-skew),...(c.type===2&&c.loopTimeMs!=null?{loopTimeSec:Math.max(0,c.loopTimeMs/1000-skew)}:{})})),
  threeBand:analysis?.waveform3Band?Buffer.from(analysis.waveform3Band).toString('base64'):'',
  rgb:analysis?.waveformColorDetail?Buffer.from(analysis.waveformColorDetail).toString('base64'):''};
 await fs.writeFile(lastOutput,JSON.stringify(data),{flag:'wx'});
}else throw Error('Unsupported library operation');
