# MagicLink HTTP / WebSocket API 使用说明

本文是 README 中「共用 API：v1 设计草案」的可操作版本，面向命令行、脚本和第三方客户端。接口路径、字段以当前固件实现为准；`README.md` 中的需求表描述设计意图，二者冲突时以本文件和 `GET /capabilities` 为准。2026-12-18 的第一版新增只读观察者、`maintenance.state` 事件和 `target_execution` 运行态查询；这三项只完成了主机回归和前端构建，尚未烧录到真实设备验证。

- HTTP 基路径：`http://<设备地址>/api/v1`
- WebSocket：`ws://<设备地址>/api/v1/stream`
- AP 模式默认地址：`192.168.4.1`
- 无应用层认证；单控制者互斥，另可加入最多 3 个只读观察者，见下文。
- **车队构建（MagicLink-Fleet）说明**：本仓库的 `magiclink.bin` 沿用单控制者独占模型（`GET /api/v1/capabilities` 报 `exclusive_connection: true`、`max_connections: 1`），**不提供** `role: observer` 只读观察席位；下文关于观察者的段落属于含观察者分支（旧 `MagicLink-Project`）的行为，在本构建中第二个 WS hello 会返回 `connection_busy`。

## 1. 控制权、观察者与连接流程

1. 建立 WebSocket 连接。
2. 发送 hello。省略 `role` 或写 `"role":"control"` 申请唯一控制权；写 `"role":"observer"` 申请只读观察席：

   ```json
   {"op":"hello","version":1}
   {"op":"hello","version":1,"role":"control"}
   {"op":"hello","version":1,"role":"observer"}
   ```

3. 成功后收到 `{"op":"hello","version":1,"connection_id":"<16 位十六进制>","role":"control"|"observer"}`。只有控制者的 `connection_id` 能通过修改接口的控制权检查；观察者也会得到自己的关联 ID，但随时可用于修改的 HTTP 请求都会返回 `409 control_required`。
4. 控制者之后的修改类 HTTP 请求必须携带请求头 `X-MagicLink-Connection: <connection_id>`。
5. 一个控制者（GDB 与 WebSocket 共用控制席位）加最多 3 个只读观察者，总计最多 4 个 WebSocket 会话。控制席位或观察席位已满时，新的 hello 返回 `connection_busy` 并关闭该 WebSocket。
6. 观察者可以查看 GET 接口并订阅数据，但不能修改目标、配置采样/RTT/UART、烧录或升级固件；没有“观察者原地升级为控制者”的消息。控制者断开后观察者仍保持只读，需要断开并重新连接来申请控制权。
7. 关闭 WebSocket 立即释放控制权；异常断线由设备在约 30 秒内检测。GDB 连接时占用控制席位，但观察者仍可加入。

控制席位或观察席位已满时，`hello` 返回（例如另一个客户端或 GDB 已持控制权）：

```json
{"op":"error","error":{"code":"connection_busy"}}
```

## 2. 通用约定

- JSON 修改请求需要 `X-MagicLink-Request: <1–64 字节>`，或在正文中带 `request_id`，两处同时存在时必须一致。相同的 `(connection_id, request_id)` 重放会返回缓存结果并带 `X-MagicLink-Replayed: true`；改变路径/正文会返回 `409 request_id_conflict`。
- 二进制上传（烧录段、`POST /memory/read`）不缓存，必须带 `X-MagicLink-Request`（`/memory/read` 除外）。
- 地址为十六进制字符串（如 `"0x20000000"`），长度单位为字节，周期单位为微秒（最小 1000）。
- 错误正文统一为 `{"error":{"code":"...","message":"...","details":{}}}`；客户端应判断 `code`。
- 常用状态码：`400` 格式错误、`404` 不存在、`409` 控制权/状态冲突、`422` 参数越界、`503` 后端不可用。
- 车队租约（fleet lease）：当本板有活跃控制租约时，所有控制面写操作还必须携带请求头 `X-MagicLink-Lease: <owner>`，否则返回 `409 lease_required`（`details.holder` 为当前持有者）。申请/释放租约见第 3 节末尾的车队端点。

## 3. HTTP 端点

| 方法 | 路径 | 说明 |
| --- | --- | --- |
| GET | `/capabilities` | 能力与限制（版本、控制者/观察者上限、采样周期、上传单位、RTT 通道数、去重槽位等） |
| GET | `/status` | 目标状态、`target_epoch`、控制者、启动 ID、`maintenance`、`target_execution` |
| GET | `/network` / PUT `/network` | 查询/修改 AP/STA；GET 不回显密码 |
| GET | `/network/scan` | 扫描周围 Wi-Fi |
| GET | `/channels` | UART / RTT / 采样器来源与状态 |
| POST | `/target/connect`、`/target/disconnect` | 连接/断开目标 |
| POST | `/target/halt`、`/target/resume` | 暂停/继续 |
| POST | `/target/reset` | 复位，正文 `{"run":true|false}` |
| POST | `/memory/read` | 单次读取，成功返回 `application/octet-stream` |
| POST | `/samplers` | 创建唯一的内存采样器 |
| GET/DELETE | `/samplers/{id}` | 查询/停止采样 |
| PUT | `/uart/0/config` | 配置 UART |
| PUT | `/rtt/config` | 配置 RTT |
| POST | `/flash/jobs` | 创建流式烧录任务（202 + `job_id`） |
| PUT | `/flash/jobs/{id}/segments/{segment_id}` | 按清单顺序上传段原始字节 |
| GET | `/jobs/{id}` | 查询任务：`state`、`bytes_written`、`bytes_total`、`segments_done`、`segments_total`、`complete`、`error` |
| GET | `/fleet` | 车队列表 + 本机身份：`fleet.self`（`dev_id`/`car`/`name`/`version`/`ip`/`boot_id`）、`fleet.nodes`、`fleet.count` |
| PUT | `/fleet/identity` | 写车号 `{"car":"A123"}`（需控制连接；持久化到 NVS，重启保留；最长 32 字符） |
| POST | `/fleet/lease` | 申请控制租约 `{"owner":"tuner-1","seconds":60}`（5..600 秒，超上限截断 600，默认 60） |
| DELETE | `/fleet/lease` | 释放控制租约 `{"owner":"tuner-1"}` |

`GET /capabilities` 在 2026-12-18 第一版公布 `max_connections: 4`、`max_controllers: 1`、`max_observers: 3`、`exclusive_connection: false`、`observer_role: true`、`maintenance_events: true`、`target_execution_query: true`。能力字段只说明协议与固件上限，不代表已经在真实硬件实测吞吐或时序。

`GET /status` 的 `target_state` 仍只有 `unavailable`、`connected`、`disconnected`；`connected` 不表示 CPU 一定在运行。新增的 `target_execution` 取值为 `running`、`halted`、`unknown`、`disconnected`、`unavailable`：仅当控制者是在线的 WebSocket 会话、目标已连接且没有烧录或 OTA 维护时，固件才向后端查询一次硬件调试暂停状态并返回 `running` 或 `halted`；GDB/无人持有、维护、烧录或查询失败都返回 `unknown`。这是粗粒度状态，不是应用存活检测或运行正确性的证明。

### 示例：状态与内存读取

```bash
curl -s http://192.168.4.1/api/v1/status
curl -s http://192.168.4.1/api/v1/capabilities

curl -s -D - -X POST http://192.168.4.1/api/v1/memory/read \
  -H "X-MagicLink-Connection: $CONN" \
  -H "Content-Type: application/json" \
  -d '{"target_epoch":1,"address":"0x20000000","length":4}' \
  --output value.bin
```

`value.bin` 是 4 字节原始小端数据。

### 示例：创建内存采样器

```bash
curl -s -X POST http://192.168.4.1/api/v1/samplers \
  -H "X-MagicLink-Connection: $CONN" \
  -H "X-MagicLink-Request: sampler-1" \
  -H "Content-Type: application/json" \
  -d '{"target_epoch":1,"period_us":10000,"ranges":[{"id":1,"address":"0x20000000","length":4}]}'
```

返回中的 `source`（如 `memory/3`）用于 WebSocket 订阅。`target_epoch` 来自 `/status`，目标复位/烧录后必须重建。

### 示例：UART / RTT 配置

```bash
curl -s -X PUT http://192.168.4.1/api/v1/uart/0/config \
  -H "X-MagicLink-Connection: $CONN" -H "X-MagicLink-Request: uart-1" \
  -H "Content-Type: application/json" \
  -d '{"enabled":true,"baud_rate":115200,"data_bits":8,"parity":"none","stop_bits":1,"usage":"log","rx_gpio":4}'

curl -s -X PUT http://192.168.4.1/api/v1/rtt/config \
  -H "X-MagicLink-Connection: $CONN" -H "X-MagicLink-Request: rtt-1" \
  -H "Content-Type: application/json" \
  -d '{"enabled":true,"control_block_address":null,"search":{"address":"0x20000000","length":131072},"poll_period_us":10000,"channels":[{"id":0,"usage":"log"},{"id":1,"usage":"data"}]}'
```

`control_block_address` 可为 `null`；省略 `search` 时使用后端有界 RAM 范围。`usage` 为 `log` 或 `data`。

### 示例：流式烧录

清单中的 `sha256` 是段数据的 SHA-256（小写十六进制）：

```bash
# 1. 创建任务
curl -s -X POST http://192.168.4.1/api/v1/flash/jobs \
  -H "X-MagicLink-Connection: $CONN" -H "X-MagicLink-Request: flash-job-1" \
  -H "Content-Type: application/json" \
  -d '{"target_epoch":1,"segments":[{"id":1,"address":"0x8000000","length":1024,"sha256":"..."}]}'

# 2. 上传段（顺序必须与清单一致）
curl -s -X PUT http://192.168.4.1/api/v1/flash/jobs/1/segments/1 \
  -H "X-MagicLink-Connection: $CONN" -H "X-MagicLink-Request: flash-seg-1" \
  -H "Content-Type: application/octet-stream" \
  --data-binary @segment.bin

# 3. 轮询
curl -s http://192.168.4.1/api/v1/jobs/1
```

段长度必须是 `flash_program_unit`（当前 1024）的整数倍：使用网页端同样的 `normalizeFlashSegments`（见 `web/src/elf.ts`）把 ELF 加载段对齐到 1024 字节并合并。脚本 `scripts/api-flash.mjs` 已实现完整流程。

## 4. WebSocket 消息

### 客户端 → 设备

```json
{"op":"hello","version":1}
{"op":"hello","version":1,"role":"observer"}
{"op":"subscribe","request_id":"sub-1","sources":["uart/0/rx","rtt/up/0","memory/3"]}
{"op":"unsubscribe","request_id":"unsub-1","sources":["rtt/up/0"]}
```

首次 hello 的成功响应带 `role`；之后的订阅、取消订阅等操作不需要也不接受再次 hello。观察者与控制者都可以订阅，区别是观察者没有修改类 HTTP 权限。每次最多 4 个来源。订阅成功返回 `{"op":"subscribed","streams":[{"source":"...","stream_id":N}]}`。

### 设备 → 客户端事件

| 事件 | 数据 | 说明 |
| --- | --- | --- |
| `stream.started` | `stream_id`、`source`、`reason` | 新流建立（订阅确认后可能再次收到，用于重绑定） |
| `stream.ended` | `stream_id`、`reason` | 流结束（控制丢失、配置变更、烧录开始等） |
| `stream.gap` | `stream_id`、`reason` | 数据缺口，客户端应丢弃未完成帧 |
| `sampler.state` | `stream_id`、`reason` | `running` / `stopped` |
| `job.progress` | `job_id`、`state`、`bytes_written`、`bytes_total`、`segments_done`、`segments_total`、可选 `error` | 烧录进度（约每 8 KiB 或每段结束发送一次；`GET /jobs/{id}` 为准） |
| `target.state` | `target_state`、`target_connected`、`target_epoch`、`controller`、`target_execution` | 目标连接/断开/复位及前后运行态变化；`target_execution` 含义同 `/status`，未知时为 `unknown` |
| `control.changed` | `state`（`acquired` / `released`）、`controller`；控制者收到 `connection_id`，观察者收到的事件不含该字段 | 控制权变化，用于刷新页面状态；观察者不会因此自动获得控制权 |
| `maintenance.state` | `active`（布尔） | 固件升级维护窗口开始/结束。`active:true` 时 RTT 轮询与内存采样循环暂停，UART 接收继续；`false` 后任务按原配置继续。维护期间修改接口被拒绝；若升级后设备重启，连接会直接断开而不会保证收到结束事件 |

事件可能因断线遗漏；客户端应以 `GET /status`、`GET /capabilities` 等查询为准。观察者可收到广播事件，但不会收到控制者的 `connection_id`。

### 二进制数据帧

Text 消息是 JSON；Binary 消息是数据包，40 字节头部 + 载荷，小端：

| 偏移 | 类型 | 含义 |
| --- | --- | --- |
| 0 | u16 | 魔数 `0x4c4d` |
| 2 | u8 | 版本 = 1 |
| 3 | u8 | 类型：1 = 文本日志/CSV/JustFloat，2 = 内存采样载荷（见下） |
| 4 | u16 | 位 0：gap 标志 |
| 6 | u16 | 头长度 = 40 |
| 8 | u32 | `stream_id` |
| 12 | u32 | 序号（连续） |
| 16 | u64 | 设备时间戳（微秒） |
| 24 | u64 | 流内字节位置 |
| 32 | u32 | 载荷长度 |
| 36 | u32 | 保留 = 0 |
| 40 | ... | 载荷 |

文本载荷按配置解析：CSV（每行逗号分隔）或 JustFloat（`float32 * 列数` + `00 00 80 7f` 帧尾）。内存采样载荷（类型 2）为小端二进制，格式如下：

| 偏移 | 类型 | 含义 |
| --- | --- | --- |
| 0 | u32 | 范围数量 `count` |
| 4 | — | 第 1 个范围记录 |
| 4+0 | u32 | 范围 `id`（与创建采样器时一致） |
| 4+4 | u16 | 状态：0 成功，1 读取错误，2 控制丢失 |
| 4+6 | u16 | 保留 = 0 |
| 4+8 | u64 | 相对本轮开始的时间戳（微秒） |
| 4+16 | u64 | 读取耗时（微秒） |
| 4+24 | u32 | 实际数据长度 |
| 4+28 | ... | 原始数据（按范围声明的长度） |

后续范围记录紧接在前一个的 `4+28+length` 处。`POST /memory/read` 的响应则是纯原始字节，不含此头部。

## 5. 调用示例脚本

Node.js ≥ 22（使用内置 WebSocket 与 TypeScript 类型擦除）：

```bash
# 订阅 UART / RTT 日志并打印，持续 5 秒
node scripts/api-stream.mjs http://192.168.4.1 uart/0/rx --seconds 5
node scripts/api-stream.mjs http://192.168.4.1 rtt/up/0 --rtt-search 0x20000000:131072 --log --seconds 5
node scripts/api-stream.mjs http://192.168.4.1 rtt/up/1 --rtt-search 0x20000000:131072 --columns 2 --format csv

# 创建内存采样器并订阅
node scripts/api-stream.mjs http://192.168.4.1 memory --address 0x20000000 --period 10000 --type u32 --seconds 5

# 整份 ELF 流式烧录并校验
node scripts/api-flash.mjs http://192.168.4.1 path/to/firmware.elf
```

两个脚本都会先完成 `hello` 握手。脚本不会自动重试硬件操作；失败时以非零状态退出并打印设备错误码。

## 6. 已知限制

- 没有认证和 TLS，仅适合可信局域网/直连 AP。
- 车队控制租约：同一时间一个板只能被一个 `owner` 持有；其它客户端（包括 AI）申请时返回 `409 lease_required`（`details.holder`、`details.remaining_ms`），必须等其过期（默认 60 秒，最长 600 秒）或由持有者 `DELETE` 释放；租约属于板级状态，与 WebSocket 控制权独立生效。
- 只有一个控制席位和最多 3 个只读观察席；现有 `api-stream.mjs` / `api-flash.mjs` 脚本仍发送不含 `role` 的 v1 hello，因此只申请控制权，不会顶掉已有控制者，被占用时以 `connection_busy` 失败退出。第一版还没有带观察者选项的脚本；如需作为观察者共存，客户端要显式发送 `role: "observer"`，此时只能查看/订阅。
- 幂等去重窗口为每个连接 8 个槽位、60 秒；短时间内用不同 `X-MagicLink-Request` 发起超过 8 个修改请求会返回 `429 request_cache_full`，断开并重连可清空窗口。
- 目标烧录只接受 ARM ELF32 小端、可执行段位于 `0x08000000–0x081FFFFF`，且需按 1024 字节对齐。
- 烧录失败不续传，必须重新创建任务。
- 采样器只有 1 个；烧录、复位、断开或 `target_epoch` 变化后失效，需要客户端重新创建。
- 2026-12-18 新增的观察者、维护事件和 `target_execution` 仅完成主机自动化测试与前端构建；尚无上板验证记录，不能据此声称观察席位在真实并发连接、升级广播或 STM32 运行态查询上的行为已通过实测。


当前完整工程位于 E:\\agents\\opencode\\ESP32\\MagicLink-Project，包含已实现功能和操作说明，直接看该目录的 README.md。
