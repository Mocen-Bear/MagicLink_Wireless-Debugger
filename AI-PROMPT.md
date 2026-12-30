# 发给 AI 的提示词

把下面整段复制给 AI，让它能访问本仓库（克隆或直接在工作目录里）。改掉 `<车号>` 和 `<板IP>` 两个位置即可。

---

你要帮我改一块 ESP32-S3 无线调试器板子的固件，并让它能远程烧录、观察一块 STM32 目标板。先读根目录 `README.md`，源码在 `components/`、`main/`、`scripts/` 下，按下面做。

## 背景

- 仓库根目录就是 ESP-IDF 工程：`components/`、`main/`（源码）、`scripts/`（辅助脚本）、`docs/`（指南与接口）、`firmware/`（预编译镜像）、`evidence/`（验证记录）。
- ESP32 板子的热点名由 MAC 后 3 字节自动生成（`MagicLink-<6位>`），**不要**手工改热点名。板子身份字段：`device_id`（MAC 后 3 字节）和可写的车号 `car`（存 NVS）。
- 现场路由器：SSID `Magician`，密码 `robomaster`。板子默认没连路由器，需要配 STA。

## 第一步：配网络和车号

1. 电脑先连板子热点（不会就先看 `docs/guides-zh/怎么烧进ESP32.md`），访问 `http://192.168.4.1/`，在「网络」面板填现场路由器 SSID `Magician` 和密码 `robomaster` 保存；或跑：
   `node scripts/board-network.mjs Magician robomaster`（在仓库根目录下）。
2. 查 `GET /api/v1/network`，确认 `sta.connected=true`，记下 `sta.ip`、`device_id`、`mdns_host`。
3. 写车号（把 `<车号>` 换成你要的名字）：
   `node scripts/board-fleet-identity.mjs <车号> http://192.168.4.1`
   这台板子之后在车队里就按 `car=<车号>` 区分。

## 第二步：确认板子身份

在连着现场路由器 `Magician` 的电脑上：

```
node tools/fleet/discover.mjs
```

找到 `car=<车号>` 对应的那条，记下它的 `ip` 和 `dev_id`。后续所有请求把 `<板IP>` 换成它。同网有多块板时，**必须用 `car` 和 `dev_id` 对齐**，别操作错板。

## 第三步：取得控制权

一块板同时只有一个控制者。

1. 连 `ws://<板IP>/api/v1/stream`，发 `{"op":"hello","version":1}`，拿回 `connection_id`。
2. 之后所有修改类 HTTP 请求都要带两个头：`X-MagicLink-Connection: <connection_id>` 和 `X-MagicLink-Request: <随机 id>`。
3. 如果 `GET /api/v1/capabilities` 显示 `exclusive_connection: true`，说明没有只读观察者，第二个人会被 `connection_busy` 拒绝——这是正常的。

## 第四步：远程烧录 STM32

参考 `scripts/remote/_flash_d2_final.py`（先改 `HOST` 为目标板 IP）：

1. `GET /api/v1/status` 拿 `target_state` 和 `target_epoch`；没连接就先 `POST /api/v1/target/connect`。
2. 用最新的 `target_epoch` 建烧录任务：`POST /api/v1/flash/jobs`，body `{target_epoch, segments:[...]}`；`segments` 由 ELF 加载段按 1024 字节对齐合并、每段带 `sha256`。
3. 逐段 `PUT /api/v1/flash/jobs/{job_id}/segments/{segment_id}`，`Content-Type: application/octet-stream`，body 是段原始字节。
4. 轮询 `GET /api/v1/jobs/{job_id}` 到 `state == "succeeded"`。
5. 烧完板子自动复位，再 `GET /api/v1/status` 确认 `target_epoch` 增加。

## 第五步：验证固件真的在跑

- 读内存：`POST /api/v1/memory/read`，body `{"target_epoch":<ep>,"address":"0x20000000","length":16}`，测试固件应读出 `de c0 a7 11 ...`（cookie `0x11A7C0DE`）。
- 实时采样：`POST /api/v1/samplers` 创建采样器，再在 WebSocket 上 `subscribe` `memory/<n>`，应收到 `ML` 开头的二进制帧。
- 需要看日志时用 `PUT /api/v1/rtt/config`，返回 `state: searching` 即生效。

## 第六步：改固件

改 `components/` 下对应模块的源码（例如 `components/magiclink_network/magiclink_network.c` 的网络/热点逻辑，或 `components/magiclink_services/magiclink_fleet.c` 的车队/车号逻辑），用 ESP-IDF v6.1.0、`esp32s3` 目标重新编译；改完把新镜像按 `firmware/esp32/` 里的地址表烧回 ESP32 板子，再按第二步重新确认板子在线。

## 约束

- 不要跨过控制权去改别人的板；多块板时用 `car` + `dev_id` 双重核对。
- 烧录、采样、改配置都以 `GET /status` 的当前 `target_epoch` 为准。
- 接口失败先看错误正文里的 `code`（如 `connection_busy`、`lease_required`、`request_id_conflict`），再查 `docs/guides/api.md`。
- 需要多人共用一块板时，先 `POST /api/v1/fleet/lease` 申请租约，写请求带 `X-MagicLink-Lease`。

先读 `README.md` 并向我复述你打算做的步骤，再开始执行。
