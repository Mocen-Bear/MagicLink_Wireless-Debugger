import assert from 'node:assert/strict';
const base = process.argv[2] ?? 'http://192.168.4.1';
async function get(path) { const r = await fetch(base+path,{signal:AbortSignal.timeout(5000)}); assert.equal(r.status,200,path); return r; }
function hello(label) { return new Promise((resolve,reject)=>{ console.log("WS hello",label); const ws=new WebSocket(base.replace('http','ws')+'/api/v1/stream'); ws.binaryType='arraybuffer'; const timer=setTimeout(()=>{ws.close();reject(Error('hello timeout'));},5000); ws.onopen=()=>ws.send(JSON.stringify({op:'hello',version:1})); ws.onerror=e=>reject(Error("WS "+label+": "+e.message)); ws.onmessage=e=>{const msg=JSON.parse(e.data);clearTimeout(timer);resolve({ws,msg});}; }); }
const caps=await (await get('/api/v1/capabilities')).json();
console.log('capabilities',JSON.stringify(caps));
console.log('status',await (await get('/api/v1/status')).text());
assert.match(await (await get('/')).text(),/<html/i);
const control=await hello('owner'); assert.equal(control.msg.op,'hello');
const rejected=await hello('second-client'); assert.equal(rejected.msg.error.code,'connection_busy'); rejected.ws.close();
const busy=await hello('owner'); assert.notEqual(busy.msg.op,'hello');busy.ws.close();
const payload=JSON.stringify({request_id:'board-smoke-connect-1'});
const headers={'Content-Type':'application/json','X-MagicLink-Connection':control.msg.connection_id};
const r1=await fetch(base+'/api/v1/target/connect',{method:'POST',headers,body:payload}); const t1=await r1.text();
const r2=await fetch(base+'/api/v1/target/connect',{method:'POST',headers,body:payload}); const t2=await r2.text();
assert.equal(r2.status,r1.status);assert.equal(t2,t1);assert.equal(r2.headers.get('X-MagicLink-Replayed'),'true');
console.log('connect response',r1.status,t1,'dedup replay passed');
const conflict=await fetch(base+'/api/v1/target/connect',{method:'POST',headers,body:JSON.stringify({request_id:'board-smoke-connect-1',different:true})});assert.equal(conflict.status,409);
const denied=await fetch(base+'/api/v1/target/connect',{method:'POST',headers:{...headers,'X-MagicLink-Connection':'0000000000000000'},body:JSON.stringify({request_id:'board-smoke-non-owner'})});assert.equal(denied.status,409);
if (r1.status === 200) {
  const state=await (await get('/api/v1/status')).json(); assert.equal(state.http_core,0);
  const read=await fetch(base+'/api/v1/memory/read',{method:'POST',headers,body:JSON.stringify({target_epoch:state.target_epoch,address:'0x20000000',length:16})});
  assert.equal(read.status,200);assert.equal((await read.arrayBuffer()).byteLength,16);console.log('F407 RAM read passed');
  const run=await fetch(base+'/api/v1/target/resume',{method:'POST',headers,body:JSON.stringify({request_id:'board-rtt-resume'})}); assert.equal(run.status,200);await run.text();
  const telemetry={binaryFrames:0,bytes:0,streams:{},events:[]};
  control.ws.onmessage=e=>{if(typeof e.data==='string'){telemetry.events.push(JSON.parse(e.data));}else{telemetry.binaryFrames++;telemetry.bytes+=e.data.byteLength; const view=new DataView(e.data);assert.equal(view.getUint16(0,true),0x4c4d);assert.equal(view.getUint16(6,true),40);const length=view.getUint32(32,true);assert.equal(length,e.data.byteLength-40);const id=view.getUint32(8,true);const counter=telemetry.streams[id]??={frames:0,payloadBytes:0};counter.frames++;counter.payloadBytes+=length;}};
  const config={request_id:'board-rtt-search',enabled:true,control_block_address:process.env.MAGICLINK_RTT_ADDRESS??null,search:{address:'0x20000000',length:131072},poll_period_us:10000,channels:[{id:0,usage:'log'},{id:1,usage:'data'}]};
  const configured=await fetch(base+'/api/v1/rtt/config',{method:'PUT',headers,body:JSON.stringify(config)});console.log('RTT config',configured.status,await configured.text());assert.equal(configured.status,200);
  control.ws.send(JSON.stringify({op:'subscribe',request_id:'board-sub',sources:['rtt/up/0','rtt/up/1']}));
  await new Promise(resolve=>setTimeout(resolve,Number(process.env.MAGICLINK_RTT_DURATION_MS??35000)));
  console.log('RTT channels',await (await get('/api/v1/channels')).text());console.log('RTT telemetry',JSON.stringify(telemetry)); if(process.env.MAGICLINK_RTT_ADDRESS) assert.equal(Object.keys(telemetry.streams).length,2,'Both RTT sources must deliver valid binary frames');
  const stop=await fetch(base+'/api/v1/rtt/config',{method:'PUT',headers,body:JSON.stringify({...config,enabled:false,request_id:'board-rtt-stop'})});const stopBody=await stop.text();console.log('RTT stop',stop.status,stopBody);assert.equal(stop.status,200);
  for (const [action,id] of [['resume','board-resume'],['disconnect','board-disconnect'],['disconnect','board-disconnect-again']]) {
    const r=await fetch(base+'/api/v1/target/'+action,{method:'POST',headers,body:JSON.stringify({request_id:id})}); const body=await r.text();console.log(action,r.status,body);assert.equal(r.status,200);
  }
  const after=await (await get('/api/v1/status')).json();assert.equal(after.target_state,'disconnected');console.log('active disconnect and repeat passed');
}
rejected.ws.close();control.ws.close();
console.log('PASS: HTTP, embedded page, WS hello, exclusive owner, second-client rejection, replay and conflict');
