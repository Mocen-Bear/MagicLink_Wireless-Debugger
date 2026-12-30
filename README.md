# MagicLink ESP32-S3 无线调试器

MagicLink 是基于 ESP32-S3 的无线调试器。ESP32-S3 通过 SWD 连接目标 STM32，电脑或手机连上 ESP32-S3 的热点后，在浏览器或命令行里完成目标连接、固件烧录、GDB 调试、RTT / UART 日志查看、数据波形和内存变量观测。

> 本仓库是 2026-12-26 的交接版（Handover）。开发板和 STM32F407 目标均已实测。成品板（FinishedBoard）项目不在本仓库里。

- 网页首页：`http://magiclink.lan/`（通用名，连上热点后可直接打开；备用 `http://192.168.4.1/`）；多板同现场时用每板专属地址 `http://magiclink-<device_id>.lan/`（热点内）或 `http://magiclink-<device_id>.local/`（热点内和路由器 LAN 均可），例如 `F7840C` → `http://magiclink-f7840c.lan/`
- 默认热点：`MagicLink-<MAC 后 3 字节>`，例如 `MagicLink-F7840C`，密码 `magiclink`
- 公开仓库：<https://github.com/Mocen-Bear/MagicLink>

---

## 一、我们做了什么

### 1. ESP32-S3 固件

- ESP-IDF 6.1 工程，目标芯片 ESP32-S3；
- `sdkconfig.defaults` 配置为 16 MB Flash、八线 PSRAM、240 MHz；
- 双应用分区 `ota_0` / `ota_1`，支持网页 OTA；
- 双核任务分工：CPU0 负责网络、HTTP / WebSocket、网页资源，CPU1 负责 SWD / GDB / 目标访问；
- 可编译生成 `build/magiclink.bin`，应用烧录地址 `0x10000`。

### 2. Wi-Fi 与热点

- 默认开启 AP 热点，密码 `magiclink`，地址 `192.168.4.1`；
- 热点内可用 `http://magiclink.lan/` 访问网页（板载 DNS 把 `magiclink.lan` 解析到自己，不依赖外网 DNS）；没连热点时该域名无法解析；
- 每板专属 mDNS 主机名 `magiclink-<device_id>.local`（device_id 为 MAC 后 3 字节小写，如 `magiclink-f7840c.local`）：热点内和 STA 连上路由器后都能解析，多块板在同一现场时用它区分；
- 默认热点名 `MagicLink-<MAC后3字节>`；
- 支持通过网页或接口修改 AP 名称和密码；
- 支持单独配置 STA，让 ESP32 加入外部路由器，配置保存在 NVS，掉电不丢；
- 支持 AP 信道配置，默认按板子 device_id 自动分配到 1 / 6 / 11 信道；
- `GET /api/v1/network` 返回 `ap.ssid`、`ap.channel`、`sta.ssid`、`device_id` 和连接状态；
- `PUT /api/v1/network` 可设置 AP / STA / 信道。

> **⚠️ 维护注意（热点消失问题）**：`apply()` 里必须显式初始化 `ap.ap.beacon_interval = 100`、`ssid_hidden = 0`、`dtim_period = 1`。
> 如果 `wifi_config_t` 只填 ssid/password/channel 而把 `beacon_interval` 留成 0，IDF 不会持续发 beacon，热点就会「时有时无，随后永久消失」。
> 另外纯 AP 模式下（STA 未启用）不要调用 `esp_wifi_set_config(WIFI_IF_STA, ...)`，否则返回 `ESP_ERR_WIFI_MODE`。详见 [docs/ap-ssid-disappear-fix.md](docs/ap-ssid-disappear-fix.md)。

### 3. 目标连接与运行控制

- 通过 SWD 连接 STM32F407；
- 支持目标连接、断开、暂停、继续、复位；
- 接口：`POST /api/v1/target/connect`、`disconnect`、`halt`、`resume`、`reset`；
- GDB TCP 端口 3333，支持 VS Code Cortex-Debug 连接；
- 支持 GDB 基本运行控制、寄存器访问和内存访问；
- 支持硬件断点（Cortex-M FPB）和软件断点（Thumb BKPT `0xbe00`），Z2 / Z3 / Z4 对应写、读、访问观察点。

### 4. 固件烧录

- 支持浏览器上传 ELF 烧录、命令行脚本烧录和 GDB load 烧录；
- 浏览器本地解析 ELF，提取 Flash 地址和数据段，设备端边收边烧，不缓存完整固件；
- 烧录前校验目标、地址范围、段长度、段重叠和 SHA-256，烧录后读回校验；
- 网页烧录成功后复位运行；GDB load 完成后保持暂停；
- 烧录接口：`POST /api/v1/flash/jobs`、`PUT /api/v1/flash/jobs/{id}/segments/{segment_id}`、`GET /api/v1/jobs/{id}`。

### 5. RTT / UART 日志与波形

- 支持 RTT 调试日志和 UART 串口日志；支持两个 RTT 上行通道，分别配置为日志或数据；
- 设备原样透传原始字节，不解析协议；浏览器支持 JustFloat 和 CSV 解析与绘图；
- 支持日志显示、波形显示、暂停显示、清空、曲线显隐和导出；
- 日志每通道保留最近 1 MiB；数据通道以 1 kHz、最近 10 分钟为客户端缓冲目标；
- 接口：`GET /api/v1/channels`、`PUT /api/v1/uart/{id}/config`、`PUT /api/v1/rtt/config`、WebSocket `/api/v1/stream`。

### 6. 内存变量观测

- 支持目标运行中按固定周期读取内存；
- 支持直接填写地址和数据类型，也支持浏览器解析 ELF / DWARF 后按变量名选择；
- 支持全局变量、静态变量、数组、结构体和整数、浮点、枚举；
- 最多 32 个地址范围，每轮合计不超过 1 KiB；
- 一个共享内存采样器，控制者可配置，观察者可订阅；
- 接口：`POST /api/v1/memory/read`、`POST /api/v1/samplers`、`GET /api/v1/samplers/{id}`、`DELETE /api/v1/samplers/{id}`。

### 7. Web 控制页面

网页打包进 ESP32 固件，电脑或手机连上热点后直接打开使用：

- 首页地址：`http://magiclink.lan/`（每板专属 `http://magiclink-<device_id>.lan/` 或 `.local`；备用 `http://192.168.4.1/`）；
- 探针页面：目标控制、固件与符号、变量采样；
- 终端页面：显示配置、日志、绘图、通道配置；
- 设备页面：概览、网络、固件更新。

### 8. 控制权与多客户端

- 同一时刻只允许一个控制者，控制者可以是网页 / API 或 GDB；
- 支持最多 3 个只读观察者；
- 网页控制连接通过 WebSocket 申请控制权；控制席已占用时，另一个客户端会收到 `connection_busy`，可切换为只读观察者；
- 观察者可查看状态、日志、波形和采样数据，但不能修改设备、烧录或复位；
- HTTP 修改请求需要携带当前控制连接的 `X-MagicLink-Connection` 和 `X-MagicLink-Request` 标头；
- 支持请求去重，重复请求不会再次执行硬件操作。

### 9. OTA 升级

- 支持网页上传 ESP32 固件升级；支持双分区 OTA 和启动失败回滚；
- 升级期间暂停 RTT / 内存采样，UART 继续接收；
- 接口：`/api/v1/ota/*`。

---

## 二、怎么操作

完整步骤（接线、编译、烧录 ESP32、连接热点、修改热点名、目标控制、GDB、烧录 STM32、查看日志/波形、内存观测、STA、OTA）见 **[docs/HOWTO.md](docs/HOWTO.md)**。

快速上手：

1. 用 `build/magiclink.bin` 烧录 ESP32-S3（地址 `0x10000`），或自己 `idf.py build`；
2. 连上热点 `MagicLink-XXXXXX`（密码 `magiclink`）；
3. 浏览器打开 `http://magiclink.lan/`（多块板同现场时打开 `http://magiclink-<device_id>.lan/` 或 `.local`）；
4. 探针页连接 STM32，终端页配置 RTT / UART 并订阅，绘图页选数据源和解析格式。

ESP32-S3 与 STM32 至少接 `SWDIO / SWCLK / GND`；当前 `sdkconfig.defaults` 使用 SWCLK = GPIO12、SWDIO = GPIO11，换板前先确认。

---

## 三、让 AI 读取数据（给所有人）

任何人都可以让 AI 助手（或命令行）直接读取 MagicLink 的数据，**不需要本仓库目录**，只需要：

1. 电脑/手机连上 MagicLink 热点（或能访问设备 IP）；
2. 本机有 Node.js 18+（或 Python 3.9+ 且 `pip install websockets`）；
3. 设备地址 `192.168.4.1`（或 `magiclink.lan`）。

### 3.1 数据从哪来

唯一的数据通道是 WebSocket `ws://192.168.4.1/api/v1/stream`。协议三步：

1. 连上后发 `hello`：`{"op":"hello","version":1,"role":"observer"}`（只读）；想要控制权用 `"role":"control"`；
2. 收到 `hello` 回执（含 `connection_id`）后发订阅：`{"op":"subscribe","sources":["rtt/up/0"],"request_id":"r1"}`；
3. 之后持续收到二进制帧：40 字节头 + 载荷。头格式：magic `0x4c4d`、版本 `1`、kind（1=控制/2=数据）、flags、头长 40、stream_id、sequence、position、载荷长度。

可用数据源：

| source | 内容 | 备注 |
| --- | --- | --- |
| `rtt/up/0` | RTT 通道 0 | 需先在 RTT 配置中启为 log 或 data |
| `rtt/up/1` | RTT 通道 1 | 同上 |
| `uart/0/rx` | UART 接收 | 需先启用 UART |
| `memory/<id>` | 内存采样流 | 需先创建 sampler |

### 3.2 直接在对话里让 AI 读（最简单）

在 AI 助手的对话框里直接说，例如：

> - 用 api-stream 读 `rtt/up/0` 10 秒日志，地址 `192.168.4.1`
> - 读 `rtt/up/1` 的 JustFloat 波形 10 秒，2 列
> - 读 `uart/0/rx` 5 秒
> - 读内存 `0x2000F000`，类型 `u32`，周期 10ms，10 秒

如果 AI 在仓库目录里，它会执行 `node scripts/api-stream.mjs ...` 并解析输出告诉你。

### 3.3 自己写一个最小客户端（不依赖仓库）

**Node.js 版**（保存为 `read.mjs`，Node 18+ 直接跑）：

```js
const HOST = process.argv[2] || '192.168.4.1';
const SOURCE = process.argv[3] || 'rtt/up/0';
const ws = new WebSocket(`ws://${HOST}/api/v1/stream`);
ws.addEventListener('open', () => {
  ws.send(JSON.stringify({ op: 'hello', version: 1, role: 'observer' }));
});
ws.addEventListener('message', (e) => {
  const m = JSON.parse(e.data);
  if (m.op === 'hello') {
    console.log('connected as', m.role, m.connection_id);
    ws.send(JSON.stringify({ op: 'subscribe', sources: [SOURCE], request_id: 'r1' }));
  } else if (m.op === 'subscribed') {
    console.log('subscribed:', JSON.stringify(m.streams));
  } else {
    console.log(JSON.stringify(m).slice(0, 200));
  }
});
```

运行：`node read.mjs 192.168.4.1 rtt/up/0`

> 上面是最小示例，只演示握手与订阅；收到的是**二进制帧**（40 字节头 + 载荷）。要直接看数据内容：用仓库里的 `scripts/api-stream.mjs`（已处理 CSV / JustFloat / 内存采样解析），或按 3.1 的帧格式自己解码——日志通道把 payload 当文本，JustFloat 找 `00 00 80 7F` 分隔符，CSV 按行拆。

**Python 版**（`pip install websockets`）：

```python
import asyncio, json, sys, websockets

async def main(source):
    async with websockets.connect("ws://192.168.4.1/api/v1/stream") as ws:
        await ws.send(json.dumps({"op": "hello", "version": 1, "role": "observer"}))
        await ws.recv()
        await ws.send(json.dumps({"op": "subscribe", "sources": [source], "request_id": "r1"}))
        async for msg in ws:
            print(msg[:200])

asyncio.run(main(sys.argv[1] if len(sys.argv) > 1 else "rtt/up/0"))
```

### 3.4 注意事项

- **数据源要先配置好**：RTT 通道默认关闭，需先在网页「终端 → 通道配置」启用，或用接口 `PUT /api/v1/rtt/config` 开启；否则订阅返回 `source_unavailable`。
- **只读不需要控制权**：`observer` 角色即可订阅，最多 3 个观察者；读数据不用抢控制连接。
- **必须在热点内**：`magiclink.lan` / `magiclink-<device_id>.lan` 只在连上热点时有效；其他设备需能访问 `192.168.4.1`。STA 连上路由器后，同一 Wi-Fi 内的设备可用 `magiclink-<device_id>.local` 或路由器分配的 IP 访问。
- **HTTP 修改类请求**需要带当前控制连接的 `X-MagicLink-Connection` 和 `X-MagicLink-Request` 标头，否则返回 `409 control_required`。
- 网页开着控制连接时，命令行/脚本以 observer 身份订阅，不影响网页；但不能改配置。

---

## 四、仓库结构

| 路径 | 内容 |
| --- | --- |
| `components/magiclink_debug` | SWD / Blackmagic / GDB / RTT 后端 |
| `components/magiclink_network` | AP / STA、热点、DNS（magiclink.lan） |
| `components/magiclink_services` | HTTP API、WebSocket 流、烧录、采样、OTA |
| `components/magiclink_ota` | OTA 升级 |
| `components/magiclink_web` | 内嵌网页资源（`svelteesp32.h`） |
| `main/` | 应用入口 |
| `web/` | Svelte 前端源码与构建产物 |
| `scripts/` | 构建与验收脚本（`api-stream.mjs`、`api-flash.mjs`、`board-*.mjs`） |
| `tests/hardware/stm32f407/` | STM32F407 测试固件 |
| `docs/` | 使用指南、API、热点修复、OTA、验证记录 |
| `boards/`、`third_party/`、`managed_components/` | 板级配置与依赖 |

---

## 五、常用接口

详见 [docs/API-ROUTES.md](docs/API-ROUTES.md) 与 [docs/api.md](docs/api.md)。常用：

| 接口 | 作用 |
| --- | --- |
| `GET /api/v1/status` | 设备状态 |
| `GET /api/v1/capabilities` | 能力和限制 |
| `GET /api/v1/network` / `PUT /api/v1/network` | 查看 / 修改 AP、STA、信道 |
| `POST /api/v1/target/connect` / `disconnect` / `halt` / `resume` / `reset` | 目标控制 |
| `GET /api/v1/channels` | 通道列表 |
| `PUT /api/v1/rtt/config` / `PUT /api/v1/uart/{id}/config` | 通道配置 |
| `POST /api/v1/memory/read` | 单次读内存 |
| `POST /api/v1/samplers` / `GET` / `DELETE /api/v1/samplers/{id}` | 内存采样 |
| `POST /api/v1/flash/jobs` / `GET /api/v1/jobs/{id}` | 烧录任务 |
| `WS /api/v1/stream` | 日志 / 波形 / 采样原始流 |

---

## 六、工作守则（改代码前必读）

1. 动手前先确认热点状态（`netsh wlan show networks` + 板子串口 115200 应含 `AP MagicLink started`）；
2. 改代码 / 烧写 / 改配置后，立刻连续扫描 5 次（间隔 2s）确认热点仍在；
3. 热点消失就是失败：回退到上一版可控状态先恢复热点；
4. 不要靠换模式/换参数碰运气，按 [docs/ap-ssid-disappear-fix.md](docs/ap-ssid-disappear-fix.md) 修根因；
5. 两条硬性代码约束见 [docs/WORKFLOW-hotspot-rule.md](docs/WORKFLOW-hotspot-rule.md)。

---

## 七、已知说明 / 待办

- 热点名不会自动知道车号，需要装车后改一次并保存（见 [docs/HOWTO.md](docs/HOWTO.md) 第 15 节车队用法）；
- 车多时建议统一 STA 连路由器，通过 IP / MAC 管理；
- 中文热点名可以用，但部分系统可能显示异常，推荐英文或拼音加编号；
- 之前调试中发现：RTT 通道能启用并 `state: running`，但部分情况下订阅后没有数据流出来，尚未最终定位（怀疑与目标固件 RTT 写入 / 轮询时机有关），接手时请先用 `tests/hardware/stm32f407` 固件复测；
- 成品板（FinishedBoard）项目不在本仓库内。

---

---

## 七、车队（多车 / 租约）

多块板同时用于现场时，MagicLink 提供车队发现与独占租约，详见 [docs/FLEET-AI-OPERATIONS.md](docs/FLEET-AI-OPERATIONS.md)、[docs/FLEET-MDNS.md](docs/FLEET-MDNS.md)。

- **车号**：`PUT /api/v1/fleet/identity {"car":"A123"}` 持久化到 NVS，重启保留；常用脚本 `node scripts/board-fleet-identity.mjs <car> [baseUrl]`。
- **发现**：`GET /api/v1/fleet` 返回 `fleet.self` + `fleet.nodes`；同一局域网内还可通过 UDP 42525 广播（`tools/fleet/discover.mjs`）或 mDNS `magiclink-<id>.local` 找到板子。
- **租约**：`POST /api/v1/fleet/lease {"owner":"tuner-1","seconds":60}` 申请独占；租约活跃时所有控制面写操作必须带 `X-MagicLink-Lease: <owner>`，否则 `409 lease_required`；用完 `DELETE /api/v1/fleet/lease` 或等过期。
- **AI 接管**：`tools/ai_fleet_ops.py` 与 `tools/fleet/lib.mjs` 提供参考实现（发现 → 握手 → 观察 → OTA/GDB → 释放）。
- **操作步骤**：见 [docs/HOWTO.md](docs/HOWTO.md) 第 15 节；接口细节见 [docs/api.md](docs/api.md) 与 [docs/API-ROUTES.md](docs/API-ROUTES.md)。
- **注意（与本仓库构建的关系）**：车队构建沿用单控制者独占（`GET /api/v1/capabilities` 报 `exclusive_connection: true`、`max_connections: 1`），**没有** `role: observer` 只读观察席位；README 前文关于观察者的说明属于含观察者分支，本构建第二个 WS hello 会返回 `connection_busy`。

## 八、许可

GPL-3.0，见 [LICENSE](LICENSE)。
