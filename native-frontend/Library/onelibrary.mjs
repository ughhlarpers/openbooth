import {DatabaseSync} from 'node:sqlite';
import {decryptSqlcipherWithWal} from './collection-cipher.mjs';
import {applyPlainWal,readSqliteSnapshot} from './collection-reader.mjs';

const sqliteHeader=Buffer.from('SQLite format 3\0');
// OneLibrary uses the common USB format passphrase, independent of the
// user's installed collection, accounts, and device.
const oneLibraryKey='r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls';

export async function readOneLibrary(file,walFile){
  const {db,wal}=await readSqliteSnapshot(file,walFile);
  const image=db.subarray(0,16).equals(sqliteHeader)
    ?applyPlainWal(db,wal):(await decryptSqlcipherWithWal(db,wal,oneLibraryKey)).image;
  // Committed WAL pages are already in the in-memory image. Open SQLite
  // against that image alone and never create sidecars on the USB.
  image[18]=image[19]=1;
  const sql=new DatabaseSync(':memory:',{defensive:true,allowExtension:false,readBigInts:true});
  try{
    sql.deserialize(image);
    sql.exec('PRAGMA trusted_schema=OFF; PRAGMA query_only=ON');
    const tracks=[];
    const contentIds=new Map();
    for(const item of sql.prepare(`
      SELECT c.content_id, c.title, c.bpmx100, c.path, c.analysisDataFilePath,
             a.name AS artist, k.name AS musicalKey
      FROM content AS c
      LEFT JOIN artist AS a ON a.artist_id=c.artist_id_artist
      LEFT JOIN key AS k ON k.key_id=c.key_id
      ORDER BY c.content_id`).iterate()){
      if(typeof item.path!=='string'||!item.path)continue;
      const id=tracks.length+1;
      contentIds.set(item.content_id,id);
      tracks.push({id,contentId:'onelibrary:'+item.content_id,title:item.title??'',
        artist:item.artist??'',key:item.musicalKey??'',bpm:Number(item.bpmx100)/100,
        filePath:item.path,analyzePath:item.analysisDataFilePath??''});
    }
    const playlists=new Map(),playlistIds=new Map();
    const list=sql.prepare(`
      SELECT playlist_id, playlist_id_parent, name, attribute, sequenceNo
      FROM playlist ORDER BY sequenceNo, playlist_id`).all();
    const parentIds=new Set(list.map(item=>item.playlist_id_parent).filter(id=>id>0n));
    for(const item of list)playlistIds.set(item.playlist_id,playlistIds.size+1);
    for(const item of list){
      const id=playlistIds.get(item.playlist_id);
      const parentId=playlistIds.get(item.playlist_id_parent)??0;
      playlists.set(id,{id,parentId,contentId:'onelibrary:playlist:'+item.playlist_id,
        name:item.name??'',isFolder:item.attribute===1n||parentIds.has(item.playlist_id)});
    }
    const playlistEntries=[];
    for(const item of sql.prepare('SELECT playlist_id, content_id, sequenceNo FROM playlist_content ORDER BY sequenceNo').iterate()){
      const playlistId=playlistIds.get(item.playlist_id),trackId=contentIds.get(item.content_id);
      if(playlistId&&trackId)playlistEntries.push({playlistId,trackId,entryIndex:Number(item.sequenceNo)});
    }
    return {tracks,playlists,playlistEntries};
  }finally{sql.close();}
}
