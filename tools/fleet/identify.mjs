#!/usr/bin/env node
/* 按车号(car)或 dev_id 精准找到自己要调的那块板（痛点：多块板同时在场时 AI 认错板）。
 *
 * 用法:
 *   node tools/fleet/identify.mjs <car|dev_id> [--base <url1,url2,...,或自动从 UDP+DHCP 发现>]
 *   node tools/fleet/identify.mjs A车
 *   node tools/fleet/identify.mjs F78488
 *   node tools/fleet/identify.mjs --list            # 列出热点内能看到的全部 MagicLink 板（UDP 42525 广播 + /api/v1/fleet 交叉核对）
 *   node tools/fleet/identify.mjs A车 --json        # 机器可读，给 AI 直接吃
 *
 * 匹配逻辑（严格）:
 *   1. 先收集候选: 命令行给的 base + UDP 发现到的 ip + 本机 ARP 邻居里的 10.x 段（可选）。
 *   2. 对每个候选 GET http://<ip>/api/v1/fleet，读取 fleet.self.car 与 fleet.self.dev_id。
 *   3. 先按 car 精确匹配；car 为空时按 dev_id 匹配。
 *      · 命中 1 个 -> 输出唯一 ip + dev_id + car + boot_id + 版本号。
 *      · 命中 0 个 -> 非 0 退出，并列出全部在场板的 car/dev_id 供核对（防认错）。
 *      · 命中 >1 个 -> 非 0 退出并指出车号重复，必须人工消歧。
 *   4. 输出里同时带 boot_id，方便调用方再核一次是不是同一块板（重启会变）。
 */
import dgram from 'node:dgram';
import { argv } from 'node:process';

const FLEET_PORT = 42525;

function parseArgs() {
  const args = argv.slice(2);
  const opts = { target: null, bases: [], json: false, list: false, timeout: 3 };
  for (let i = 0; i < args.length; i++) {
    const a = args[i];
    if (a === '--json') opts.json = true;
    else if (a === '--list') opts.list = true;
    else if (a === '--base') { opts.bases = String(args[++i] ?? '').split(',').filter(Boolean); }
    else if (a === '--timeout') opts.timeout = Number(args[++i]) || 3;
    else if (!opts.target) opts.target = a;
  }
  return opts;
}

/* 用 UDP 信令收一遍 BEACON/REPLY，得到热点内所有板的 ip/dev_id/car。 */
function discover(timeoutS) {
  return new Promise((resolve) => {
    const sock = dgram.createSocket({ type: 'udp4', reuseAddr: true });
    const found = new Map();
    const seen = (msg) => {
      const text = msg.toString('utf8');
      if (!text.startsWith('MAGICLINK/1 ')) return;
      const fields = {};
      for (const token of text.slice(12).split(' ')) {
        const eq = token.indexOf('=');
        if (eq > 0) fields[token.slice(0, eq)] = token.slice(eq + 1);
      }
      if (fields.ip) found.set(fields.ip, { ip: fields.ip, dev_id: fields.dev ?? '', car: fields.car ?? '', kind: text.slice(12, text.indexOf(' ')) });
    };
    sock.on('message', seen);
    sock.bind(FLEET_PORT, () => {
      sock.setBroadcast(true);
      // 主动 QUERY，让所有板立刻答复
      const q = Buffer.from('MAGICLINK/1 QUERY boot=0000000000000000 dev=ffffffffffffffff');
      sock.send(q, 0, q.length, FLEET_PORT, '255.255.255.255', () => {});
    });
    setTimeout(() => { try { sock.close(); } catch {} resolve([...found.values()]); }, timeoutS * 1000);
  });
}

async function probe(base) {
  const tryFetch = async (p) => {
    try {
      const r = await fetch(base.replace(/\/$/, '') + p, { signal: AbortSignal.timeout(4000) });
      if (!r.ok) return null;
      return await r.json();
    } catch { return null; }
  };
  const fleet = await tryFetch('/api/v1/fleet');
  const net = await tryFetch('/api/v1/network');
  const status = await tryFetch('/api/v1/status');
  const self = fleet?.fleet?.self ?? fleet?.self ?? fleet ?? null;
  return {
    base,
    ip: (base.match(/\/\/([\d.]+)/) ?? [])[1] ?? base,
    car: self?.car ?? '',
    dev_id: self?.dev_id ?? net?.device_id ?? '',
    boot_id: (fleet?.fleet?.boot_id ?? fleet?.boot_id ?? status?.boot_id ?? '').toString(),
    version: self?.version ?? '',
    reachable: !!(fleet || net || status),
  };
}

const opts = parseArgs();
if (!opts.target && !opts.list) {
  console.error('用法: node tools/fleet/identify.mjs <car|dev_id> [--base ip1,ip2] | --list [--json]');
  process.exit(2);
}

const discovered = await discover(opts.timeout);
const pre = new Set(discovered.map((d) => d.ip));
for (const b of opts.bases) pre.add(b.match(/\/\/([\d.]+)/)?.[1] ?? b);

const candidates = [];
for (const ip of pre) {
  const base = ip.includes('://') ? ip : 'http://' + ip;
  const info = await probe(base);
  if (info.reachable) candidates.push(info);
}
// 把 UDP 发现里还没有 HTTP 的也带上
const table = candidates.map((c) => ({
  ip: c.ip,
  car: c.car || discovered.find((d) => d.ip === c.ip)?.car || '',
  dev_id: c.dev_id || discovered.find((d) => d.ip === c.ip)?.dev_id || '',
  base: c.base,
  boot_id: c.boot_id,
  version: c.version,
}));

table.sort((a, b) => (a.car || '~').localeCompare(b.car || '~'));

if (opts.list) {
  if (opts.json) console.log(JSON.stringify({ boards: table }, null, 2));
  else {
    console.log('在场 MagicLink 板（共 %d）:', table.length);
    for (const b of table) console.log(`  car=${b.car || '(未设)'}  dev_id=${b.dev_id}  ip=${b.ip}  base=${b.base}  boot=${b.boot_id}`);
  }
  process.exit(0);
}

const t = opts.target;
const byCar = table.filter((b) => b.car && b.car === t);
const byDev = table.filter((b) => b.dev_id && (b.dev_id === t || b.dev_id.toLowerCase() === t.toLowerCase()));
let hits = byCar.length ? byCar : byDev;

if (hits.length === 1) {
  const b = hits[0];
  if (opts.json) console.log(JSON.stringify({ matched: true, base: b.base, ip: b.ip, car: b.car, dev_id: b.dev_id, boot_id: b.boot_id, version: b.version, all: table }, null, 2));
  else console.log(JSON.stringify({ matched: true, base: b.base, ip: b.ip, car: b.car, dev_id: b.dev_id, boot_id: b.boot_id, version: b.version }));
  process.exit(0);
}

if (hits.length > 1) {
  console.error(`!! 车号/ID="${t}" 命中 ${hits.length} 块板，车号重复，拒绝猜测:`);
  for (const b of hits) console.error(`   ip=${b.ip} dev_id=${b.dev_id} car=${b.car} boot=${b.boot_id}`);
  process.exit(3);
}

console.error(`!! 没找到 car/dev_id = "${t}" 的板。当前在场可选项:`);
for (const b of table) console.error(`   car=${b.car || '(未设)'}  dev_id=${b.dev_id}  ip=${b.ip}  boot=${b.boot_id}`);
if (!table.length) console.error('   （UDP 发现为空：手机热点可能屏蔽了组播/广播，请用 --base 指定已知 IP 再试）');
process.exit(1);
