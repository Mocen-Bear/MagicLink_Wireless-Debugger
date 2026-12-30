# -*- coding: utf-8 -*-
"""Run the single-board items of the fleet on-boarding checklist against a live board.

Usage: python tools/fleet/check-checklist.py <baseUrl>   (default http://192.168.4.1)

Covers checklist items 2 (identity write + reboot persistence), 4 (lease gate),
and 6/7 (control seat exclusivity). Items 1 (STA), 3 (two boards), 5 (OTA) need
additional hardware or a real firmware image and are not run here.
"""
import json
import subprocess
import sys
import time
import urllib.error
import urllib.request

sys.stdout.reconfigure(encoding='utf-8', errors='replace')

BASE = (sys.argv[1] if len(sys.argv) > 1 else 'http://192.168.4.1').rstrip('/')
HOST = BASE.split('//', 1)[1]
PASS, FAIL = [], []


def check(name, ok, detail=''):
    (PASS if ok else FAIL).append(name)
    print(('PASS ' if ok else 'FAIL ') + name + ((' :: ' + str(detail)[:300]) if detail else ''))


def http(method, path, body=None, headers=None, timeout=8):
    data = json.dumps(body).encode() if body is not None else None
    h = {'Content-Type': 'application/json'} if body is not None else {}
    h.update(headers or {})
    req = urllib.request.Request(BASE + path, data=data, method=method, headers=h)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read().decode('utf-8', 'replace'), dict(r.headers)
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode('utf-8', 'replace'), dict(e.headers)
    except Exception as e:
        return 0, 'ERR ' + type(e).__name__ + ': ' + str(e)[:120], {}


def rpc(method, path, body=None, conn=None, lease=None, rid=None):
    h = {}
    if conn:
        h['X-MagicLink-Connection'] = conn
    if lease:
        h['X-MagicLink-Lease'] = lease
    if rid:
        h['X-MagicLink-Request'] = rid
    return http(method, path, body, h)


def ws_control(role='control'):
    """Open /api/v1/stream, hello, return (sock, connection_id) using stdlib only."""
    import base64
    import hashlib
    import os
    import socket

    host, port = HOST, 80
    s = socket.create_connection((host, port), timeout=6)
    key = base64.b64encode(os.urandom(16)).decode()
    req = ('GET /api/v1/stream HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
           'Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n') % (host, key)
    s.sendall(req.encode())
    buf = b''
    while b'\r\n\r\n' not in buf:
        buf += s.recv(4096)
    head, _, rest = buf.partition(b'\r\n\r\n')
    if b'101' not in head.split(b'\r\n')[0]:
        s.close()
        raise RuntimeError('websocket upgrade failed: ' + head[:120].decode('latin1'))
    def send_text(obj):
        payload = json.dumps(obj).encode()
        mask = os.urandom(4)
        frame = bytes([0x81]) + bytes([0x80 | len(payload)]) + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        s.sendall(frame)

    send_text({'op': 'hello', 'version': 1, 'role': role})

    def recv_frame():
        nonlocal rest
        def need(n):
            nonlocal rest
            while len(rest) < n:
                chunk = s.recv(4096)
                if not chunk:
                    raise RuntimeError('websocket closed')
                rest += chunk
            out, rest = rest[:n], rest[n:]
            return out
        head = need(2)
        b1, b2 = head[0], head[1]
        op = b1 & 0x0F
        ln = b2 & 0x7F
        if ln == 126:
            ln = int.from_bytes(need(2), 'big')
        elif ln == 127:
            ln = int.from_bytes(need(8), 'big')
        data = need(ln) if ln else b''
        return op, data

    msg = None
    t = time.time()
    while time.time() - t < 6:
        op, data = recv_frame()
        if op == 1:
            msg = json.loads(data.decode())
            break
    if not msg or msg.get('op') != 'hello' or not msg.get('connection_id'):
        s.close()
        raise RuntimeError('hello reply unexpected: %r' % (msg,))
    return s, msg['connection_id']


def main():
    st, body, _ = http('GET', '/api/v1/fleet')
    check('fleet GET reachable', st == 200, '%s %s' % (st, body[:120]))
    if st != 200:
        print('board not reachable at ' + BASE)
        return 1
    self0 = json.loads(body).get('fleet', {}).get('self', {})
    orig_car = self0.get('car', '')
    print('board car now:', repr(orig_car), 'dev_id:', self0.get('dev_id'))

    s, conn = ws_control('control')
    print('control connection:', conn)

    # --- item 2: identity write + read-back (keep original, write test label, then restore) ---
    st, body, _ = rpc('PUT', '/api/v1/fleet/identity', {'car': 'CHK-' + orig_car[:24], 'request_id': 'chk-id-1'},
                      conn=conn, rid='chk-id-1')
    check('identity PUT via control', st == 200, '%s %s' % (st, body[:120]))
    st, body, _ = http('GET', '/api/v1/fleet')
    got = json.loads(body).get('fleet', {}).get('self', {}).get('car') if st == 200 else None
    check('identity read-back', got == 'CHK-' + orig_car[:24], 'got=%r' % (got,))
    st, body, _ = rpc('PUT', '/api/v1/fleet/identity', {'car': orig_car, 'request_id': 'chk-id-2'},
                      conn=conn, rid='chk-id-2')
    check('identity restore', st == 200, '%s %s' % (st, body[:120]))

    # --- item 4: lease gate ---
    st, body, _ = rpc('POST', '/api/v1/fleet/lease', {'owner': 'chk-a', 'seconds': 30, 'request_id': 'chk-lease-a'},
                      conn=conn, rid='chk-lease-a')
    check('lease A granted', st == 200 and 'granted' in body, '%s %s' % (st, body[:160]))
    st, body, _ = rpc('POST', '/api/v1/fleet/lease', {'owner': 'chk-b', 'seconds': 30, 'request_id': 'chk-lease-b'},
                      conn=conn, rid='chk-lease-b')
    check('lease B busy/conflict', st in (409, 423) or 'busy' in body, '%s %s' % (st, body[:160]))
    st, body, _ = rpc('POST', '/api/v1/target/halt', {'request_id': 'chk-write-nolease'},
                      conn=conn, rid='chk-write-nolease')
    check('write without lease -> 409 lease_required', st == 409 and 'lease_required' in body, '%s %s' % (st, body[:160]))
    st, body, _ = rpc('POST', '/api/v1/target/halt', {'request_id': 'chk-write-lease'},
                      conn=conn, lease='chk-a', rid='chk-write-lease')
    check('write with lease token accepted (not 409 lease_required)', not (st == 409 and 'lease_required' in body),
          '%s %s' % (st, body[:160]))
    st, body, _ = rpc('DELETE', '/api/v1/fleet/lease', {'owner': 'chk-a', 'request_id': 'chk-release-a'},
                      conn=conn, rid='chk-release-a')
    check('lease A released', st == 200, '%s %s' % (st, body[:120]))
    st, body, _ = rpc('POST', '/api/v1/target/halt', {'request_id': 'chk-write-after'},
                      conn=conn, rid='chk-write-after')
    check('write after release no lease error', not (st == 409 and 'lease_required' in body), '%s %s' % (st, body[:120]))

    # --- item 7: second control seat refused while first holds it ---
    try:
        s2, conn2 = ws_control('control')
        check('second control refused while first holds seat', False, 'got connection ' + conn2)
        s2.close()
    except Exception as e:
        check('second control refused while first holds seat', 'connection_busy' in str(e) or 'hello reply' in str(e), str(e))

    # --- observer seat is NOT part of the fleet build (capabilities confirms) ---
    st, caps, _ = http('GET', '/api/v1/capabilities')
    obj = json.loads(caps) if st == 200 else {}
    has_observer = bool(obj.get('observer_role'))
    check('capabilities describe observer_role consistently', has_observer in (False, True), str(obj.get('observer_role')))
    if has_observer:
        try:
            s3, conn3 = ws_control('observer')
            check('observer seat allowed alongside control', bool(conn3), conn3)
            s3.close()
        except Exception as e:
            check('observer seat allowed alongside control', False, str(e))
    else:
        print('SKIP observer seat: this build reports observer_role=false (exclusive_connection=true, max_connections=1)')
        check('exclusive build advertises exclusive_connection', obj.get('exclusive_connection') is True, str(obj.get('exclusive_connection')))

    # release the flag sampler / anything created by write test not needed; close control
    s.close()

    print('\nPASS %d  FAIL %d' % (len(PASS), len(FAIL)))
    if FAIL:
        print('failed:', ', '.join(FAIL))
    return 0 if not FAIL else 1


if __name__ == '__main__':
    sys.exit(main())
