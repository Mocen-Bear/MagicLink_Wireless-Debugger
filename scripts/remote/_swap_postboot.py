import json,socket,struct,os,base64,time,sys,http.client as httpc
sys.stdout.reconfigure(encoding='utf-8',errors='replace')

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
    s.sendall(bytes([0x81,0x80|len(d)])+m+bytes(x^m[i%4] for i,x in enumerate(d)))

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

def hp(h,m,p,b=None,hd=None):
    c=httpc.HTTPConnection(h,80,timeout=20)
    d=None if b is None else (b if isinstance(b,bytes) else json.dumps(b).encode())
    x={'Content-Type':'application/json'}; x.update(hd or {})
    c.request(m,p,body=d,headers=x); q=c.getresponse(); o=q.read(); st=q.status; c.close()
    return st,o

def status(h):
    st,b=hp(h,'GET','/api/v1/status'); return json.loads(b)

for name,h in [('D1','192.168.1.56'),('D2','192.168.1.55')]:
    print('========',name,h)
    d=status(h); print('  pre',d['target_state'],'epoch',d['target_epoch'])
    s,r=ws(h); sj(s,{'op':'hello','version':1}); cid=json.loads(rf(s,r))['connection_id']; hd={'X-MagicLink-Connection':cid}
    st,b=hp(h,'POST','/api/v1/target/connect',{'request_id':f'con-{time.time_ns()}'},hd)
    print('  connect',st,b.decode('utf-8','replace')[:160])
    time.sleep(1.0)
    d=status(h); print('  after',d['target_state'],'epoch',d['target_epoch'])
    if d['target_state']=='connected':
        ep=d['target_epoch']
        for addr,ln in [('0x20000000',16),('0x08000000',16)]:
            st,b=hp(h,'POST','/api/v1/memory/read',{'target_epoch':ep,'address':addr,'length':ln},hd)
            print('  mem',addr,st,b[:ln].hex() if st==200 else b.decode('utf-8','replace')[:140])
        st,b=hp(h,'POST','/api/v1/target/disconnect',{'request_id':f'dis-{time.time_ns()}'},hd)
        print('  disconnect',st,b.decode('utf-8','replace')[:120])
        time.sleep(0.6)
        d=status(h); print('  final',d['target_state'],'epoch',d['target_epoch'])
    s.close()
