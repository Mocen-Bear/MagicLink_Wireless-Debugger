import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {parseElf,normalizeFlashSegments,manifest} from '../web/src/elf.ts';
const base=process.argv[2]??'http://192.168.4.1';
const elf=readFileSync(process.argv[3]??'build/target-validation/test.elf');
const segments=normalizeFlashSegments(parseElf(elf.buffer.slice(elf.byteOffset,elf.byteOffset+elf.byteLength)));
assert.equal(segments.length,1);assert.equal(segments[0].address,'0x8000000');assert.ok(segments[0].data.length<=16384);
const ws=new WebSocket(base.replace('http','ws')+'/api/v1/stream');
const connection=await new Promise((resolve,reject)=>{const timeout=setTimeout(()=>reject(Error('WS timeout')),5000);ws.onopen=()=>ws.send(JSON.stringify({op:'hello',version:1}));ws.onerror=reject;ws.onmessage=e=>{const m=JSON.parse(e.data);if(m.op==='hello'){clearTimeout(timeout);resolve(m.connection_id);}else if(m.op==='error')reject(Error(JSON.stringify(m)));};});
let serial=0;
async function api(path,method='GET',body,raw=false){const headers={'X-MagicLink-Connection':connection};if(body!==undefined)headers['Content-Type']=raw?'application/octet-stream':'application/json';if(method!=='GET')headers['X-MagicLink-Request']='flash-board-'+Date.now()+'-'+(++serial);const r=await fetch(base+'/api/v1'+path,{method,headers,body:body===undefined?undefined:raw?body:JSON.stringify(body),signal:AbortSignal.timeout(60000)});const text=await r.text();console.log(method,path,r.status,text);assert.ok(r.ok,text);return JSON.parse(text);}
try {
 await api('/target/connect','POST',{});
 const status=await api('/status');
 const job=await api('/flash/jobs','POST',{target_epoch:status.target_epoch,segments:await manifest(segments)});
 for(const s of segments)await api(`/flash/jobs/${job.job_id}/segments/${s.id}`,'PUT',s.data,true);
 let result;for(let i=0;i<100;i++){result=await api('/jobs/'+job.job_id);if(['succeeded','failed'].includes(result.state))break;await new Promise(r=>setTimeout(r,200));}
 assert.equal(result.state,'succeeded');
 const after=await api('/status');
 async function ram(){const r=await fetch(base+'/api/v1/memory/read',{method:'POST',headers:{'Content-Type':'application/json','X-MagicLink-Connection':connection},body:JSON.stringify({target_epoch:after.target_epoch,address:'0x20000000',length:8}),signal:AbortSignal.timeout(10000)});assert.equal(r.status,200);return new DataView(await r.arrayBuffer());}
 const first=await ram();await new Promise(r=>setTimeout(r,100));const second=await ram();assert.equal(second.getUint32(0,true),0x53443332);assert.notEqual(second.getUint32(4,true),first.getUint32(4,true));
 console.log('PASS: production ELF parser, manifest, HTTP streaming flash, readback verification, data initialization and reset/run');
 await api('/target/disconnect','POST',{});
} finally {ws.close();}
