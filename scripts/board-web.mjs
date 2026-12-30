// Read-only browser acceptance against a real MagicLink, with local ELF parsing.
// Does not apply settings, attach a target, flash target firmware, or upload OTA.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { chromium, expect } from '../web/node_modules/@playwright/test/index.mjs';

const base = process.argv[2] ?? 'http://192.168.2.139';
const output = 'build/ui-validation';
mkdirSync(output, { recursive: true });
const events = [];
function record(name, data) {
  events.push({ time: new Date().toISOString(), name, data });
  writeFileSync(path.join(output, 'web-events.json'), JSON.stringify(events, null, 2));
  console.log(name, JSON.stringify(data));
}
async function get(resource) {
  const response = await fetch(base + resource, { signal: AbortSignal.timeout(10000) });
  assert.equal(response.status, 200, resource);
  return response;
}
const before = await (await get('/api/v1/ota')).json();
assert(before.ready && !before.pending_verify);
const expected = createHash('sha256').update(readFileSync('build-ota-board/magiclink.elf')).digest('hex');
assert.equal(before.build_id, expected, 'The running image must match this build');
record('running_image', before);

const files = readdirSync('web/dist', { recursive: true, withFileTypes: true }).filter(file => file.isFile());
for (const file of files) {
  const local = path.join(file.parentPath, file.name);
  const resource = '/' + path.relative('web/dist', local).replaceAll('\\', '/');
  const actual = Buffer.from(await (await get(resource)).arrayBuffer());
  assert(actual.equals(readFileSync(local)), resource + ' differs from build output');
}
record('static_integrity', { files: files.length, allMatch: true });

const browser = await chromium.launch();
const page = await browser.newPage({ viewport: { width: 1440, height: 1000 } });
page.setDefaultTimeout(12000);
const errors = [];
let sockets = 0;
page.on('pageerror', error => errors.push(error.message));
page.on('websocket', () => sockets++);
try {
  await page.goto(base + '/#/', { waitUntil: 'networkidle' });
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('探针');
  await page.getByRole('button', { name: '未连接', exact: true }).filter({ visible: true }).click();
  await expect(page.locator('header')).toContainText('已连接');
  // The connect button now reads '已连接'; record the document's time origin to prove navigation stays same-document.
  const connection = await page.evaluate(() => performance.timeOrigin);
  for (const [title, fragment] of [['设备', '/device?tab=overview'], ['终端', '/terminal?tab=display'], ['探针', '/?tab=control']]) {
    await page.locator('aside').getByRole('link', { name: title }).click();
    await expect(page.getByRole('heading', { level: 1 })).toHaveText(title);
    assert.equal(new URL(page.url()).hash, '#' + fragment);
    await expect(page.locator('header')).toContainText('已连接');
  }
  assert.equal(sockets, 1);
  assert.equal(await page.evaluate(() => performance.timeOrigin), connection);
  record('route_navigation', { sockets, sameDocument: true, connectionPreserved: true });

  await page.locator('aside').getByRole('link', { name: '固件与符号' }).click();
  const elf = readFileSync('web/test/fixtures/dwarf4.elf');
  elf.writeUInt32LE(0x08001000, elf.readUInt32LE(28) + elf.readUInt16LE(42) + 12);
  await page.getByLabel('目标 ELF 文件').setInputFiles({ name: 'ui-validation-only.elf', mimeType: 'application/octet-stream', buffer: elf });
  await expect(page.getByText(/ui-validation-only.elf/)).toBeVisible();
  await page.locator('aside').getByRole('link', { name: '变量采样' }).click();
  await expect.poll(async () => page.getByLabel('ELF 变量').locator('option').count()).toBeGreaterThan(1);
  const variables = await page.getByLabel('ELF 变量').locator('option').count() - 1;
  record('local_elf', { variables, targetFlashWritten: false });
  await page.screenshot({ path: path.join(output, 'desktop-board.png'), fullPage: true });

  // Native WebSocket ping/pong should survive the device's 30-second idle window.
  await page.waitForTimeout(32000);
  await page.getByRole('button', { name: '刷新状态', exact: true }).click();
  await expect(page.locator('header')).toContainText('已连接');
  assert.equal(sockets, 1);
  record('websocket_keepalive', { seconds: 32, sockets });

  await page.setViewportSize({ width: 390, height: 844 });
  for (const title of ['设备', '终端', '探针']) {
    await page.getByRole('navigation', {name:'底部导航'}).getByRole('link', { name: title }).click();
    await expect(page.getByRole('heading', { level: 1 })).toHaveText(title);
    assert(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), title + ' overflows');
  }
  await page.getByRole('button', { name: '打开菜单' }).click();
  await page.getByRole('dialog').getByRole('link', { name: '固件更新' }).click();
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('设备');
  await expect(page).toHaveURL(/#\/device\?tab=update$/);
  await page.reload({ waitUntil: 'networkidle' });
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('设备');
  await expect(page.getByRole('button', { name: '上传并更新' })).toBeDisabled();
  await page.screenshot({ path: path.join(output, 'mobile-board.png'), fullPage: true });
  assert.deepEqual(errors, []);
  record('browser_pass', { mobilePages: 3, deepLinkReload: true, pageErrors: errors });
} catch (error) {
  record('browser_failure', { message: error.message, pageErrors: errors });
  await page.screenshot({ path: path.join(output, 'failure.png'), fullPage: true }).catch(() => {});
  throw error;
} finally {
  await browser.close();
}
const after = await (await get('/api/v1/status')).json();
const otaAfter = await (await get('/api/v1/ota')).json();
assert.equal(otaAfter.boot_id, before.boot_id, 'Device rebooted during browser acceptance');
assert.equal(after.controller, 'none');
assert.equal(after.maintenance, false);
record('final_status', { ...after, imageReady: otaAfter.ready, sameBoot: true });
