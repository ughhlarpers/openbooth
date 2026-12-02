import fs from 'node:fs/promises';
import {collectionOptions,collectionSnapshot,collectionTrack} from './collection-reader.mjs';
const [operation,database,idOrOutput,output]=process.argv.slice(2);
try{
  const result=operation==='sources'?{sources:(await collectionOptions()).sources}:operation==='catalog'?await collectionSnapshot(database):operation==='track'?await collectionTrack(database,idOrOutput):null;
  if(!result)throw Error('Unsupported collection operation');
  await fs.writeFile(operation==='track'?output:idOrOutput,JSON.stringify(result),{flag:'wx'});
}catch(e){console.error(e.message);process.exitCode=1;}
