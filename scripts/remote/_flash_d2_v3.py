import json,socket,struct,os,base64,time,hashlib,sys,http.client as httpc
sys.stdout.reconfigure(encoding='utf-8',errors='replace')
HOST='192.168.1.55'
ELF=r'03-stm32-test\STM32-Target-Test\build\stm32_target_test.elf'

def ws(h):
    s=socket.create_connection((h,80),timeout=8)
    k=base64.b64encode(os.urandom(16)).decode()
    s.sendall((f'GET /api/v1/stream HTTP/1.1\r\nHost: {h}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {k}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
    b=b''
    while b'\r\n\r\n' not in b:
        d=s.recv(4096)
        if not d: raise RuntimeError('ws closed')
        b+=d
    hh,b=b.split(b'\r\n\r\n',1); s.settimeout(3)
    return s,[b]

def sj(s,o):
    d=json.dumps(o).encode(); m=os.urandom(4)
    if len(d)<126: hdr=bytes([0x81,0x80|len(d)])
    else: hdr=bytes([0x81,0xFE])+struct.pack('>H',len(d))
    s.sendall(hdr+m+bytes(x^m[i%4] for i,x in enumerate(d)))

def rf(s,r):
    def t(n):
        while len(r[0])<n:
            d=s.recv(65536)
            if not d: raise RuntimeError('closed')
            r[0]+=d
        o,r[0]=r[0][:n],r[0][n:]
        return o
    _,b1=t(2); l=b1&127
    if l==126: l=struct.unpack('>H',t(2))[0]
    elif l==127: l=struct.unpack('>Q',t(8))[0]
    return t(l)

seq=0
def hp(h,m,p,b=None,hd=None,raw=False):
    global seq; seq+=1
    c=httpc.HTTPConnection(h,80,timeout=60)
    if b is None: d=None
    elif isinstance(b,(bytes,bytearray)): d=bytes(b)
    else: d=json.dumps(b).encode()
    x={'Content-Type':'application/octet-stream' if raw else 'application/json'}
    x['X-MagicLink-Request']=f'req-{seq}-{time.time_ns()}'
    x.update(hd or {})
    c.request(m,p,body=d,headers=x); q=c.getresponse(); o=q.read(); st=q.status; c.close()
    return st,o

def parse_elf(path):
    b=open(path,'rb').read()
    e_phoff=struct.unpack_from('<I',b,0x1C)[0]; e_phentsize=struct.unpack_from('<H',b,0x2A)[0]; e_phnum=struct.unpack_from('<H',b,0x2C)[0]
    segs=[]
    for i in range(e_phnum):
        off=e_phoff+i*e_phentsize
        p_type,p_offset,p_vaddr,p_paddr,p_filesz=struct.unpack_from('<IIIII',b,off)
        if p_type==1 and p_filesz>0:
            segs.append((p_paddr,b[p_offset:p_offset+p_filesz]))
    return segs

segs=parse_elf(ELF)
base=min(a for a,_ in segs); end=max(a+len(d) for a,d in segs)
start=base & ~1023; total=(end-start+1023)&~1023
buf=bytearray(b'\xff'*total)
for a,d in segs: buf[a-start:a-start+len(d)]=d
parts=[(start+i,buf[i:i+1024]) for i in range(0,total,1024)]
manifest=[]
for idx,(addr,data) in enumerate(parts,1):
    manifest.append({'id':idx,'address':hex(addr),'length':len(data),'sha256':hashlib.sha256(data).hexdigest()})
print('parts',[(hex(a),len(d)) for a,d in parts])

s,r=ws(HOST); sj(s,{'op':'hello','version':1}); cid=json.loads(rf(s,r))['connection_id']; hd={'X-MagicLink-Connection':cid}
print('control',cid)
st,b=hp(HOST,'GET','/api/v1/status'); d=json.loads(b); print('state',d['target_state'],'epoch',d['target_epoch'])
if d['target_state']!='connected':
    st,b=hp(HOST,'POST','/api/v1/target/connect',{'request_id':f'con-{time.time_ns()}'},hd)
    print('connect',st,b.decode('utf-8','replace')[:150])
    time.sleep(0.8)
    st,b=hp(HOST,'GET','/api/v1/status'); d=json.loads(b); print('state',d['target_state'],'epoch',d['target_epoch'])
assert d['target_state']=='connected'
ep=d['target_epoch']
st,b=hp(HOST,'POST','/api/v1/flash/jobs',{'target_epoch':ep,'segments':manifest},hd)
print('job create',st,b.decode('utf-8','replace')[:250])
if st not in (200,201): sys.exit(1)
job=json.loads(b); jid=job.get('job_id') or job.get('id'); print('job id',jid)
for idx,(addr,data) in enumerate(parts,1):
    st,b=hp(HOST,'PUT',f'/api/v1/flash/jobs/{jid}/segments/{idx}',data,hd,raw=True)
    print(' upload',idx,st,b.decode('utf-8','replace')[:150])
st,b=hp(HOST,'POST',f'/api/v1/flash/jobs/{jid}/commit',{},hd)
print('commit',st,b.decode('utf-8','replace')[:200])
for i in range(20):
    time.sleep(0.5); st,b=hp(HOST,'GET',f'/api/v1/flash/jobs/{jid}',hd=hd)
    try: j=json.loads(b); print(' job',j.get('state'),j.get('bytes_written'),j.get('error'))
    except Exception: print(' job raw',st,b[:120])
    if j.get('state') in ('succeeded','failed','aborted'): break
s.close()
