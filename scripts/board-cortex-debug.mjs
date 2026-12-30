import {spawn,execFileSync} from 'node:child_process';
import {homedir} from 'node:os';
import {resolve,join,dirname} from 'node:path';
import {writeFileSync,readdirSync,readFileSync} from 'node:fs';
import assert from 'node:assert/strict';
const extensionRoot=join(homedir(),'.vscode','extensions');
const ext=(process.env.CORTEX_DEBUG_PATH??join(extensionRoot,readdirSync(extensionRoot).filter(n=>n.startsWith('marus25.cortex-debug-')).sort((a,b)=>b.localeCompare(a,undefined,{numeric:true}))[0])).replaceAll('\\','/');
const version=JSON.parse(readFileSync(ext+'/package.json','utf8')).version;
const gdbPath=(process.env.ARM_GDB_PATH??execFileSync('where.exe',['arm-none-eabi-gdb'],{encoding:'utf8'}).trim().split(/\r?\n/)[0]).replaceAll('\\','/');
const target=process.argv[2]??'192.168.4.1:3333';
const proc=spawn(process.execPath,[ext+'/dist/debugadapter.js'],{stdio:['pipe','pipe','pipe']});
let buffer=Buffer.alloc(0),seq=0;const pending=new Map(),events=[],waiters=[];const log=[];
function receive(m){log.push(m);if(m.type==='response'){const p=pending.get(m.request_seq);if(p){pending.delete(m.request_seq);clearTimeout(p.timer);m.success?p.resolve(m.body):p.reject(Error(m.command+': '+m.message+JSON.stringify(m.body)));}}else if(m.type==='event'){events.push(m);for(const w of [...waiters])if(w.name===m.event){waiters.splice(waiters.indexOf(w),1);clearTimeout(w.timer);w.resolve(m.body);}}else if(m.type==='request'){send({type:'response',request_seq:m.seq,command:m.command,success:true,body:{}});}}
proc.stdout.on('data',chunk=>{buffer=Buffer.concat([buffer,chunk]);while(true){const i=buffer.indexOf('\r\n\r\n');if(i<0)break;const size=Number(/Content-Length: (\d+)/i.exec(buffer.subarray(0,i).toString())?.[1]);if(!size)throw Error('Invalid DAP header');if(buffer.length<i+4+size)break;const m=JSON.parse(buffer.subarray(i+4,i+4+size));buffer=buffer.subarray(i+4+size);receive(m);}});
proc.stderr.on('data',b=>console.error(b.toString()));
function send(m){const b=Buffer.from(JSON.stringify({...m,seq:++seq}));proc.stdin.write(`Content-Length: ${b.length}\r\n\r\n`);proc.stdin.write(b);return seq;}
function request(command,args={}){return new Promise((resolve,reject)=>{const id=send({type:'request',command,arguments:args});const timer=setTimeout(()=>reject(Error('DAP timeout '+command)),30000);pending.set(id,{resolve,reject,timer});});}
function event(name){const i=events.findIndex(e=>e.event===name);if(i>=0)return Promise.resolve(events.splice(i,1)[0].body);return new Promise((resolve,reject)=>{const timer=setTimeout(()=>reject(Error('Event timeout '+name)),30000);waiters.push({name,resolve,timer});});}
try {
 await request('initialize',{clientID:'magiclink-board-validation',adapterID:'cortex-debug',pathFormat:'path',linesStartAt1:true,columnsStartAt1:true,supportsVariableType:true,supportsRunInTerminalRequest:false});
 const launch=request('launch',{name:'MagicLink board validation',type:'cortex-debug',request:'launch',servertype:'bmp',BMPGDBSerialPort:target,interface:'swd',targetId:1,cwd:resolve('build/target-validation'),executable:resolve('build/target-validation/test.elf'),extensionPath:ext,gdbPath,armToolchainPath:dirname(gdbPath),toolchainPrefix:'arm-none-eabi',gdbServerConsolePort:0,pvtVersion:version,showDevDebugOutput:'raw',preLaunchCommands:['monitor frequency 500000','monitor vector_catch enable reset'],postLaunchCommands:[],preAttachCommands:[],postAttachCommands:[],preRestartCommands:[],postRestartCommands:[],postStartSessionCommands:[],swoConfig:{enabled:false},rttConfig:{enabled:false},graphConfig:[],breakAfterReset:true,numberOfProcessors:1,targetProcessor:0});
 launch.catch(()=>{});
 await Promise.race([event('initialized'),launch.then(()=>new Promise(()=>{}))]);
 const bp=await request('setFunctionBreakpoints',{breakpoints:[{name:'validation_step'}]});console.log('breakpoints',JSON.stringify(bp));assert.ok(bp.breakpoints[0].verified);
 await request('configurationDone');await launch;
 await event('stopped');
 let threads=await request('threads');let id=threads.threads[0].id;
 events.splice(0,events.length);
 await request('continue',{threadId:id});await event('stopped');
 const stack=await request('stackTrace',{threadId:id,startFrame:0,levels:5});console.log('stack',JSON.stringify(stack));assert.match(stack.stackFrames[0].name,/validation_step/);
 const frameId=stack.stackFrames[0].id;
 const value=await request('evaluate',{expression:'validation_cookie',frameId,context:'watch'});console.log('evaluate',JSON.stringify(value));assert.match(value.result,/53443332/);
 const scopes=await request('scopes',{frameId});const registers=scopes.scopes.find(s=>s.name==='Registers');assert.ok(registers);const values=await request('variables',{variablesReference:registers.variablesReference});assert.ok(values.variables.some(v=>v.name==='pc'));console.log('registers read',values.variables.length);
 await request('setFunctionBreakpoints',{breakpoints:[]});events.splice(0,events.length);await request('next',{threadId:id});const step=await event('stopped');console.log('source step',JSON.stringify(step));assert.equal(step.reason,'step');
 await request('disconnect',{terminateDebuggee:false});
 console.log('PASS: actual Cortex-Debug adapter launch/load, hardware breakpoint, stack, variables and source step');
} finally { for(const w of waiters)clearTimeout(w.timer);for(const p of pending.values())clearTimeout(p.timer);writeFileSync('build/target-validation/cortex-dap.json',JSON.stringify(log,null,2));proc.kill();}
