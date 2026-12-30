import json,socket,os,base64,struct,time,http.client as httpc,sys
sys.stdout.reconfigure(encoding='utf-8',errors='replace')
host='192.168.1.55'
s=socket.create_connection((host,80),timeout=10)
k=base64.b64encode(os.urandom(16)).decode()
s.sendall((f'GET /api/v1/stream HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {k}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
b=b''
while b'\r\n\r\n' not in b: b+=s.recv(4096)
hh,b=b.split(b'\r\n\r\n',1); s.settimeout(5); r=[b]
def send(o):
    d=json.dumps(o).encode(); m=os.urandom(4)
    hdr=bytes([0x81,0x80|len(d)]) if len(d)<126 else bytes([0x81,0xFE])+struct.pack('>H',len(d))
    s.sendall(hdr+m+bytes(x^m[i%4] for i,x in enumerate(d)))
def recv():
    def t(n):
        while len(r[0])<n: r[0]+=s.recv(65536)
        o,r[0]=r[0][:n],r[0][n:]; return o
    _,b1=t(2); l=b1&127
    if l==126: l=struct.unpack('>H',t(2))[0]
    elif l==127: l=struct.unpack('>Q',t(8))[0]
    return t(l)
send({'op':'hello','version':1}); c=json.loads(recv()); print('hello',c); cid=c['connection_id']
reqid='con-'+str(time.time_ns())
c=httpc.HTTPConnection(host,80,timeout=20)
body=json.dumps({'request_id':reqid}).encode()
c.request('POST','/api/v1/target/connect',body=body,headers={'Content-Type':'application/json','X-MagicLink-Connection':cid,'X-MagicLink-Request':reqid})
q=c.getresponse(); print('connect hdr+body',q.status,q.read().decode('utf-8','replace')[:200]); c.close()
time.sleep(1.0)
import urllib.request
print('status',json.loads(urllib.request.urlopen('http://'+host+'/api/v1/status',timeout=5).read())['target_state'])
s.close()
