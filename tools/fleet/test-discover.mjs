#!/usr/bin/env node
/* Host-side checks for the fleet discovery parser/table and the board
 * lease-gated mutation behavior (against a tiny fake HTTP server). These tests
 * do not need hardware: discovery is a pure UDP protocol and the lease gate is
 * exercised by a stand-in server that mirrors the firmware's 200/409 rules. */
import assert from 'node:assert/strict';
import dgram from 'node:dgram';
import http from 'node:http';
import {FleetTable, parsePacket, buildQuery, discover} from './discover.mjs';
import {BoardSession} from './lib.mjs';

const beacon = (boot, dev, car, ip) =>
  `MAGICLINK/1 BEACON boot=${boot} dev=${dev} car=${car} name=magiclink ver=1.2.3 ip=${ip} tag=fleet`;

// --- packet parser -----------------------------------------------------------
assert.deepEqual(parsePacket(beacon('0123456789abcdef', 'aabbccddeeff0011', 'A12', '192.168.4.1')), {
  kind: 'BEACON', boot_id: '0123456789abcdef', dev_id: 'aabbccddeeff0011', car: 'A12',
  name: 'magiclink', version: '1.2.3', ip: '192.168.4.1', tag: 'fleet',
});
assert.equal(parsePacket(beacon('0123456789abcdef', 'd', '-', '1.2.3.4')).car, '', 'placeholder car becomes empty');
assert.equal(parsePacket('MAGICLINK/1 QUERY boot=1 dev=2'), null, 'queries are not nodes');
assert.equal(parsePacket('MAGICLINK/1 BEACON boot=1'), null, 'ip is required');
assert.equal(parsePacket('hello'), null);

// --- table + lookup ----------------------------------------------------------
const clock = {now: 1000};
const table = new FleetTable({ttlMs: 9000, clock: () => clock.now});
table.note(parsePacket(beacon('0000000000000001', 'aabb', 'B2', '192.168.4.2')));
table.note(parsePacket(beacon('0000000000000002', 'ccdd', 'A1', '192.168.4.3')));
assert.deepEqual(table.list().map(n => n.car), ['A1', 'B2'], 'sorted by car');
assert.equal(table.find('a1').ip, '192.168.4.3', 'case-insensitive car label');
assert.equal(table.find('ccdd').car, 'A1', 'dev id');
assert.equal(table.find('0000000000000001').car, 'B2', 'boot id');
assert.equal(table.find('192.168.4.2').car, 'B2', 'ip');
assert.equal(table.find('cd'), null, 'ambiguous dev prefix');
assert.equal(table.find('ccd').car, 'A1', 'unique dev prefix');
// reboot replaces the old boot id for the same dev id
clock.now = 5000;
table.note(parsePacket(beacon('0000000000009999', 'aabb', 'B2', '192.168.4.2')));
assert.equal(table.list().find(n => n.dev_id === 'aabb').boot_id, '0000000000009999');
assert.equal(table.list().filter(n => n.dev_id === 'aabb').length, 1);
// ttl expiry
clock.now = 15000;
assert.equal(table.list().length, 0, 'expired after ttl');

assert.match(buildQuery('a', 'b'), /^MAGICLINK\/1 QUERY boot=a dev=b/);

// --- fake fleet LAN ----------------------------------------------------------
// A fake board listens on an OS-assigned loopback UDP port and answers a QUERY
// with a REPLY to the sender, which exercises discover()'s send/receive path.
const board = dgram.createSocket('udp4');
const fakePort = await new Promise((resolve, reject) => {
  board.once('error', reject);
  board.bind(0, '127.0.0.1', () => resolve(board.address().port));
});
let receivedQuery = null;
board.on('message', (data, rinfo) => {
  const text = data.toString();
  if (!text.startsWith('MAGICLINK/1 QUERY ')) return;
  receivedQuery = text;
  const reply = beacon('12345678abcdef01', '0102030405060708', 'Z9', '192.168.4.77');
  const buf = Buffer.from(reply);
  board.send(buf, 0, buf.length, rinfo.port, rinfo.address);
});
const nodes = await discover({timeoutMs: 800, port: fakePort, bindPort: 0, address: '127.0.0.1', targets: ['127.0.0.1']});
assert.equal(nodes.length, 1, 'fake board must answer within the scan');
assert.equal(nodes[0].car, 'Z9');
assert.equal(nodes[0].ip, '192.168.4.77');
assert.match(receivedQuery ?? '', /MAGICLINK\/1 QUERY boot=[0-9a-f]{8,16} dev=[0-9a-f]{16}/);
await new Promise(resolve => board.close(resolve));
console.log('PASS discovery: parser, ttl table, lookup, fake-board query/reply');

// --- lease gate via a stand-in board server ----------------------------------
// Mirrors components/magiclink_services: a mutation route requires a live
// connection and, while a lease is held, the matching X-MagicLink-Lease header.
const state = {connection: '0123456789abcdef', lease: null};
const server = http.createServer((req, res) => {
  const send = (status, body) => {
    res.writeHead(status, {'Content-Type': 'application/json'});
    res.end(JSON.stringify(body));
  };
  const path = req.url;
  if (req.method !== 'GET' && path !== '/api/v1/stream') {
    if (req.headers['x-magiclink-connection'] !== state.connection)
      return send(409, {error: {code: 'control_required', message: 'A live control connection is required'}});
    if (path.startsWith('/api/v1/fleet/lease') && req.method === 'POST') {
      const body = JSON.parse(req.body ?? '{}');
      if (state.lease && state.lease !== body.owner) return send(409, {status: 'busy', holder: state.lease, remaining_ms: 1000});
      state.lease = body.owner;
      return send(200, {status: 'granted', owner: body.owner, lease_seconds: body.seconds});
    }
  }
  if (req.method === 'POST' && path.endsWith('/lease')) return send(405, {});
  if (state.lease && req.headers['x-magiclink-lease'] !== state.lease) {
    return send(409, {error: {code: 'lease_required', details: {holder: state.lease}}});
  }
  if (req.method === 'POST' && path === '/api/v1/target/halt') return send(200, {ok: true});
  if (req.method === 'DELETE' && path === '/api/v1/fleet/lease') {
    state.lease = null;
    return send(200, {status: 'released'});
  }
  return send(200, {ok: true});
});
await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
const base = `http://127.0.0.1:${server.address().port}`;
const session = new BoardSession(base);
session.connectionId = state.connection;
assert.equal((await session.get('/status')).ok, true, 'GET is not lease-gated');
assert.equal((await session.post('/target/halt')).ok, true, 'no lease -> mutation allowed');
// a lease taken out-of-band now blocks a caller without the header
state.lease = 'tuner-1';
const blocked = await session.request('/target/halt', {method: 'POST', body: {}, expect: null});
assert.equal(blocked.status, 409);
assert.equal(blocked.json().error.code, 'lease_required');
assert.equal(blocked.json().error.details.holder, 'tuner-1');
// the holder succeeds when the session carries the lease header
const holder = new BoardSession(base, {lease: 'tuner-1'});
holder.connectionId = state.connection;
assert.equal((await holder.post('/target/halt')).ok, true);
// a conflicting lease request reports the holder
const conflict = await session.reserveLease('tuner-2', 30);
assert.equal(conflict.ok, false);
assert.equal(conflict.body.status, 'busy');
assert.equal(conflict.body.holder, 'tuner-1');
// releasing clears the gate
await holder.releaseLease('tuner-1');
state.lease = null;
assert.equal((await session.post('/target/halt')).ok, true);
await new Promise(resolve => server.close(resolve));
console.log('PASS lease gate: control header, holder-only mutation, busy conflict, release');
