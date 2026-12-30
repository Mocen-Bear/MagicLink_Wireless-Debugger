// Set a board's persistent car label (车号): node board-fleet-identity.mjs <car> [base]
// base defaults to http://192.168.4.1 (board AP); pass e.g. http://192.168.1.55 for STA.
import {argv} from 'node:process';
const car=argv[2];
const base=argv[3]??process.env.MAGICLINK_BASE??'http://192.168.4.1';
if(!car)throw Error('Usage: node board-fleet-identity.mjs <car> [baseUrl]');
if(car.length>32)throw Error('car label too long (max 32 chars)');
const wsBase=base.replace(/^http/,'ws');
const ws=new WebSocket(wsBase+'/api/v1/stream');
const id=await new Promise((resolve,reject)=>{const t=setTimeout(()=>reject(Error('WS timeout')),6000);ws.onopen=()=>ws.send(JSON.stringify({op:'hello',version:1}));ws.onerror=()=>reject(Error('WS error'));ws.onmessage=e=>{const m=JSON.parse(e.data);if(m.op==='hello'){clearTimeout(t);resolve(m.connection_id);}else reject(Error(JSON.stringify(m)));};});
try{
  const request_id='identity-'+car+'-'+Date.now();
  const r=await fetch(base+'/api/v1/fleet/identity',{method:'PUT',headers:{'Content-Type':'application/json','X-MagicLink-Connection':id,'X-MagicLink-Request':request_id},body:JSON.stringify({request_id,car}),signal:AbortSignal.timeout(8000)});
  const text=await r.text();
  console.log('identity',r.status,text);
  if(!r.ok)throw Error('identity rejected');
}finally{ws.close();}
