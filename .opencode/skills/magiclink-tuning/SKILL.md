---
name: magiclink-tuning
description: MagicLink 调车技能。当手上有 MagicLink ESP32-S3 无线调试器仓库，需要认准目标车、给 ESP32 配现场路由器或写车号、拿独占控制权、远程烧录/读内存/采样/看 RTT 日志，或改 ESP32 源码重编烧回时使用。触发词：MagicLink、调车、连板子、烧 STM32、改 ESP32 固件、discover.mjs、AI-PROMPT。
---

# MagicLink 调车（ESP32-S3 无线调试器 + STM32 目标）

拿到本 skill 和仓库后直接按流程干活，不要回头问用户该怎么做。缺失信息按规则自己取；只有「车号」这类必须由人指定的值才问用户。

## 0. 定位仓库

本文件在仓库的 `.opencode/skills/magiclink-tuning/SKILL.md`。把 shell 工作目录切到仓库根目录（能看到 `README.md`、`components`、`main` 的那一层），之后所有命令都在仓库根下运行。

```powershell
Get-ChildItem   # 应看到 README.md、components、main、scripts、docs、firmware、evidence
```

### 关键文件（按需读）

| 用途 | 路径 |
|---|---|
| 总说明 | `README.md` |
| 完整接口 | `docs/guides/api.md` |
| 车队/多车 | `docs/guides/FLEET-AI-OPERATIONS.md`、`docs/guides/FLEET-MDNS.md` |
| 改固件源码 | `components/`、`main/` |
| 发现板子 | `tools/fleet/discover.mjs`（配套 `lib.mjs`） |
| 配路由器/写车号 | `scripts/board-network.mjs`、`scripts/board-fleet-identity.mjs` |
| 远程烧录参考 | `scripts/remote/_flash_d2_final.py`（先改 `HOST` 为目标板 IP） |
| 观察参考 | `scripts/remote/_final_flow5.py` |
| STM32 测试目标 | `firmware/stm32-test/STM32-Target-Test/`（`src/main.c`、`build.ps1`） |
| ESP32 烧录地址 | `firmware/esp32/`（`bootloader.bin@0x0` 等） |

### 现场网络（不用问）

- 现场路由器：SSID **`Magician`**，密码 **`robomaster`**。
- 板子出厂默认没连路由器，要先配 STA；热点是 `MagicLink-<device_id>`。

## 1. 认字段

| 字段 | 是什么 | 怎么用 |
|---|---|---|
| `car` | 车号/名字，存 NVS，掉电不丢，人手动写 | 认车的首选 |
| `dev_id` / `device_id` | MAC 后 3 字节 | 兜底，和 `car` 一起核对 |
| `ip` | STA 连上路由器后 DHCP 分配 | 不要写死，现取 |
| `name` / `mdns_host` | `<车号>.local`、`magiclink-<dev_id>.local` | 解析不了就用 `ip` |

不要手工改热点名前缀或热点名，固件按 `device_id` 自动拼。

## 2. 配网络、写车号（一次性，无需重编）

电脑连到板子热点后，在仓库根目录下跑：

```powershell
node scripts/board-network.mjs Magician robomaster
node scripts/board-fleet-identity.mjs <车号> http://192.168.4.1
```

网页等价：连板子热点 → 打开 `http://192.168.4.1/` → 「网络」面板填 `Magician` / `robomaster` → 保存。

核对：`GET /api/v1/network` 里 `sta.connected == true`，记下 `sta.ip`、`device_id`；`GET /api/v1/fleet` 里 `fleet.self.car == <车号>`。断电重启仍保留。

`<车号>` 由用户给；没给就问。多车现场各写各的，不重名。

## 3. 找到并认准目标板

电脑连到 `Magician` 后，在仓库根目录下：

```powershell
node tools/fleet/discover.mjs          # 人读
node tools/fleet/discover.mjs --json   # 机读
```

- 每块板每 2 秒发 UDP 广播（端口 42525），`discover.mjs` 靠它列出同网所有板。
- 按 `car` 对上号，再用 `dev_id` 复核，然后取该行 `ip`。
- 也可 `GET /api/v1/fleet` 看 `fleet.self` 和 `fleet.nodes`。
- 拿不到：确认路由器没开 AP/客户端隔离；电脑在 2.4G；板子 `sta.connected` 为 true。

## 4. 拿独占控制权

一块板同一时刻只有一个控制者（`GET /api/v1/capabilities` 显示 `exclusive_connection: true`、`max_connections: 1`，没有只读观察角色）。

1. 连 `ws://<板IP>/api/v1/stream`，发 `{"op":"hello","version":1}`，拿回 `connection_id`。
2. 之后所有修改类 HTTP 请求带两个头：`X-MagicLink-Connection: <connection_id>`、`X-MagicLink-Request: <随机 id>`。body 里若写 `request_id`，必须与这个头一致。
3. 第二个 hello 会收到 `connection_busy`——正常，等对方释放。
4. 多人共用一块板：先 `POST /api/v1/fleet/lease`，body `{"owner":"<你的名字>","seconds":60}`（默认 60，最长 600），写请求再加 `X-MagicLink-Lease: <你的名字>`；不带会被 `409 lease_required` 挡；用完 `DELETE /api/v1/fleet/lease`。

## 5. 远程烧录 STM32

参考 `scripts/remote/_flash_d2_final.py`（先改 `HOST` 为目标板 `ip`）。顺序：

1. `GET /api/v1/status` 看 `target_state`、`target_epoch`；未连接先 `POST /api/v1/target/connect`（带控制头）。
2. 重新 `GET /api/v1/status` 取当前 `target_epoch`，后面烧录/采样都用它。
3. 解析 ELF 加载段，按 1024 字节对齐合并（`flash_program_unit=1024`），每段算 `sha256`，得 `[{id, address, length, sha256}, ...]`。
4. `POST /api/v1/flash/jobs`，body `{target_epoch, segments:[...]}`。
5. 按序 `PUT /api/v1/flash/jobs/{job_id}/segments/{segment_id}`，`Content-Type: application/octet-stream`，body 是原始字节。
6. 轮询 `GET /api/v1/jobs/{job_id}` 到 `state == "succeeded"`。
7. 烧完自动复位；再 `GET /api/v1/status` 看 `target_epoch` 是否增加。

## 6. 观察和验证

- 读内存：`POST /api/v1/memory/read`，body `{"target_epoch":<ep>,"address":"0x20000000","length":16}`，返回原始小端字节。测试固件 RAM 里放了 cookie `0x11A7C0DE`，应读出 `de c0 a7 11 ...`。
- 实时采样：`POST /api/v1/samplers`（`target_epoch`、`period_us` 最小 1000、`ranges`）→ WebSocket `{"op":"subscribe",...,"sources":["memory/<n>"]}`，收到 `ML` 魔数二进制帧。
- RTT 日志：`PUT /api/v1/rtt/config`，返回 `state: searching` 即生效。
- 实际写法参考 `scripts/remote/_final_flow5.py`。

## 7. 改 ESP32 固件（只有用户要改代码时才做）

先进入 ESP-IDF v6.1.0 环境，再：

- `idf.py set-target esp32s3`、`idf.py build`。
- 改了 Web 前端才需要 `cd web && npm ci && npm run build`（生成 `components/magiclink_web/svelteesp32.h`）；不改前端不动。
- 常见改动点：`components/magiclink_network/magiclink_network.c`（网络/热点前缀）、`components/magiclink_services/magiclink_fleet.c`（车队/车号/租约）。
- 新镜像烧回 ESP32：`bootloader.bin@0x0`、`partition-table.bin@0x8000`、`magiclink.bin@0x10000`、`ota_data_initial.bin@0x810000`（见 `README.md` 1.3）。
- 改完重新跑第 3 步确认板子在线、`car` 没丢。

## 8. 错误码对照

| 错误 | 含义 | 处理 |
|---|---|---|
| `connection_busy` | 已有控制者 | 等对方断开；或让对方释放租约 |
| `control_required` | 没带有效的 `X-MagicLink-Connection` | 重新 WS hello 拿 `connection_id` |
| `lease_required` | 有人持租约而你没带 `X-MagicLink-Lease` | 申请租约或带正确 owner |
| `request_id_conflict` / 400 | 头与 body 的 request_id 不一致 | 两者写同一个随机值 |
| `sha256_required` | 远程 OTA 缺 `X-MagicLink-SHA256` | 补上 app 镜像 SHA-256 |
| `STA configuration disabled` | 板子还没配路由器 | 回第 2 步 |

## 9. 验收（做完这些才算通）

- `discover.mjs` 能按 `car` 列出目标板，`dev_id` 与预期一致；
- `GET /api/v1/status` 200，`target_state` 有值；
- WS hello 拿 `connection_id`，第二个 hello 得 `connection_busy`；
- 烧录轮询到 `succeeded`，`target_epoch` 增加；
- 读内存出 `de c0 a7 11 ...`；采样收到 `ML` 帧；
- 现场看 STM32 板：不响、PH10 蓝灯 1Hz 闪；ESP32 仍在 `Magician` 网内。

## 10. 纪律

- 永远 `car` + `dev_id` 双重核对，别凭 IP 猜；IP 会变。
- 一次只操作一块板，拿控制权再动手；不跨过控制权改别人的板。
- 烧录/采样/改配置全用 `GET /status` 当前 `target_epoch`。
- 不改热点名前缀/热点名；不往脚本里写死 IP。
- 不确定就查 `docs/guides/api.md` 和 `README.md`，别猜接口。
