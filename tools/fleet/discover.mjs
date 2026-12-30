#!/usr/bin/env node
/* MagicLink fleet discovery on a PC.
 *
 * Listens for the board UDP beacons on port 42525, sends a QUERY to make every
 * board answer immediately, and maintains a table keyed by the stable device
 * id (Wi-Fi STA MAC) and the persistent car label.
 *
 *   node tools/fleet/discover.mjs              # 3 s scan, human table
 *   node tools/fleet/discover.mjs --json       # machine readable
 *   node tools/fleet/discover.mjs --timeout 5  # seconds to listen
 *   node tools/fleet/discover.mjs --watch      # keep listening, update on beacons
 */
import dgram from 'node:dgram';
import os from 'node:os';
import {fileURLToPath} from 'node:url';
import {resolve} from 'node:path';

export const FLEET_PORT = 42525;

export function parsePacket(text) {
  if (!text || !text.startsWith('MAGICLINK/1 ')) return null;
  const tail = text.slice(12);
  const space = tail.indexOf(' ');
  const kind = space >= 0 ? tail.slice(0, space) : tail;
  if (kind !== 'BEACON' && kind !== 'REPLY') return null;
  const fields = {};
  if (space >= 0) {
    for (const token of tail.slice(space + 1).split(' ')) {
      const eq = token.indexOf('=');
      if (eq > 0) fields[token.slice(0, eq)] = token.slice(eq + 1);
    }
  }
  if (!fields.boot || !fields.ip) return null;
  return {
    kind,
    boot_id: fields.boot,
    dev_id: fields.dev ?? '',
    car: fields.car && fields.car !== '-' ? fields.car : '',
    name: fields.name ?? '',
    version: fields.ver ?? '',
    ip: fields.ip,
    tag: fields.tag ?? '',
  };
}

/* A collection of boards seen within `ttlMs`. Same dev_id replaces the entry so
 * a rebooted car never produces duplicates. */
export class FleetTable {
  constructor({ttlMs = 9000, clock = () => Date.now()} = {}) {
    this.ttlMs = ttlMs;
    this.clock = clock;
    this.nodes = new Map();
  }
  note(node) {
    const key = node.dev_id || node.boot_id;
    this.nodes.set(key, {...node, last_seen: this.clock()});
    this.prune();
  }
  prune() {
    const now = this.clock();
    for (const [key, node] of this.nodes)
      if (now - node.last_seen > this.ttlMs) this.nodes.delete(key);
  }
  list() {
    this.prune();
    return [...this.nodes.values()].sort((a, b) => a.car.localeCompare(b.car) || a.dev_id.localeCompare(b.dev_id));
  }
  /* Resolve by (case-insensitive) car label, dev_id, boot_id or IP. */
  find(target) {
    if (!target) return null;
    const wanted = String(target).toLowerCase();
    for (const node of this.list()) {
      if ([node.car, node.dev_id, node.boot_id, node.ip].some(v => v && v.toLowerCase() === wanted)) return node;
    }
    /* Prefix match on dev_id / boot_id is useful when only part of a hex id is known. */
    const prefix = this.list().filter(n => n.dev_id.toLowerCase().startsWith(wanted) || n.boot_id.toLowerCase().startsWith(wanted));
    return prefix.length === 1 ? prefix[0] : null;
  }
}

export function buildQuery(bootId, devId, tag = 'pc') {
  return `MAGICLINK/1 QUERY boot=${bootId} dev=${devId} tag=${tag}`;
}

export function pcIdentity() {
  const interfaces = os.networkInterfaces();
  const addresses = [];
  for (const entries of Object.values(interfaces)) {
    for (const entry of entries ?? []) {
      if (entry.family === 'IPv4' && !entry.internal) addresses.push(entry.address);
    }
  }
  const seed = addresses.join('|') || 'pc';
  let hash = 0;
  for (const ch of seed) hash = (Math.imul(hash, 31) + ch.charCodeAt(0)) >>> 0;
  const hex = (value, width) => (value >>> 0).toString(16).padStart(width, '0');
  const now = Date.now() >>> 0;
  const dev = (hex(hash, 8) + hex(now, 8)).slice(0, 16);
  const boot = hex(now, 8) + dev.slice(0, 8);
  return {boot, dev, addresses};
}

/* Scan for `timeoutMs`; resolve with the list of nodes discovered.
 *
 * `address` pins the local bind address (default all interfaces) and
 * `targets` overrides where QUERYs are sent (default: global + directed
 * broadcasts). Both exist so the same code path can be exercised on loopback
 * in host tests without touching a real fleet LAN. */
export function discover({timeoutMs = 3000, port = FLEET_PORT, onBeacon, watch = false, address, targets, socket: injected, bindPort = port, reuseAddr = true} = {}) {
  const table = new FleetTable();
  const socket = injected ?? dgram.createSocket({type: 'udp4', reuseAddr});
  const identity = pcIdentity();
  return new Promise((resolve, reject) => {
    let timer;
    let repeat;
    const finish = () => {
      if (timer) clearTimeout(timer);
      if (repeat) clearInterval(repeat);
      try { socket.close(); } catch {}
      resolve(table.list());
    };
    socket.on('error', err => {
      /* Report bind errors instead of throwing as an uncaught exception. */
      reject(err);
    });
    socket.on('message', (data, rinfo) => {
      const node = parsePacket(data.toString('utf8').trim());
      if (!node) return;
      /* Payload ip= wins; fall back to the UDP sender when a board omitted it. */
      if (!node.ip) node.ip = rinfo.address;
      table.note(node);
      if (onBeacon) onBeacon(node);
    });
    const onBound = () => {
      try { socket.setBroadcast(true); } catch {}
      const query = buildQuery(identity.boot, identity.dev);
      const sendTo = host => {
        const buf = Buffer.from(query);
        socket.send(buf, 0, buf.length, port, host, () => {});
      };
      const destinations = targets ?? ['255.255.255.255', ...identity.addresses.map(a => {
        const parts = a.split('.');
        if (parts.length !== 4) return null;
        parts[3] = '255';
        return parts.join('.');
      }).filter(Boolean)];
      for (const host of destinations) sendTo(host);
      if (watch) {
        repeat = setInterval(() => sendTo(destinations[0]), 2000);
        socket.once('close', () => clearInterval(repeat));
      } else {
        timer = setTimeout(finish, timeoutMs);
      }
    };
    if (address) socket.bind(bindPort, address, onBound);
    else socket.bind(bindPort, onBound);
  });
}

function humanTable(nodes) {
  if (!nodes.length) return '(no MagicLink boards discovered)';
  const columns = ['car', 'dev_id', 'ip', 'name', 'version', 'boot_id'];
  const rows = nodes.map(n => ({car: n.car || '-', dev_id: n.dev_id, ip: n.ip, name: n.name, version: n.version, boot_id: n.boot_id}));
  const widths = columns.map(k => Math.max(k.length, ...rows.map(r => String(r[k]).length)));
  const line = row => columns.map((k, i) => String(row[k]).padEnd(widths[i])).join('  ');
  return [line(Object.fromEntries(columns.map(k => [k, k]))), ...rows.map(line)].join('\n');
}

function runCli() {
  const args = process.argv.slice(2);
  const json = args.includes('--json');
  const watch = args.includes('--watch');
  const timeoutIndex = args.indexOf('--timeout');
  const timeoutMs = timeoutIndex >= 0 ? Number(args[timeoutIndex + 1]) * 1000 : 3000;
  if (watch) {
    const table = new FleetTable();
    let announced = false;
    discover({
      watch: true,
      onBeacon(node) {
        table.note(node);
        if (json) console.log(JSON.stringify(table.list()));
        else {
          if (announced) process.stdout.write('\n');
          announced = true;
          console.log(new Date().toISOString() + '\n' + humanTable(table.list()));
        }
      },
    }).catch(err => { console.error('fleet discovery failed:', err.message); process.exitCode = 1; });
  } else {
    discover({timeoutMs}).then(nodes => {
      console.log(json ? JSON.stringify(nodes, null, 2) : humanTable(nodes));
    }).catch(err => { console.error('fleet discovery failed:', err.message); process.exitCode = 1; });
  }
}

const mainPath = process.argv[1] ? resolve(process.argv[1]) : '';
if (mainPath && fileURLToPath(import.meta.url).toLowerCase() === mainPath.toLowerCase()) runCli();
