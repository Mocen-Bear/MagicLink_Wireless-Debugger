// Subscribe to a MagicLink data source and print decoded output.
// Usage:
//   node scripts/api-stream.mjs [base] [source] [--seconds 5] [--format csv|justfloat]
//       [--columns 2] [--log] [--address 0x20000000 --period 10000 --type u32]
//       [--rtt-search 0x20000000:131072 | --rtt-fixed 0x20008000]
// source: uart/0/rx, rtt/up/0, rtt/up/1, memory (create sampler), memory/<id> (reuse)

// Self-contained minimal parser (Node cannot import web/src/streams.ts directly
// because it uses TypeScript parameter properties, which strip-only mode rejects).

function packet(buffer) {
  const d = new DataView(buffer);
  if (
    d.byteLength < 40 ||
    d.getUint16(0, true) !== 0x4c4d ||
    d.getUint8(2) !== 1 ||
    d.getUint16(6, true) !== 40 ||
    d.getUint32(36, true) !== 0 ||
    (d.getUint16(4, true) & ~1) !== 0 ||
    ![1, 2].includes(d.getUint8(3)) ||
    d.getUint32(32, true) !== d.byteLength - 40
  )
    throw Error('bad packet');
  return { kind: d.getUint8(3), id: d.getUint32(8, true), payload: new Uint8Array(buffer, 40) };
}

class RowParser {
  constructor(kind, columns, emit) {
    this.kind = kind;
    this.columns = columns;
    this.emit = emit;
    this.pending = new Uint8Array(0);
    this.line = '';
  }
  feed(bytes) {
    if (this.kind === 'csv') {
      this.line += new TextDecoder().decode(bytes);
      const lines = this.line.split('\n');
      this.line = lines.pop();
      for (const line of lines) {
        const fields = line.trim().split(',');
        if (
          fields.length === this.columns &&
          fields.every((x) => x.trim() !== '' && Number.isFinite(Number(x)))
        )
          this.emit(fields.map(Number));
      }
      return;
    }
    const all = new Uint8Array(this.pending.length + bytes.length);
    all.set(this.pending);
    all.set(bytes, this.pending.length);
    const tail = [0x00, 0x00, 0x80, 0x7f];
    let start = 0;
    for (let i = 0; i + 4 <= all.length; i++) {
      if (tail.every((b, k) => all[i + k] === b)) {
        const floats = [];
        const view = new DataView(all.buffer, all.byteOffset + start, i - start);
        for (let o = 0; o + 4 <= view.byteLength; o += 4) floats.push(view.getFloat32(o, true));
        if (floats.length === this.columns) this.emit(floats);
        start = i + 4;
        i = start - 1;
      }
    }
    this.pending = all.slice(start);
  }
}

const base = process.argv[2] ?? 'http://192.168.4.1';
const target = process.argv[3] ?? 'uart/0/rx';
const opt = {};
for (let i = 4; i < process.argv.length; i++) {
  const arg = process.argv[i];
  if (!arg.startsWith('--')) throw Error(`未知参数 ${arg}`);
  const value = process.argv[i + 1]?.startsWith('--') ? 'true' : process.argv[++i] ?? 'true';
  opt[arg.slice(2)] = value;
}
const seconds = Number(opt.seconds ?? 5);
const columns = Math.max(1, Math.min(64, Number(opt.columns ?? 1)));
const format = opt.format === 'justfloat' ? 'justfloat' : 'csv';
const wantsParse = opt.format !== undefined || Number(opt.columns ?? 1) > 1;
const sizes = { u8: 1, i8: 1, u16: 2, i16: 2, u32: 4, i32: 4, f32: 4, f64: 8 };
const valueType = opt.type ?? 'u32';
if (!(valueType in sizes)) throw Error(`不支持的 --type ${valueType}`);
const length = Number(opt.length ?? sizes[valueType]);

const ws = new WebSocket(base.replace('http', 'ws') + '/api/v1/stream');
ws.binaryType = 'arraybuffer';
const connection = await new Promise((resolve, reject) => {
  const timer = setTimeout(() => reject(Error('WebSocket 握手超时')), 8000);
  ws.onopen = () => ws.send(JSON.stringify({ op: 'hello', version: 1 }));
  ws.onerror = reject;
  ws.onmessage = (e) => {
    if (typeof e.data !== 'string') return;
    const m = JSON.parse(e.data);
    if (m.op === 'hello') {
      clearTimeout(timer);
      ws.onmessage = null;
      resolve(m.connection_id);
    } else if (m.op === 'error') {
      clearTimeout(timer);
      ws.onmessage = null;
      reject(Error(`设备拒绝连接：${m.error?.code ?? m.code}`));
    }
  };
});
console.log(`已取得控制权 ${connection}，来源 ${target}`);

let serial = 0;
async function api(path, method = 'GET', body, raw = false) {
  const headers = { 'X-MagicLink-Connection': connection };
  if (body !== undefined)
    headers['Content-Type'] = raw ? 'application/octet-stream' : 'application/json';
  if (method !== 'GET') headers['X-MagicLink-Request'] = `stream-${Date.now()}-${++serial}`;
  const r = await fetch(base + '/api/v1' + path, {
    method,
    headers,
    body: body === undefined ? undefined : raw ? body : JSON.stringify(body),
    signal: AbortSignal.timeout(15000)
  });
  const text = await r.text();
  if (!r.ok) throw Error(`${method} ${path} ${r.status} ${text}`);
  return r.headers.get('content-type')?.includes('application/json') ? JSON.parse(text) : text;
}

let source = target;
if (target.startsWith('rtt/') && (opt['rtt-search'] || opt['rtt-fixed'])) {
  const search = opt['rtt-search']
    ? { address: opt['rtt-search'].split(':')[0], length: Number(opt['rtt-search'].split(':')[1] ?? 131072) }
    : undefined;
  await api('/rtt/config', 'PUT', {
    enabled: true,
    control_block_address: opt['rtt-fixed'] ?? null,
    search,
    poll_period_us: 10000,
    channels: [
      { id: 0, usage: 'log' },
      { id: 1, usage: 'data' }
    ]
  });
  console.log(
    `RTT 已配置：${opt['rtt-fixed'] ? '固定控制块 ' + opt['rtt-fixed'] : '自动搜索 ' + opt['rtt-search']}`
  );
}
if (target === 'memory') {
  if (!opt.address) throw Error('memory 来源需要 --address');
  const status = await api('/status');
  if (status.target_state !== 'connected') throw Error('目标未连接：请先 POST /target/connect');
  const sampler = await api('/samplers', 'POST', {
    target_epoch: status.target_epoch,
    period_us: Number(opt.period ?? 10000),
    ranges: [{ id: 1, address: opt.address, length }]
  });
  source = sampler.source;
  console.log(`已创建采样器 ${sampler.sampler_id} → ${source}，周期 ${sampler.period_us} µs`);
}

const subscribed = new Promise((resolve, reject) => {
  const timer = setTimeout(() => reject(Error('订阅超时')), 8000);
  const onMessage = (e) => {
    if (typeof e.data !== 'string') return;
    const m = JSON.parse(e.data);
    if (m.op === 'subscribed') {
      clearTimeout(timer);
      ws.removeEventListener('message', onMessage);
      resolve(m.streams);
    } else if (m.op === 'error') {
      clearTimeout(timer);
      ws.removeEventListener('message', onMessage);
      reject(Error(`订阅失败：${m.error?.code ?? m.code}`));
    }
  };
  ws.addEventListener('message', onMessage);
});
ws.send(JSON.stringify({ op: 'subscribe', request_id: `sub-${Date.now()}`, sources: [source] }));
const maps = await subscribed;
const streamIds = new Map(maps.map((s) => [s.stream_id, s.source]));
console.log('订阅成功：', JSON.stringify(maps));

const parser = new RowParser(format, columns, (row) => console.log(`[data] ${row.join(',')}`));
let frames = 0;
function decodeMemory(bytes) {
  const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (d.byteLength < 4) return;
  const count = d.getUint32(0, true);
  const fn = {
    u8: () => d.getUint8(32),
    i8: () => d.getInt8(32),
    u16: () => d.getUint16(32, true),
    i16: () => d.getInt16(32, true),
    u32: () => d.getUint32(32, true),
    i32: () => d.getInt32(32, true),
    f32: () => d.getFloat32(32, true),
    f64: () => d.getFloat64(32, true)
  }[valueType];
  // Payload: u32 count, then per range { u32 id, u16 status, u16 rsvd,
  // u64 started, u64 duration, u32 length, data }.
  if (count >= 1 && d.getUint16(8, true) === 0 && d.getUint32(28, true) >= sizes[valueType])
    console.log(`[memory] ${valueType} = ${fn()}`);
  else
    console.log(`[memory] range 0 status=0x${d.getUint16(8, true).toString(16)} count=${count}`);
}
ws.addEventListener('message', (e) => {
  if (typeof e.data === 'string') {
    const m = JSON.parse(e.data);
    if (m.op) return;
    console.log(`[event] ${JSON.stringify(m)}`);
    if (m.event === 'stream.started' && typeof m.data?.source === 'string')
      streamIds.set(m.data.stream_id, m.data.source);
    return;
  }
  const p = packet(e.data);
  frames++;
  if (p.kind === 1) {
    if (opt.log === 'true' || !wantsParse) process.stdout.write(new TextDecoder().decode(p.payload));
    else parser.feed(p.payload);
  } else if (p.kind === 2) decodeMemory(p.payload);
});

await new Promise((resolve) => setTimeout(resolve, seconds * 1000));
console.log(`\n结束：收到 ${frames} 个数据帧`);
ws.close();
