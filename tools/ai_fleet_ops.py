#!/usr/bin/env python3
"""MagicLink-Fleet AI operation helper (reference client).

Implements the whole loop described in docs/FLEET-AI-OPERATIONS.md:
  discover/identify -> take control (WS hello) -> observe -> OTA -> GDB hint -> release.

Usage (stdlib only, needs Python 3.8+ and the `websockets` package for WS):
  python tools/ai_fleet_ops.py identify --host <ip>
  python tools/ai_fleet_ops.py watch    --host <ip> [--seconds 30]
  python tools/ai_fleet_ops.py ota      --host <ip> --bin build/magiclink.bin
  python tools/ai_fleet_ops.py gdb      --host <ip> [--elf build/magiclink.elf]

This is a thin reference script: the AI is expected to call the HTTP/WS APIs
directly. It exists so the workflow is runnable without hand-written curl.
"""
import argparse
import asyncio
import hashlib
import json
import sys
import urllib.request
import urllib.error


def http_json(url, timeout=5):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return json.loads(r.read().decode("utf-8"))


def cmd_identify(args):
    base = f"http://{args.host}"
    net = http_json(base + "/api/v1/network")
    print(json.dumps(net, indent=2))
    want = args.device_id
    if want and net.get("device_id", "").upper() != want.upper():
        print(f"DEVICE MISMATCH: want {want} got {net.get('device_id')}", file=sys.stderr)
        sys.exit(2)
    sta = net.get("sta", {})
    print("sta.connected =", sta.get("connected"), "sta.ip =", sta.get("ip"))
    return net



def _ota_headers(conn_id, digest, lease):
    headers = {
        "Content-Type": "application/octet-stream",
        "X-MagicLink-Connection": conn_id,
        "X-MagicLink-Request": "ai-ota-" + digest[:12],
        "X-MagicLink-SHA256": digest,
    }
    if lease:
        headers["X-MagicLink-Lease"] = lease
    return headers


def cmd_ota(args):
    asyncio.run(_ota_session(args))


async def _ota_session(args):
    import websockets  # pip install websockets
    bin_path = args.bin
    with open(bin_path, "rb") as f:
        data = f.read()
    digest = hashlib.sha256(data).hexdigest()
    base = f"http://{args.host}"
    # The board requires a live control WS connection while the OTA request is
    # in flight, so keep the socket open for the whole transaction.
    async with websockets.connect(f"ws://{args.host}/api/v1/stream", max_size=None) as ws:
        await ws.send(json.dumps({"op": "hello", "version": 1, "role": "control"}))
        raw = await asyncio.wait_for(ws.recv(), timeout=5)
        msg = json.loads(raw)
        if msg.get("op") != "hello" or not msg.get("connection_id"):
            print(f"control hello failed: {msg}", file=sys.stderr)
            sys.exit(1)
        conn_id = msg["connection_id"]
        req = urllib.request.Request(
            base + "/api/v1/ota",
            data=data,
            method="POST",
            headers=_ota_headers(conn_id, digest, args.lease),
        )
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                print("OTA response:", r.status, r.read().decode("utf-8", "replace"))
        except urllib.error.HTTPError as e:
            body = e.read().decode("utf-8", "replace")
            print("OTA failed:", e.code, body, file=sys.stderr)
            if e.code == 409 and "lease_required" in body and not args.lease:
                print("Hint: another client holds this board; retry with --lease <owner> or release the lease first.", file=sys.stderr)
            sys.exit(1)


async def _ws_session(host, role, seconds, on_event=None):
    import websockets  # pip install websockets
    uri = f"ws://{host}/api/v1/stream"
    async with websockets.connect(uri, max_size=None) as ws:
        await ws.send(json.dumps({"op": "hello", "version": 1, "role": role}))
        hello = None
        end = asyncio.get_event_loop().time() + seconds if seconds else None
        while True:
            if end and asyncio.get_event_loop().time() >= end:
                break
            try:
                raw = await asyncio.wait_for(ws.recv(), timeout=1.0)
            except asyncio.TimeoutError:
                continue
            msg = json.loads(raw)
            if hello is None and msg.get("op") == "hello":
                hello = msg
            if on_event is not None:
                on_event(msg)
            if on_event is None:
                print(json.dumps(msg, ensure_ascii=False))
    return hello


def get_control_id(host):
    async def run():
        import websockets
        async with websockets.connect(f"ws://{host}/api/v1/stream", max_size=None) as ws:
            await ws.send(json.dumps({"op": "hello", "version": 1, "role": "control"}))
            raw = await asyncio.wait_for(ws.recv(), timeout=5)
            msg = json.loads(raw)
            if msg.get("op") != "hello":
                raise RuntimeError(f"unexpected hello reply: {msg}")
            return msg
    try:
        msg = asyncio.run(run())
    except Exception as e:
        print("control hello failed:", e, file=sys.stderr)
        sys.exit(1)
    # The board echoes the connection id as `connection_id` (magiclink_services.c hello reply).
    conn_id = msg.get("connection_id")
    if not conn_id:
        print(f"hello reply has no connection id: {msg}", file=sys.stderr)
        sys.exit(1)
    return conn_id


def cmd_watch(args):
    asyncio.run(_ws_session(args.host, "observer", args.seconds))


def cmd_gdb(args):
    print("Connect GDB to the board:")
    print(f"  xtensa-esp32s3-elf-gdb {args.elf or 'build/magiclink.elf'}")
    print(f"  (gdb) target remote {args.host}:3333")
    print("Note: debugging takes the maintenance lock; OTA is rejected while GDB is attached.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("identify")
    a.add_argument("--host", required=True)
    a.add_argument("--device-id")
    a.set_defaults(func=cmd_identify)
    w = sub.add_parser("watch")
    w.add_argument("--host", required=True)
    w.add_argument("--seconds", type=int, default=30)
    w.set_defaults(func=cmd_watch)
    o = sub.add_parser("ota")
    o.add_argument("--host", required=True)
    o.add_argument("--bin", required=True)
    o.add_argument("--lease", default=None, help="X-MagicLink-Lease owner (required if another client holds a fleet lease)")
    o.set_defaults(func=cmd_ota)
    g = sub.add_parser("gdb")
    g.add_argument("--host", required=True)
    g.add_argument("--elf")
    g.set_defaults(func=cmd_gdb)
    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
