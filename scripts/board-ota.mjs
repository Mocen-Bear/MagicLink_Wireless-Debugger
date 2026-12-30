import assert from 'node:assert/strict';
import {readFileSync,writeFileSync} from 'node:fs';
import {createHash} from 'node:crypto';
import net from 'node:net';
const base=process.argv[2]??'http://192.168.2.139';
const mode=process.argv[3]??'normal';
const file=process.argv[4]??'build/ota-validation/normal.bin';
const image=readFileSync(file), digest=createHash('sha256').update(image).digest('hex');
const events=[];
const log=(name,data)=>{events.push({time:new Date().toISOString(),name,data});console.log(name,JSON.stringify(data));writeFileSync(`build/ota-validation/${mode}-events.json`,JSON.stringify(events,null,2));};
const delay=ms=>new Promise(r=>setTimeout(r,ms));
async function get(path){const r=await fetch(base+'/api/v1/'+path,{signal:AbortSignal.timeout(2500)});assert.equal(r.status,200);return r.json();}
async function waitState(test,ms=15000){const end=Date.now()+ms;while(Date.now()<end){try{const s=await get('status');if(test(s))return s;}catch{}await delay(300);}throw Error('State timeout');}
async function hello(){const ws=new WebSocket(base.replace('http','ws')+'/api/v1/stream');const msg=await new Promise((resolve,reject)=>{const t=setTimeout(()=>reject(Error('hello timeout')),6000);ws.onopen=()=>ws.send(JSON.stringify({op:'hello',version:1}));ws.onerror=()=>{clearTimeout(t);reject(Error('websocket error'))};ws.onmessage=e=>{clearTimeout(t);resolve(JSON.parse(e.data))};});return {ws,msg};}
let control,gdb;
try{
 const before=await get('ota');assert(before.ready&&!before.pending_verify);log('before',before);
 if(mode==='normal'&&!process.env.SKIP_GDB_CHECK){
  gdb=net.createConnection({host:new URL(base).hostname,port:3333});await new Promise((r,j)=>{gdb.once('connect',r);gdb.once('error',j)});
  await waitState(s=>s.controller==='gdb');
  const denied=await hello();assert.notEqual(denied.msg.op,'hello');denied.ws.close();log('gdb_blocks_control',denied.msg);
  const r=await fetch(base+'/api/v1/ota',{method:'POST',headers:{'Content-Type':'application/octet-stream','X-MagicLink-Connection':'0000000000000001','X-MagicLink-SHA256':digest},body:image.subarray(0,288)});assert.equal(r.status,409);log('gdb_blocks_ota',{status:r.status,body:await r.text()});
  gdb.destroy();gdb=null;await waitState(s=>s.controller==='none');
 }
 control=await hello();assert.equal(control.msg.op,'hello');const id=control.msg.connection_id;
 const headers={'Content-Type':'application/octet-stream','X-MagicLink-Connection':id,'X-MagicLink-SHA256':digest};
 if(mode==='normal'){
  const r=await fetch(base+'/api/v1/ota',{method:'POST',headers:{...headers,'X-MagicLink-SHA256':'0'.repeat(64)},body:image,signal:AbortSignal.timeout(120000)});
  assert.equal(r.status,422);log('bad_digest_rejected',{status:r.status,body:await r.text()});
  await delay(300);const unchanged=await get('ota');assert.equal(unchanged.boot_id,before.boot_id);assert.equal(unchanged.partition,before.partition);assert(!unchanged.maintenance);
 }
 let checks;
 if(mode==='normal')checks=(async()=>{
  for(let i=0;i<50;i++){const state=await get('ota');if(state.maintenance){
   const r=await fetch(base+'/api/v1/target/halt',{method:'POST',headers:{'Content-Type':'application/json','X-MagicLink-Connection':id},body:JSON.stringify({request_id:'ota-maintenance-'+Date.now()})});assert.equal(r.status,409);await r.text();
   const other=await hello();assert.notEqual(other.msg.op,'hello');other.ws.close();
   log('maintenance_blocks_control',{target_http:r.status,other_ws:other.msg,maintenance:state.maintenance});return;
  }await delay(100);}throw Error('Did not observe maintenance');})();
 async function* chunks(){for(let at=0;at<image.length;at+=4096){yield image.subarray(at,at+4096);await delay(12);}}
 const response=await fetch(base+'/api/v1/ota',{method:'POST',headers:{...headers,'Content-Length':String(image.length)},body:chunks(),duplex:'half',signal:AbortSignal.timeout(120000)});
 const body=await response.json();log('upload_result',{status:response.status,body});assert.equal(response.status,200);if(checks)await checks;
 control.ws.close();control=null;
 let finished=false;const end=Date.now()+70000;let lastKey='';
 while(Date.now()<end){
  try{const current=await get('ota');const key=[current.boot_id,current.partition,current.pending_verify,current.ready].join(':');if(key!==lastKey){log('boot_observed',current);lastKey=key;}
   if(current.boot_id!==before.boot_id&&current.ready&&!current.pending_verify){
    if(mode==='normal'){assert.equal(current.build_id,body.build_id);assert.notEqual(current.partition,before.partition);}
    else{assert.equal(current.build_id,before.build_id);assert.equal(current.partition,before.partition);assert.notEqual(current.build_id,body.build_id);}
    log(mode==='normal'?'normal_ota_pass':'rollback_pass',current);finished=true;break;
   }
  }catch(e){if(e.code==='ERR_ASSERTION')throw e;}
  await delay(300);
 }
 assert(finished,'boot confirmation timeout');
 const network=await get('network');const initial=JSON.parse(readFileSync('build/ota-validation/before-network.json'));
 assert(network.sta.connected);assert.equal(network.sta.ssid,initial.sta.ssid);assert.equal(network.ap.ssid,initial.ap.ssid);
 log('network_preserved',{connected:network.sta.connected,ip:network.sta.ip});
}catch(e){log('FAIL',{message:e.message,stack:e.stack});process.exitCode=1;}
finally{control?.ws.close();gdb?.destroy();}

