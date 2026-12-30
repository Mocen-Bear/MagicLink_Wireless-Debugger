import json,socket,os,base64,struct,time,http.client as httpc,sys
sys.stdout.reconfigure(encoding='utf-8',errors='replace')
HOST='192.168.1.55'

def _ws(h):
    s=socket.create_connection((h,80),timeout=10)
    k=base64.b64encode(os.urandom(16)).decode()
    s.sendall((f'GET /api/v1/stream HTTP/1.1\r\nHost: {h}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {k}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
    b=b''
    while b'\r\n\r\n' not in b:
        d=s.recv(4096)
        if not d: raise RuntimeError('ws closed')
        b+=d
    _,b=b.split(b'\r\n\r\n',1); s.settimeout(5)
    return s,[b]

def _send(s,o):
    d=json.dumps(o).encode(); m=os.urandom(4)
    hdr=bytes([0x81,0x80|len(d)]) if len(d)<126 else bytes([0x81,0xFE])+struct.pack('>H',len(d))
    s.sendall(hdr+m+bytes(x^m[i%4] for i,x in enumerate(d)))

def _recv(s,r):
    def t(n):
        while len(r[0])<n:
            d=s.recv(65536)
            if not d: raise RuntimeError('closed')
            r[0]+=d
        o,r[0]=r[0][:n],r[0][n:]; return o
    _,b1=t(2); l=b1&127
    if l==126: l=struct.unpack('>H',t(2))[0]
    elif l==127: l=struct.unpack('>Q',t(8))[0]
    return t(l)

def call(cid, m, p, body=None, raw=False):
    rid=f'r-{os.urandom(8).hex()}'  # same value used in header and body
    c=httpc.HTTPConnection(HOST,80,timeout=30)
    if body is None: d=None
    elif isinstance(body,(bytes,bytearray)): d=bytes(body)
    elif isinstance(body,dict):
        body=dict(body); body['request_id']=rid; d=json.dumps(body).encode()
    else: d=None
    x={'Content-Type':'application/octet-stream' if raw else 'application/json',
       'X-MagicLink-Connection':cid,'X-MagicLink-Request':rid}
    c.request(m,p,body=d,headers=x); q=c.getresponse(); o=q.read(); st=q.status; c.close()
    return st,o

s,r=_ws(HOST); _send(s,{'op':'hello','version':1})
hello=json.loads(_recv(s,r)); cid=hello['connection_id']
print('hello', hello)

st,b=call(cid,'GET','/api/v1/status'); d=json.loads(b); print('pre:', d['target_state'], d['target_epoch'])
if d['target_state']!='connected':
    for i in range(3):
        st,b=call(cid,'POST','/api/v1/target/connect',{})
        print('connect try',i+1,st,b.decode('utf-8','replace')[:150])
        if st==200: break
        time.sleep(0.5)
    time.sleep(1.0)
    st,b=call(cid,'GET','/api/v1/status'); d=json.loads(b)
ep=d['target_epoch']; print('after:', d['target_state'], 'epoch', ep)

# sampler create
st,b=call(cid,'POST','/api/v1/samplers',{'target_epoch':ep,'period_us':100000,'ranges':[{'id':1,'address':'0x20000000','length':4}]})
print('sampler create:', st, b.decode('utf-8','replace')[:300])
sid=None; source=None
if st in (200,201):
    j=json.loads(b); sid=j.get('sampler_id') or j.get('id'); source=j.get('source'); print(' sampler',sid,source)

if source:
    _send(s,{'op':'subscribe','request_id':'sub-1','sources':[source]})
    t0=time.time(); text=[]; binary=0; heads=[]
    while time.time()-t0 < 4.0:
        try: raw=_recv(s,r)
        except Exception as e: print(' recv exc',e); break
        if len(raw)>=40 and raw[:2]==b'\x4c\x4d':
            binary+=1
            if binary<=2:
                heads.append((hex(struct.unpack('<H',raw[0:2])[0]), raw[2], raw[3], struct.unpack('<H',raw[4:6])[0], struct.unpack('<I',raw[8:12])[0], struct.unpack('<I',raw[32:36])[0]))
        else:
            text.append(raw[:160].decode('utf-8','replace'))
    print(' text msgs:', text[:8])
    print(' binary frames:', binary, 'heads:', heads)

# rtt config
rtt={'enabled':True,'control_block_address':None,'search':{'address':'0x20000000','length':131072},'poll_period_us':10000,'channels':[{'id':0,'usage':'log'},{'id':1,'usage':'data'}]}
st,b=call(cid,'PUT','/api/v1/rtt/config',rtt)
print('rtt config:', st, b.decode('utf-8','replace')[:240])

if sid:
    st,b=call(cid,'DELETE',f'/api/v1/samplers/{sid}')
    print('sampler delete:', st, b.decode('utf-8','replace')[:140])
s.close()
print('DONE')
