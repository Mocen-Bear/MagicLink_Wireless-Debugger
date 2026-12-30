import { expect, test, type Page, type WebSocketRoute } from '@playwright/test';
import { readFileSync } from 'node:fs';

test('terminal modules compose with independent buffers, pause and removal', async ({
  page
}) => {
  const device = await mockDevice(page);
  await page.goto('/#/terminal?tab=display');
  await page
    .locator('header')
    .getByRole('button', { name: '未连接', exact: true })
    .click();
  await expect(page.locator('header')).toContainText('已连接');
  const display = page.locator('#section-display');
  await display.getByRole('button', { name: '添加日志' }).click();
  await display.getByRole('button', { name: '添加绘图' }).click();
  await expect(page.locator('[data-module]')).toHaveCount(4);
  const forms = display.locator('form');
  await forms.nth(0).getByLabel('名称').fill('主日志');
  await forms.nth(2).getByLabel('名称').fill('副日志');
  await forms.nth(1).getByLabel('名称').fill('曲线 A');
  await forms.nth(3).getByLabel('名称').fill('曲线 B');
  for (const index of [0, 2])
    await forms
      .nth(index)
      .getByRole('button', { name: '订阅', exact: true })
      .click();
  await expect(page.getByRole('status')).toContainText('订阅已确认');
  device.send('both logs\n');
  const first = page.getByRole('article', { name: '主日志', exact: true }),
    second = page.getByRole('article', { name: '副日志', exact: true });
  await expect(first.locator('.log')).toContainText('both logs');
  await expect(second.locator('.log')).toContainText('both logs');
  await first.getByRole('button', { name: '清空', exact: true }).click();
  await expect(first.locator('.log')).toHaveText('');
  await expect(second.locator('.log')).toContainText('both logs');
  await first.getByRole('button', { name: '暂停显示' }).click();
  device.send('new line\n');
  await expect(second.locator('.log')).toContainText('new line');
  await expect(first.locator('.log')).not.toContainText('new line');
  await forms.nth(3).getByLabel('列数').fill('2');
  for (const index of [1, 3])
    await forms
      .nth(index)
      .getByRole('button', { name: '订阅', exact: true })
      .click();
  device.send('1\n2\n1,2\n3,4\n');
  const plotA = page.getByRole('article', { name: '曲线 A', exact: true }),
    plotB = page.getByRole('article', { name: '曲线 B', exact: true });
  await expect(plotA.getByText(/2 组已保留/)).toBeVisible();
  await expect(plotB.getByText(/2 组已保留/)).toBeVisible();
  await plotA.getByRole('button', { name: '清空', exact: true }).click();
  await expect(plotA.getByText(/0 组已保留/)).toBeVisible();
  await expect(plotB.getByText(/2 组已保留/)).toBeVisible();
  await display
    .getByRole('button', { name: '移除 曲线 A', exact: true })
    .click();
  expect(device.unsubscribed()).toEqual([]);
  device.send('3,4\n');
  await expect(plotB.getByText(/3 组已保留/)).toBeVisible();
  await page.screenshot({
    path: 'test-results/terminal-modules.png',
    fullPage: true
  });
  await page
    .locator('aside')
    .getByRole('link', { name: '设备', exact: true })
    .click();
  await page
    .locator('aside')
    .getByRole('link', { name: '终端', exact: true })
    .click();
  await expect(
    page
      .getByRole('article', { name: '曲线 B', exact: true })
      .getByText(/3 组已保留/)
  ).toBeVisible();
  await page.setViewportSize({width:390,height:844});
  expect(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth)).toBe(true);
  await page.screenshot({path:'test-results/terminal-modules-mobile.png'});
  await display
    .getByRole('button', { name: '移除 曲线 B', exact: true })
    .click();
  await expect.poll(() => device.unsubscribed()).toEqual(['rtt/up/1']);
  expect(device.sockets()).toBe(1);
});

test('Wi-Fi card scans, selects networks and preserves password semantics', async ({
  page
}) => {
  await mockDevice(page);
  const writes: any[] = [];
  let finishScan: (() => void) | undefined;
  await page.route('**/api/v1/network/scan', async (route) => {
    await new Promise<void>((resolve) => (finishScan = resolve));
    await route.fulfill({
      json: {
        networks: [
          { ssid: 'Home', rssi: -80, authmode: 3 },
          { ssid: 'Home', rssi: -45, authmode: 3 },
          { ssid: 'Guest', rssi: -60, authmode: 0 }
        ]
      }
    });
  });
  await page.route('**/api/v1/network', async (route) => {
    if (route.request().method() === 'PUT') {
      writes.push(route.request().postDataJSON());
      await route.fulfill({ json: {} });
    } else
      await route.fulfill({
        json: {
          device_id: 'magiclink-test',
          ap: { ssid: 'MagicLink', ip: '192.168.4.1' },
          sta: { enabled: false }
        }
      });
  });
  await page.goto('/#/device?tab=network');
  const card = page.locator('#section-network');
  await expect(card.getByRole('button', { name: '保存并应用' })).toBeDisabled();
  await card.getByLabel('启用 STA').check();
  await card.getByRole('button', { name: '扫描网络' }).click();
  await expect(card.getByRole('button', { name: '扫描中…' })).toBeDisabled();
  await expect.poll(() => !!finishScan).toBe(true);
  finishScan!();
  await expect(card.getByRole('button', { name: /Home/ })).toHaveCount(1);
  await card.getByRole('button', { name: /Home/ }).click();
  await expect(card.getByLabel('STA 名称')).toHaveValue('Home');
  await expect(card.getByLabel('开放网络')).not.toBeChecked();
  await page
    .locator('header')
    .getByRole('button', { name: '未连接', exact: true })
    .click();
  await expect(page.locator('header')).toContainText('已连接');
  await card.getByRole('button', { name: '保存并应用' }).click();
  await expect.poll(() => writes.length).toBe(1);
  expect(writes[0].ap).not.toHaveProperty('password');
  expect(writes[0].sta).not.toHaveProperty('password');
  await card.getByRole('button', { name: /Guest/ }).click();
  await expect(card.getByLabel('开放网络')).toBeChecked();
  await expect(card.getByLabel('STA 密码', { exact: true })).toBeDisabled();
  await card.getByRole('button', { name: '保存并应用' }).click();
  await expect.poll(() => writes.length).toBe(2);
  expect(writes[1].sta.password).toBe('');
  await expect(card.getByRole('button', { name: '保存并应用' })).toBeEnabled();
  await page.screenshot({ path: 'test-results/wifi-desktop.png' });
  await expect(card.getByRole('button', { name: '忘记 STA' })).toHaveCount(0);
  await page.setViewportSize({ width: 390, height: 844 });
  await expect
    .poll(() =>
      page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)
    )
    .toBe(true);
  await page.screenshot({ path: 'test-results/wifi-mobile.png' });
});

async function otaScenario(page: Page) {
  await page.clock.install();
  await mockDevice(page);
  let outcome = 'before';
  await page.route('**/api/v1/ota', (route) =>
    route.fulfill({
      json: {
        ready: true,
        capacity: 4194304,
        boot_id: outcome === 'before' ? 1 : 2,
        pending_verify: outcome === 'pending',
        build_id: outcome === 'updated' ? 'new' : 'old'
      }
    })
  );
  await page.addInitScript(() => {
    class Upload {
      upload: any = {};
      status = 200;
      responseText = '';
      onload?: () => void;
      open() {}
      setRequestHeader() {}
      send() {
        (window as any).otaTest = {
          transfer: () => {
            this.upload.onprogress?.({
              lengthComputable: true,
              loaded: 288,
              total: 288
            });
            this.upload.onload?.();
          },
          accept: () => {
            this.responseText = JSON.stringify({ build_id: 'new' });
            this.onload?.();
          }
        };
      }
    }
    window.XMLHttpRequest = Upload as unknown as typeof XMLHttpRequest;
  });
  await page.goto('/#/device?tab=update');
  await page
    .locator('header')
    .getByRole('button', { name: '未连接', exact: true })
    .click();
  await expect(page.locator('header')).toContainText('已连接');
  const bin = Buffer.alloc(288);
  bin[0] = 0xe9;
  await page.getByLabel('MagicLink 固件 BIN').setInputFiles({
    name: 'test.bin',
    mimeType: 'application/octet-stream',
    buffer: bin
  });
  const state = page.locator('#section-update [role=status]');
  await expect(state).toContainText('BIN 校验通过');
  await page.getByRole('button', { name: '上传并更新' }).click();
  await expect(state).toHaveText('传输中');
  await page.evaluate(() => (window as any).otaTest.transfer());
  await expect(state).toHaveText('校验中');
  await page.evaluate(() => (window as any).otaTest.accept());
  return {
    state,
    setOutcome: (value: string) => {
      outcome = value;
    }
  };
}

test('OTA confirms boot, counts down five seconds and reloads', async ({
  page
}) => {
  const { state, setOutcome } = await otaScenario(page);
  let reloads = 0;
  page.on('request', (request) => {
    if (request.isNavigationRequest() && request.resourceType() === 'document')
      reloads++;
  });
  setOutcome('pending');
  await page.clock.runFor(1000);
  await expect(state).toHaveText('校验中');
  setOutcome('updated');
  await page.clock.runFor(1000);
  await expect(state).toContainText('完成 · 5s');
  await page.clock.runFor(4000);
  await expect(state).toContainText('完成 · 1s');
  expect(reloads).toBe(0);
  await page.screenshot({ path: 'test-results/ota-complete.png' });
  await page.clock.runFor(1000);
  await expect.poll(() => reloads).toBe(1);
});

test('OTA rollback does not start the refresh countdown', async ({ page }) => {
  const { state, setOutcome } = await otaScenario(page);
  let reloads = 0;
  page.on('request', (request) => {
    if (request.isNavigationRequest() && request.resourceType() === 'document')
      reloads++;
  });
  setOutcome('rollback');
  await page.clock.runFor(1000);
  await expect(state).toContainText('回滚');
  await page.clock.runFor(10000);
  expect(reloads).toBe(0);
  await expect(page.getByRole('button', { name: '上传并更新' })).toBeEnabled();
});

test('topbar connection supports cancel, disconnect and retry', async ({
  page
}) => {
  const options = { holdHello: true };
  const device = await mockDevice(page, options);
  await page.goto('/#/terminal?tab=logs');
  await expect(page.getByText('本地预设', { exact: true })).toHaveCount(0);
  await expect(
    page.locator('aside').getByText('连接与状态', { exact: true })
  ).toHaveCount(0);
  await expect(page.locator('#tab-logs')).not.toBeVisible();
  const header = page.locator('header');
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(
    header.getByRole('button', { name: '未连接', exact: true })
  ).toHaveAttribute('aria-busy', 'true');
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(header).toContainText('未连接');
  options.holdHello = false;
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(header).toContainText('已连接');
  await header.getByRole('button', { name: '已连接', exact: true }).click();
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(header).toContainText('已连接');
  device.close();
  await expect(
    header.getByRole('button', { name: '未连接', exact: true })
  ).toHaveAttribute('title', /连接已中断/);
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(header).toContainText('已连接');
  await page.screenshot({ path: 'test-results/connection-desktop.png' });
});

test('exclusive busy falls back to read-only observer and retries control only after reconnecting', async ({
  page
}) => {
  const options = { rejectControl: true };
  const device = await mockDevice(page, options);
  await page.goto('/#/');
  const header = page.locator('header');
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(
    header.getByRole('button', { name: '只读观察', exact: true })
  ).toBeVisible();
  expect(device.roles()).toEqual(['control', 'observer']);
  expect(device.sockets()).toBe(2);
  options.rejectControl = false;
  expect(device.sockets()).toBe(2);
  await header.getByRole('button', { name: '只读观察', exact: true }).click();
  await expect(
    header.getByRole('button', { name: '未连接', exact: true })
  ).toBeVisible();
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect(
    header.getByRole('button', { name: '已连接', exact: true })
  ).toBeVisible();
  expect(device.roles()).toEqual(['control', 'observer', 'control']);
  expect(device.sockets()).toBe(3);
});

test('handshake timeout does not reconnect automatically and mobile controls fit', async ({
  page
}) => {
  await page.clock.install();
  const device = await mockDevice(page, { holdHello: true });
  await page.setViewportSize({ width: 320, height: 700 });
  await page.goto('/#/');
  const header = page.locator('header');
  await header.getByRole('button', { name: '未连接', exact: true }).click();
  await expect.poll(() => device.sockets()).toBe(1);
  await page.clock.fastForward(8100);
  await expect(
    header.getByRole('button', { name: '未连接', exact: true })
  ).toHaveAttribute('title', /连接超时/);
  await page.clock.fastForward(16000);
  expect(device.sockets()).toBe(1);
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth
    )
  ).toBe(true);
  await page.screenshot({ path: 'test-results/connection-mobile.png' });
});

test('continuous cards, quick jumps, scroll spy and history', async ({
  page
}) => {
  await mockDevice(page);
  await page.goto('/#/device?tab=overview');
  for (const id of ['overview', 'network', 'update'])
    await expect(page.locator('#section-' + id)).toBeVisible();
  await page
    .locator('aside')
    .getByRole('link', { name: '网络', exact: true })
    .click();
  await expect
    .poll(async () =>
      Math.round((await page.locator('#section-network').boundingBox())!.y)
    )
    .toBe(80);
  await expect(page.locator('#tab-network')).toHaveAttribute(
    'aria-current',
    'location'
  );
  await expect(
    page.locator('aside').getByRole('link', { name: '网络', exact: true })
  ).toHaveAttribute('aria-current', 'location');
  await page
    .locator('aside')
    .getByRole('link', { name: '固件更新', exact: true })
    .click();
  await expect
    .poll(async () =>
      Math.round((await page.locator('#section-update').boundingBox())!.y)
    )
    .toBe(80);
  await page.goBack();
  await expect(page.locator('#tab-network')).toHaveAttribute(
    'aria-current',
    'location'
  );
  await expect
    .poll(async () =>
      Math.round((await page.locator('#section-network').boundingBox())!.y)
    )
    .toBe(80);
  await page.mouse.move(1100, 400);
  await page.mouse.wheel(0, -1200);
  await expect(page.locator('#tab-overview')).toHaveAttribute(
    'aria-current',
    'location'
  );
  await page.screenshot({
    path: 'test-results/continuous-desktop.png',
    fullPage: true
  });
});

test('ELF results and connection persist across continuous workspaces', async ({
  page
}) => {
  const device = await mockDevice(page);
  await page.goto('/#/?tab=firmware');
  await page
    .getByRole('button', { name: '未连接', exact: true })
    .filter({ visible: true })
    .click();
  await expect(page.locator('header')).toContainText('已连接');
  const elf = readFileSync('test/fixtures/dwarf4.elf');
  elf.writeUInt32LE(
    0x08001000,
    elf.readUInt32LE(28) + elf.readUInt16LE(42) + 12
  );
  await page.getByLabel('目标 ELF 文件').setInputFiles({
    name: 'test.elf',
    mimeType: 'application/octet-stream',
    buffer: elf
  });
  await expect(page.getByText('test.elf', { exact: true })).toBeVisible();
  await expect(page.getByLabel('ELF 变量').locator('option')).toHaveCount(12);
  await page
    .locator('aside')
    .getByRole('link', { name: '通道配置', exact: true })
    .click();
  await page.getByLabel('RX GPIO').fill('12');
  await page
    .locator('aside')
    .getByRole('link', { name: '固件与符号', exact: true })
    .click();
  await expect(page.getByText('test.elf', { exact: true })).toBeVisible();
  await page
    .locator('aside')
    .getByRole('link', { name: '终端', exact: true })
    .click();
  await expect(page.getByLabel('RX GPIO')).toHaveValue('12');
  expect(device.sockets()).toBe(1);
});

test('logs and plots coexist with independent sources and retained buffers', async ({
  page
}) => {
  const device = await mockDevice(page);
  await page.goto('/#/terminal?tab=logs');
  const logs = page.locator('#section-logs'),
    plot = page.locator('#section-plot');
  await expect(logs).toBeVisible();
  await expect(plot).toBeVisible();
  await page
    .getByRole('button', { name: '未连接', exact: true })
    .filter({ visible: true })
    .click();
  await expect(page.locator('header')).toContainText('已连接');
  await page
    .locator('#section-display form')
    .nth(0)
    .getByRole('button', { name: '订阅', exact: true })
    .click();
  await expect(page.getByRole('status')).toContainText('订阅已确认');
  device.send('retained log\n');
  await expect(logs.locator('.log')).toContainText('retained log');
  await page
    .locator('#section-display form')
    .nth(1)
    .getByLabel('数据来源')
    .selectOption('rtt/up/1');
  await page
    .locator('#section-display form')
    .nth(1)
    .getByRole('button', { name: '订阅', exact: true })
    .click();
  await expect(
    page.locator('#section-display form').nth(1).getByLabel('数据来源')
  ).toHaveValue('rtt/up/1');
  device.send('1\n2\n');
  await expect(plot.getByText(/2 组已保留/)).toBeVisible();
  await expect(logs.locator('.log')).toContainText('retained log');
  await expect(
    page.locator('#section-display form').nth(0).getByLabel('数据来源')
  ).toHaveValue('uart/0/rx');
  await page
    .locator('aside')
    .getByRole('link', { name: '设备', exact: true })
    .click();
  device.send('3\n');
  await page
    .locator('aside')
    .getByRole('link', { name: '终端', exact: true })
    .click();
  await expect(plot.getByText(/3 组已保留/)).toBeVisible();
  await expect(logs.locator('.log')).toContainText('retained log');
  await plot.getByRole('button', { name: '清空', exact: true }).click();
  await expect(plot.getByText(/0 组已保留/)).toBeVisible();
  expect(device.sockets()).toBe(1);
});

test('mobile anchors, fixed navigation, drawer and deep reload', async ({
  page
}) => {
  await mockDevice(page);
  await page.setViewportSize({ width: 390, height: 844 });
  await page.goto('/#/device?tab=update');
  await expect
    .poll(async () =>
      Math.round((await page.locator('#section-update').boundingBox())!.y)
    )
    .toBe(80);
  const bottom = page.getByRole('navigation', { name: '底部导航' }),
    sections = page.getByRole('navigation', { name: '设备选项卡' });
  const a = await sections.boundingBox(),
    b = await bottom.boundingBox();
  expect(a!.y + a!.height).toBe(b!.y);
  expect(b!.y + b!.height).toBe(844);
  await page.screenshot({ path: 'test-results/continuous-mobile.png' });
  await page.reload();
  await expect
    .poll(async () =>
      Math.round((await page.locator('#section-update').boundingBox())!.y)
    )
    .toBe(80);
  await page.getByRole('button', { name: '打开菜单' }).click();
  await page
    .getByRole('dialog')
    .getByRole('link', { name: '变量采样', exact: true })
    .click();
  await expect(page.getByRole('dialog')).not.toBeVisible();
  await expect(page.getByRole('heading', { level: 1 })).toHaveText('探针');
  await expect
    .poll(async () =>
      Math.round((await page.locator('#section-variables').boundingBox())!.y)
    )
    .toBe(80);
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth
    )
  ).toBe(true);
});

test('BIN drop stays local in continuous device page', async ({ page }) => {
  await mockDevice(page);
  const posts: string[] = [];
  page.on('request', (r) => {
    if (r.method() === 'POST') posts.push(r.url());
  });
  await page.goto('/#/device?tab=update');
  const zone = page.getByLabel('MagicLink 固件 BIN').locator('..');
  const data = await page.evaluateHandle(() => {
    const d = new DataTransfer();
    const b = new Uint8Array(288);
    b[0] = 0xe9;
    d.items.add(new File([b], 'test.bin'));
    return d;
  });
  await zone.dispatchEvent('drop', { dataTransfer: data });
  await expect(page.locator('#section-update [role=status]')).toContainText(
    'BIN 校验通过'
  );
  await expect(page.getByRole('button', { name: '上传并更新' })).toBeDisabled();
  expect(posts).toEqual([]);
  await data.dispose();
});

test('target actions are single-flight and explain request cache exhaustion', async ({
  page
}) => {
  const device = await mockDevice(page);
  let releaseConnect: () => void = () => {};
  const connectGate = new Promise<void>((resolve) => {
    releaseConnect = resolve;
  });
  let connectPosts = 0;
  let haltPosts = 0;
  await page.route('**/api/v1/target/connect', async (route) => {
    connectPosts++;
    await connectGate;
    await route.fulfill({ json: { state: 'succeeded' } });
  });
  await page.route('**/api/v1/target/halt', async (route) => {
    haltPosts++;
    await route.fulfill({
      status: 429,
      contentType: 'application/json',
      body: JSON.stringify({
        error: {
          code: 'request_cache_full',
          message: 'Dedup window is full; no operation executed'
        }
      })
    });
  });
  await page.goto('/');
  await page
    .getByRole('button', { name: '未连接', exact: true })
    .filter({ visible: true })
    .click();
  await expect(page.locator('header')).toContainText('已连接');
  const control = page.locator('#section-control');
  const buttons = control.getByRole('button');
  const connect = control.getByRole('button', {
    name: '连接目标',
    exact: true
  });
  const halt = control.getByRole('button', { name: '暂停', exact: true });
  await expect(buttons).toHaveCount(5);

  // Hold the first action response and click every target button repeatedly.
  await connect.click();
  await expect.poll(() => connectPosts).toBe(1);
  await expect(control.getByRole('status')).toHaveText('正在执行，请稍候…');
  for (const button of await buttons.all()) await expect(button).toBeDisabled();
  await buttons.evaluateAll((list) => {
    for (const button of list)
      for (let i = 0; i < 3; i++) (button as HTMLButtonElement).click();
  });
  await page.waitForTimeout(150);
  expect(connectPosts).toBe(1);

  // Releasing the request restores controls and points at the status panel.
  releaseConnect();
  await expect(
    page.getByRole('status').filter({ hasText: '连接目标操作已返回' })
  ).toContainText('运行与故障状态');
  await expect(control.getByRole('status')).toHaveCount(0);
  await expect(connect).toBeEnabled();

  // A real 429 gets a plain-language explanation and still releases busy state.
  await halt.click();
  const cacheFull = page
    .getByRole('status')
    .filter({ hasText: '短时间操作太频繁' });
  await expect(cacheFull).toContainText('请等待约 60 秒');
  await expect(cacheFull).toContainText('429 request_cache_full');
  await expect(halt).toBeEnabled();
  expect(haltPosts).toBe(1);
  expect(device.sockets()).toBe(1);
});

async function mockDevice(
  page: Page,
  options: { holdHello?: boolean; rejectControl?: boolean } = {}
) {
  const unsubscribed: string[] = [];
  const roles: string[] = [];
  let sockets = 0;
  let stream: WebSocketRoute | undefined;
  let sequence = 0;
  let position = 0;
  await page.route('**/api/v1/**', async (route) => {
    const path = new URL(route.request().url()).pathname.split('/api/v1/')[1];
    const data: Record<string, unknown> = {
      status: { device_id: 'magiclink-test', target_epoch: 1 },
      capabilities: { rtt_available: true },
      network: {
        device_id: 'magiclink-test',
        ap: { ssid: 'MagicLink', ip: '192.168.4.1' },
        sta: { enabled: false }
      },
      channels: {},
      ota: {
        ready: true,
        version: 'test-1.0',
        partition: 'ota_0',
        capacity: 4194304
      }
    };
    await route.fulfill({ json: data[path] ?? {} });
  });
  await page.routeWebSocket('**/api/v1/stream', (ws) => {
    sockets++;
    stream = ws;
    ws.onMessage((message) => {
      const value = JSON.parse(String(message));
      if (value.op === 'unsubscribe') unsubscribed.push(...value.sources);
      if (value.op === 'hello') expect(value).not.toHaveProperty('mode');
      if (value.op === 'hello') {
        const role = value.role === 'observer' ? 'observer' : 'control';
        roles.push(role);
        if (options.holdHello) return;
        if (role === 'control' && options.rejectControl) {
          ws.send(
            JSON.stringify({ op: 'error', error: { code: 'connection_busy' } })
          );
          ws.close();
          return;
        }
        ws.send(
          JSON.stringify({
            op: 'hello',
            role,
            connection_id:
              role === 'observer' ? 'test-observer' : 'test-session'
          })
        );
      }
      if (value.op === 'subscribe')
        ws.send(
          JSON.stringify({
            op: 'subscribed',
            streams: [{ stream_id: 1, source: value.sources[0] }]
          })
        );
    });
  });
  return {
    sockets: () => sockets,
    roles: () => roles,
    unsubscribed: () => unsubscribed,
    close: () => stream?.close(),
    send(text: string) {
      const payload = Buffer.from(text);
      const frame = Buffer.alloc(40 + payload.length);
      frame.writeUInt16LE(0x4c4d, 0);
      frame.writeUInt8(1, 2);
      frame.writeUInt8(1, 3);
      frame.writeUInt16LE(40, 6);
      frame.writeUInt32LE(1, 8);
      frame.writeUInt32LE(sequence++, 12);
      frame.writeBigUInt64LE(BigInt(position), 24);
      frame.writeUInt32LE(payload.length, 32);
      payload.copy(frame, 40);
      position += payload.length;
      stream!.send(frame);
    }
  };
}
