// Flash an ARM ELF32 to the target through MagicLink over HTTP.
// Usage:
//   node scripts/api-flash.mjs [base] path/to/firmware.elf [--timeout 180]
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import {
  parseElf,
  normalizeFlashSegments,
  manifest
} from '../web/src/elf.ts';

const base = process.argv[2] ?? 'http://192.168.4.1';
const file = process.argv[3];
if (!file) throw Error('用法: node scripts/api-flash.mjs [base] firmware.elf');
const opt = {};
for (let i = 4; i < process.argv.length; i++) {
  const arg = process.argv[i];
  if (!arg.startsWith('--')) throw Error(`未知参数 ${arg}`);
  opt[arg.slice(2)] = process.argv[i + 1]?.startsWith('--') ? 'true' : process.argv[++i] ?? 'true';
}
const timeoutSeconds = Number(opt.timeout ?? 180);

const bytes = readFileSync(file);
const buffer = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
const segments = normalizeFlashSegments(parseElf(buffer), 1024);
const total = segments.reduce((sum, s) => sum + s.data.length, 0);
console.log(`ELF ${file}: ${segments.length} 个 1024 字节对齐段，共 ${total} 字节`);
for (const s of segments)
  console.log(`  段 ${s.id}: ${s.address} + ${s.data.length} 字节`);

const ws = new WebSocket(base.replace('http', 'ws') + '/api/v1/stream');
const connection = await new Promise((resolve, reject) => {
  const timer = setTimeout(() => reject(Error('WebSocket 握手超时')), 8000);
  ws.onopen = () => ws.send(JSON.stringify({ op: 'hello', version: 1 }));
  ws.onerror = reject;
  ws.onmessage = (e) => {
    const m = JSON.parse(e.data);
    if (m.op === 'hello') {
      clearTimeout(timer);
      resolve(m.connection_id);
    } else if (m.op === 'error') {
      clearTimeout(timer);
      reject(Error(`设备拒绝连接：${m.error?.code ?? m.code}`));
    }
  };
});
console.log(`已取得控制权 ${connection}`);
const events = new Map();
ws.addEventListener('message', (e) => {
  if (typeof e.data !== 'string') return;
  const m = JSON.parse(e.data);
  if (m.op) return;
  events.set(m.event, (events.get(m.event) ?? 0) + 1);
  if (opt.verbose === 'true') console.log(`[event] ${JSON.stringify(m)}`);
});

let serial = 0;
async function api(path, method = 'GET', body, raw = false) {
  const headers = { 'X-MagicLink-Connection': connection };
  if (body !== undefined)
    headers['Content-Type'] = raw ? 'application/octet-stream' : 'application/json';
  if (method !== 'GET') headers['X-MagicLink-Request'] = `flash-${Date.now()}-${++serial}`;
  const r = await fetch(base + '/api/v1' + path, {
    method,
    headers,
    body: body === undefined ? undefined : raw ? body : JSON.stringify(body),
    signal: AbortSignal.timeout(60000)
  });
  const text = await r.text();
  if (!r.ok) throw Error(`${method} ${path} ${r.status} ${text}`);
  return r.headers.get('content-type')?.includes('application/json') ? JSON.parse(text) : text;
}

async function waitForTarget() {
  const deadline = Date.now() + 10000;
  while (Date.now() < deadline) {
    const status = await api('/status');
    if (status.target_state === 'connected') return status;
    await new Promise((r) => setTimeout(r, 300));
  }
  throw Error('目标未连接：请检查 SWD 接线和供电');
}

try {
  let status = await api('/status');
  if (status.target_state !== 'connected') {
    console.log('目标未连接，执行 POST /target/connect');
    await api('/target/connect', 'POST', {});
    status = await waitForTarget();
  }
  console.log(`目标已连接，target_epoch=${status.target_epoch}`);

  const job = await api('/flash/jobs', 'POST', {
    target_epoch: status.target_epoch,
    segments: await manifest(segments)
  });
  console.log(`烧录任务 ${job.job_id} 已创建（${job.state}）`);

  let uploaded = 0;
  for (const s of segments) {
    await api(`/flash/jobs/${job.job_id}/segments/${s.id}`, 'PUT', s.data, true);
    uploaded += s.data.length;
    console.log(`  已上传段 ${s.id}: ${uploaded}/${total} 字节`);
  }

  const deadline = Date.now() + timeoutSeconds * 1000;
  let last = '';
  for (;;) {
    if (Date.now() > deadline)
      throw Error(`等待烧录结果超时（${timeoutSeconds}s）`);
    const result = await api('/jobs/' + job.job_id);
    const state = String(result.state);
    if (state === 'succeeded') {
      assert.ok(result.complete !== false, '设备报告成功但完整性字段为 false');
      assert.ok(
        Number(result.bytes_written) >= total,
        `写入字节不足：${result.bytes_written}/${total}`
      );
      console.log(
        `PASS: ${segments.length} 段 ${total} 字节全部写入并校验，目标已复位运行`
      );
      break;
    }
    if (state === 'failed' || state === 'aborted' || state === 'cancelled')
      throw Error(`烧录失败：${result.error || state}`);
    const line = `${state} ${result.bytes_written ?? 0}/${result.bytes_total ?? total} 字节，` +
      `${result.segments_done ?? 0}/${result.segments_total ?? segments.length} 段`;
    if (line !== last) {
      last = line;
      console.log(`  ${line}`);
    }
    await new Promise((r) => setTimeout(r, 250));
  }

  await new Promise((r) => setTimeout(r, 500));
  const after = await api('/status');
  console.log(
    `目标状态：${after.target_state}，target_epoch=${after.target_epoch}` +
      (after.target_state === 'connected' ? '（已重新运行）' : '（请手动复位）')
  );
} finally {
  console.log('事件统计：', JSON.stringify(Object.fromEntries(events)));
  ws.close();
}
