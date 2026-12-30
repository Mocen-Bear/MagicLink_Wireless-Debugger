# 常用接口一览

> 来自原 README，完整接口见 [api.md](api.md)。


| 接口 | 作用 |
| --- | --- |
| GET /api/v1/status | 设备状态 |
| GET /api/v1/capabilities | 能力和限制 |
| GET /api/v1/network | 网络状态 |
| PUT /api/v1/network | 修改 AP / STA / 信道 |
| GET /api/v1/network/scan | 扫描 Wi-Fi |
| POST /api/v1/target/connect | 连接 STM32 |
| POST /api/v1/target/disconnect | 断开 STM32 |
| POST /api/v1/target/halt | 暂停 |
| POST /api/v1/target/resume | 继续运行 |
| POST /api/v1/target/reset | 复位 |
| GET /api/v1/channels | 通道列表 |
| PUT /api/v1/rtt/config | RTT 配置 |
| PUT /api/v1/uart/{id}/config | UART 配置 |
| POST /api/v1/memory/read | 单次读内存 |
| POST /api/v1/samplers | 创建内存采样 |
| GET /api/v1/samplers/{id} | 查询采样 |
| DELETE /api/v1/samplers/{id} | 停止采样 |
| POST /api/v1/flash/jobs | 创建烧录任务 |
| PUT /api/v1/flash/jobs/{id}/segments/{segment_id} | 上传烧录段 |
| GET /api/v1/jobs/{id} | 查询烧录任务 |
| GET /api/v1/fleet | 车队列表 + 本机身份（车号、dev_id、boot_id、各车节点） |
| PUT /api/v1/fleet/identity | 写车号 `{"car":"A123"}`（持久化到 NVS，重启保留） |
| POST /api/v1/fleet/lease | 申请控制租约 `{"owner":"tuner-1","seconds":60}`（5..600 秒，默认 60） |
| DELETE /api/v1/fleet/lease | 释放控制租约 `{"owner":"tuner-1"}` |

## 车队路由补充

- `/api/v1/fleet`：返回 `fleet.self`（`dev_id`/`car`/`name`/`version`/`ip`/`boot_id`）与 `fleet.nodes` 数组、`fleet.count`。PC/AI 用 `car` 选车，`dev_id` 兜底。
- `/api/v1/fleet/identity`：需活控制连接（`X-MagicLink-Connection`），否则 `409 control_required`；`car` 最长 32 字符。
- `/api/v1/fleet/lease`：返回 `409 lease_required` 时说明别的客户端占着这块板；之后所有控制面写操作都要带 `X-MagicLink-Lease: <owner>`，否则返回 `409 lease_required`。`seconds` 超上限按 600 截断，过期自动释放。
- UDP 42525 信令：`MAGICLINK/1 BEACON|QUERY|REPLY boot=<hex16> dev=<hex16> car=<label> name=<hostname> ver=<ver> ip=<ip> tag=<free>`（见 `FLEET-MDNS.md`）。

## 操作提示

- 热点名不会自动知道车号，需要装车后改一次并保存；
- 如果以后做成品板，并要求完全远程烧 STM32，ESP32 需要能控制 STM32 的 NRST 和 BOOT0；
- 车多时建议统一 STA 连路由器，通过 IP / MAC 管理；
- 中文热点名可以用，但部分系统可能显示异常，推荐英文或拼音加编号。