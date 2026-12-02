// Test-only SQLCipher-format page encryption. Never used by the application.
import fs from 'node:fs/promises';
import {pbkdf2Sync,createCipheriv} from 'node:crypto';
import {RB6_MASTER_KEY} from '../Library/collection-db.mjs';
const [input,output,walInput,walOutput]=process.argv.slice(2);
const plain=await fs.readFile(input),salt=Buffer.alloc(16,7),key=pbkdf2Sync(RB6_MASTER_KEY,salt,256000,32,'sha512');
function page(source,index){const out=Buffer.from(source),start=index===0?16:0,iv=Buffer.alloc(16,index+11);const cipher=createCipheriv('aes-256-cbc',key,iv);cipher.setAutoPadding(false);Buffer.concat([cipher.update(source.subarray(start,4016)),cipher.final()]).copy(out,start);iv.copy(out,4016);if(index===0)salt.copy(out);return out;}
const encrypted=Buffer.alloc(plain.length);for(let i=0;i<plain.length/4096;i++)page(plain.subarray(i*4096,(i+1)*4096),i).copy(encrypted,i*4096);await fs.writeFile(output,encrypted);
if(walInput){const source=await fs.readFile(walInput),out=Buffer.from(source);for(let at=32;at+4120<=source.length;at+=4120)page(source.subarray(at+24,at+4120),source.readUInt32BE(at)-1).copy(out,at+24);await fs.writeFile(walOutput,out);}
