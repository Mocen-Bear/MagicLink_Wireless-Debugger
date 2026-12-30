// Real-device UI acceptance. Selects local files, never clicks flash or OTA.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync, mkdirSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { chromium, expect } from '../web/node_modules/@playwright/test/index.mjs';

const base = process.argv[2] ?? 'http://192.168.2.139';
const output = 'build/drop-validation';
mkdirSync(output, { recursive: true });
const events = [];
function log(name, data) {
  events.push({ name, data, time: new Date().toISOString() });
  writeFileSync(`${output}/events.json`, JSON.stringify(events, null, 2));
  console.log(name, JSON.stringify(data));
}
async function get(path) {
  const response = await fetch(base + '/api/v1/' + path, { signal: AbortSignal.timeout(8000) });
  assert.equal(response.status, 200);
  return response.json();
}
const before = await get('ota');
assert.equal(before.build_id, createHash('sha256').update(readFileSync('build-ota-board/magiclink.elf')).digest('hex'));
assert(before.ready && !before.pending_verify);
log('image', before);
const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 1440, height: 1000 } });
const errors = [], mutations = [];
page.on('pageerror', error => errors.push(error.message));
page.on('request', request => { if (!['GET', 'HEAD'].includes(request.method())) mutations.push({ url: request.url(), method: request.method() }); });
async function drop(label, name, buffer, size) {
  const transfer = await page.evaluateHandle(({ name, base64, size }) => {
    const bytes = size ? new Uint8Array(size) : Uint8Array.from(atob(base64), char => char.charCodeAt(0));
    const data = new DataTransfer();
    data.items.add(new File([bytes], name));
    return data;
  }, { name, base64: buffer?.toString('base64') ?? '', size });
  const zone = page.getByLabel(label).locator('..');
  await zone.dispatchEvent('dragenter', { dataTransfer: transfer });
  await expect(zone).toHaveAttribute('style', /color-mix/);
  await zone.dispatchEvent('drop', { dataTransfer: transfer });
  await transfer.dispose();
}
try {
  await page.goto(base + '/#/?tab=firmware', { waitUntil: 'networkidle' });
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('探针');
  await drop('目标 ELF 文件', 'wrong.txt', Buffer.from('bad'));
  await expect(page.getByRole('alert')).toContainText('.elf');
  await drop('目标 ELF 文件', 'invalid.elf', Buffer.alloc(100));
  await expect(page.getByRole('status')).toContainText('仅支持 ARM ELF32');
  await expect(page.getByRole('button', { name: '开始烧录' })).toBeDisabled();
  log('elf_rejections', { extension: true, invalidHeader: true });

  const elf = readFileSync('web/test/fixtures/dwarf4.elf');
  elf.writeUInt32LE(0x08001000, elf.readUInt32LE(28) + elf.readUInt16LE(42) + 12);
  await drop('目标 ELF 文件', 'drop-test.elf', elf);
  await expect(page.getByText('drop-test.elf', { exact: true })).toBeVisible();
  await expect(page.getByText('已解析 2 个 Flash 段', { exact: true })).toBeVisible();
  await page.screenshot({ path: `${output}/elf-drop.png`, fullPage: true });
  await page.locator('aside').getByRole('link', { name: '变量采样' }).click();
  await expect.poll(() => page.getByLabel('ELF 变量').locator('option').count()).toBeGreaterThan(1);
  const variables = await page.getByLabel('ELF 变量').locator('option').count() - 1;
  assert.equal(variables, 11);
  log('elf_parse', { flashSegments: 2, variableRows: variables, retainedAcrossPages: true });
  await page.locator('aside').getByRole('link', { name: '固件与符号' }).click();
  await page.getByLabel('目标 ELF 文件').setInputFiles({ name: 'picker-test.elf', mimeType: 'application/octet-stream', buffer: elf });
  await expect(page.getByText('picker-test.elf', { exact: true })).toBeVisible();
  log('file_picker', { sameParser: true });

  await page.locator('aside').getByRole('link', { name: '固件更新' }).click();
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('设备');
  await drop('MagicLink 固件 BIN', 'wrong.bin', Buffer.alloc(300));
  await expect(page.locator('#section-update [role=status]')).toContainText('请选择 ESP32 应用 BIN');
  await drop('MagicLink 固件 BIN', 'small.bin', Buffer.alloc(10));
  await expect(page.locator('#section-update [role=status]')).toContainText('固件大小不符合 OTA 分区容量');
  await drop('MagicLink 固件 BIN', 'oversized.bin', undefined, before.capacity + 1);
  await expect(page.locator('#section-update [role=status]')).toContainText('固件大小不符合 OTA 分区容量');
  log('bin_rejections', { invalidMagic: true, undersized: true, oversized: true });

  const bin = readFileSync('build-ota-board/magiclink.bin');
  await drop('MagicLink 固件 BIN', 'magiclink.bin', bin);
  await expect(page.locator('#section-update [role=status]')).toContainText('BIN 校验通过');
  await expect(page.getByText('magiclink.bin', { exact: true })).toBeVisible();
  await expect(page.getByRole('button', { name: '上传并更新' })).toBeDisabled();
  await page.setViewportSize({ width: 390, height: 844 });
  assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  await page.screenshot({ path: `${output}/bin-drop-mobile.png`, fullPage: true });
  log('bin_parse', { bytes: bin.length, selectionValidated: true, autoUpload: false, mobileFits: true });
  assert.deepEqual(errors, []);
  assert.deepEqual(mutations, []);
  log('browser_pass', { errors, mutations });
} catch (error) {
  log('failure', { message: error.message, errors, mutations });
  await page.screenshot({ path: `${output}/failure.png`, fullPage: true }).catch(() => {});
  throw error;
} finally { await browser.close(); }
const after = await get('ota'), status = await get('status');
assert.equal(after.boot_id, before.boot_id);
assert.equal(after.state, 'idle');
assert.equal(after.received, 0);
assert.equal(status.controller, 'none');
assert.equal(status.target_state, 'disconnected');
log('final', { ready: after.ready, sameBoot: true, otaReceived: after.received, controller: status.controller, target: status.target_state });
