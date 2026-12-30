# 多车 / 多 AI 远程操作建议（现场路由器组网）

配套文档：`docs/FLEET-MDNS.md`（发现与访问方式）。本文回答“多块 ESP32 各装一辆车，连同一路由器，调车人的 AI 能否精准识别目标车并完成远程烧录 + 观测 + 调试全流程”。

## 结论

**可以做到“基本可行”，但前提是补上 3 件事：**

1. 现场路由器关闭客户端隔离 / AP 隔离，并尽量做 DHCP 静态绑定（按 MAC）。
2. 每台车有一个可读、可核对的“车号”标识（**已实现**：`PUT /api/v1/fleet/identity {"car":"A123"}` 写入 NVS，重启保留；`GET /api/v1/fleet` 的 `fleet.self.car` 回读，`dev_id`（MAC 后 3 字节）仍作为唯一兜底）。
3. 控制权串行化：同一块板同一时刻只允许一个控制连接（已有）；多 AI 想“预留整块车”用**控制租约** `POST /api/v1/fleet/lease {"owner":"tuner-1","seconds":60}`，别人再申请或写控制面会收到 `409 lease_required`，需带 `X-MagicLink-Lease: <owner>` 才放行。

其余（mDNS 发现、HTTP/WS 远程烧录与观测、GDB 端口 3333）已有实现，但**本次改动尚未上真机批量验证**。

## 1. AI 如何“精准识别自己要调的那台车”

按可靠性从高到低：

| 方式 | 做法 | 可靠性 | 说明 |
|---|---|---|---|
| 车号（car）对照 | 先 `PUT /api/v1/fleet/identity {"car":"A123"}` 写车号，之后 `GET /api/v1/fleet` 读 `fleet.self.car`，或 UDP 42525 信令里的 `car=` | 最高 | 人可读；持久化到 NVS（namespace `magiclink_fleet`, key `car`），重启保留 |
| `dev_id` 核对 | `GET /api/v1/fleet` 的 `fleet.self.dev_id` / `fleet.nodes[].dev_id`，或 `GET /api/v1/network` 的 `device_id` | 高 | MAC 后 3 字节，唯一化兜底；与 `car` 一起看最稳 |
| mDNS 名 | `http://magiclink-f7840c.local/api/v1/fleet` | 中 | 依赖组播；部分路由器/安卓不解析 `.local` |
| DHCP 绑定表 | 路由器后台按 MAC 查 IP，或做静态绑定 | 中高 | 需要路由器权限；IP 稳定后最省事 |
| UDP 42525 发现 | `MAGICLINK/1 BEACON/QUERY/REPLY`（2 秒一 broadcast），或 `tools/fleet/discover.mjs` | 中高 | 同网段互相可见，无需 DHCP/mDNS |

**注意**：`dev_id`（`device_id`）取 MAC 后 3 字节，理论上不同批次模块可能撞车；现在已可用 `car` 车号字段区分（`fleet.self.car` 为空时退回 `dev_id`）。租约默认 60 秒，注意 `POST /api/v1/fleet/lease` 会覆盖过期租约。

## 2. 远程烧录 + 观测 + 调试全流程（AI 侧动作顺序）

1. 连上现场路由器 Wi-Fi（或同一有线 LAN）。
2. 发现候选：`GET /api/v1/fleet`（按 IP 或 mDNS 名）→ 读出 `fleet.nodes[].car` / `dev_id` / `ip` / `version`，或 `GET /api/v1/network` 看 `device_id`、`sta.connected`、`sta.ip`。
3. 与目标车号（`car`）核对，确认拿的是对的板；没有车号时退回 `dev_id`。
4. 申请控制租约（可选，多 AI 同场建议）：`POST /api/v1/fleet/lease {"owner":"tuner-1","seconds":60}`，成功返回 `granted`；被占用返回 `busy` + `holder` + `remaining_ms`。
5. 建立控制连接（WS `/api/v1/stream`）；写类 HTTP 请求要带 `X-MagicLink-Connection` 与 `X-MagicLink-Request`；**有活跃租约时还要带 `X-MagicLink-Lease: <owner>`**，否则返回 `409 lease_required`。
6. 远程烧录：`POST /api/v1/ota` 以二进制 body 上传新固件。**必须**同时带：
   - `X-MagicLink-Connection`: 当前控制连接的标识（没有有效控制权会返回 `409 control_required`，调试占用中会返回 `409 debug_busy_or_control_required`）
   - `X-MagicLink-SHA256`: 新固件 app 镜像的 SHA-256（缺了会返回 `400 sha256_required`）
   上传是顺序写入，提交后切 boot 分区并靠 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` 做自愈回滚；用 `GET /api/v1/ota` 可查当前版本/状态。
7. 观测：读日志流、变量、状态。注意：本车队构建沿用单控制者独占（`GET /api/v1/capabilities` 报 `exclusive_connection=true`、`max_connections=1`），**没有** `observer` 只读角色；第二个 WS hello 会得到 `connection_busy`。需要旁观时等控制者断开，或在控制者侧代为转发。
8. 调试：GDB 连 `<host>:3333`，attach 到目标；调试前确认控制权在自己手里（烧录与调试互斥，走 GDB 时 OTA 会被拒）。
9. 结束：`DELETE /api/v1/fleet/lease {"owner":"tuner-1"}` 释放租约，断开 WS，避免长期占用导致别的 AI 被 `409 control_required` / `409 lease_required` 挡住。

## 2b. “所有人连同一个路由器，每块板同一时间只有一个人调”能直接成立吗？

能“找到”的前提是身份可核对；能“独占”已经由控制权机制保证。具体分三层：

**A. 找得到（发现）**
- IP 已固定后，最稳的是直接 `http://<ip>/api/v1/fleet`，用 `fleet.self.car`（车号）或 `dev_id` 核对是不是自己要的车。
- 也可以 `http://magiclink-<device_id>.local/`（mDNS）。
- 同网段（同一路由器 / 同一 SoftAP）还可靠 UDP 42525 的 `BEACON`/`REPLY` 自动列出所有车，无需 DHCP；`tools/fleet/discover.mjs` 可直接用。
- 注意：路由器上 DHCP 静态绑定只保证 IP 不变；可读车号已由 `car`（`PUT /api/v1/fleet/identity`）解决，`dev_id`/`device_id` 仍作唯一兜底。
- 浏览器/系统对 `.local` 的支持参差，脚本里优先用固定 IP 或 UDP 发现。

**B. 同一时间只有一人调（独占）**
- 已有：同一块板只允许 1 个控制者，第二个控制请求返回 `connection_busy`（新 WS hello 被拒）。本车队构建不提供只读观察者角色（见 capabilities）。
- “预留整辆车”用**控制租约**：`POST /api/v1/fleet/lease {"owner":"tuner-1","seconds":60}`；别人再申请返回 `busy`（`409 lease_required`），写控制面需带 `X-MagicLink-Lease`。默认 60s，最长 600s（申请里写 5..300 会被 clamp 到上限）。
- 所以“多人连同一路由器、各调各的车”没问题；但若两个人/AI 同时想控制**同一块**板，后者会被明确拒绝，不会互相踩。
- 需要“排队等待”的话，是使用方的调度逻辑（或靠租约到期自动释放），不是固件功能。

**C. 需要留意的坑**
- 路由器若开客户端隔离/AP 隔离，电脑访问不到板，发现与烧录都失败。
- 部分路由器/系统屏蔽组播，`.local` 解析不到时退回固定 IP。
- `dev_id`/`device_id` 取 MAC 后 3 字节理论会撞车；真出现时现在可用 `car` 车号区分。
- 没有账号体系，同网任何人都能连；靠 Wi-Fi 密码 + 网络隔离。

## 3. 多车同时操作时的约束

- 每块板独立，互不影响（各自 `device_id`、mDNS 名、推荐独立 DHCP 地址）。
- 同一块板：**1 个控制者（独占连接）**；第二个控制请求会被拒绝（`connection_busy`）。本车队构建没有只读观察者角色，见 `GET /api/v1/capabilities`。
- 多个 AI 共享同一路由器时，建议由一个调度者按 `device_id` 分派，AI 只操作自己被分派的那块板。
- 现场路由器要关闭隔离，否则客户端之间互相访问会被拦，发现和烧录都会失败。

## 4. 安全与现场注意

- API 本身**没有账号体系**，共享路由器下谁都能连；靠 Wi-Fi 密码 + 网络隔离保护，不要在开放/弱密码公共网络上长期连。
- `.local` 被过滤时，用 `sta.ip` 或 DHCP 列表兜底。
- 大规模车上多块板同场时，注意 2.4G 信道拥挤（默认 AP 信道已按 device_id 分散到 1/6/11）。
- 烧录过程中掉电/断联要有回滚，`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` 已打开。

## 5. 上板验证清单（建议按此顺序打通）

1. 单块板：烧录 `build/magiclink.bin` → 配 STA 连现场路由器 → 同网电脑 `curl http://magiclink-<id>.local/api/v1/network` 确认 `sta.connected=true`。
2. 写车号并回读：`PUT /api/v1/fleet/identity {"car":"A123"}`（带 `X-MagicLink-Connection`）→ `GET /api/v1/fleet` 确认 `fleet.self.car=="A123"`；重启一次确认仍保留。
3. 多块板同时在线：`GET /api/v1/fleet` 能列出彼此节点（`fleet.nodes`），确认 `dev_id`/`car` 不重复、都能被分别解析/枚举。
4. 租约互斥：另一客户端 `POST /api/v1/fleet/lease` 拿到 `granted`，第三人再申请得 `busy`+`holder`；写操作不带 `X-MagicLink-Lease` 得 `409 lease_required`，带正确 token 成功；`DELETE` 后恢复。
5. 远程烧录一块板并确认成功、不影响其他板。
6. GDB attach 到其中一块，调试时另一块仍可只读观测。
7. 模拟两个 AI 抢同一块板：确认一个成功、另一个收到 `409 control_required`。

## 6. 本机验证记录（2026-12-28，单块板）

工具：`python tools/fleet/check-checklist.py http://192.168.4.1`（只覆盖单板可做的项；第 1/3/5 项需现场路由器 / 第二块板 / 真实固件）。

- 板子：`dev_id=907069f7840c`，AP `MagicLink-F7840C`，`car=D1`（重启后保留）
- 结果：**PASS 13 / FAIL 0**
  - 清单第 2 项：`PUT /fleet/identity` 写入 `CHK-D1` → GET 回读一致 → 恢复 `D1`，均通过
  - 清单第 4 项：A 得 `granted`；B 得 `409 lease_required`（`holder=chk-a`）；无租约写 → `409 lease_required`；带 `X-MagicLink-Lease: chk-a` 写 → 不再被租约拦（`503 backend_unavailable`，因未接 STM32 目标）；`DELETE` 释放后再写不再报租约
  - 清单第 7 项：控制权被占用时第二个 WS hello 得 `connection_busy`
  - 与本构建一致的期望：`capabilities` 无 `observer_role`、`exclusive_connection=true`、`max_connections=1`（不提供只读观察席）
- 尚未验证：STA 连现场路由器（当前 `STA configuration disabled`）、多板 `fleet.nodes` 互见、OTA 全流程、GDB attach、两块板并发。
