# 多板 / 多车场景：现场路由器下的发现与访问

## 1. 每块板的身份

- `device_id`：MAC 后 3 字节，6 位大写十六进制（如 `F7840C`），可在 `GET /api/v1/network` 的 `device_id` 字段确认。
- 默认热点名：`MagicLink-<device_id>`（如 `MagicLink-F7840C`）；已保存过 AP SSID 的板子仍用 NVS 里的旧值。
- 专属主机名：
  - 热点内 DNS：`magiclink-<id>.lan`、`<id>.lan`（device_id 小写，如 `magiclink-f7840c.lan`、`f7840c.lan`），另有通用名 `magiclink.lan`。
  - mDNS：`magiclink-<id>.local`（device_id 小写，如 `magiclink-f7840c.local`），热点内和 STA 连上路由器后都会发布机会（STA 获取 IP 时通过 hook 重新发布；需 `CONFIG_MDNS_PREDEF_NETIF_STA=y`）。
- `GET /api/v1/network` 现在同时返回 `mdns_host`（`magiclink-<id>.local`）和 `lan_host`（`magiclink-<id>.lan`）。

## 2. 现场组网

1. 路由器：关闭 AP 隔离 / 客户端隔离；建议给每块板保留 DHCP 地址或做静态绑定。
2. 每块板配 STA（网页「设备 → 网络」或 `PUT /api/v1/network`），保存后写入 NVS。推荐统一 SSID，AP 仍保留，方便现场兜底直连。
3. 调车人的电脑连同一路由器的 Wi-Fi。
4. 每台车的 ESP32 连路由器后，板子通过 `mdns_init()` + STA hook 发布 `magiclink-<id>.local`，同时路由器 DHCP 可查 STA IP。

## 2b. UDP 42525 广播发现（不依赖 mDNS/DHCP）

每块板启动后会在 UDP 42525 广播信令，同网段（同一路由器或同一 SoftAP 子网）的板子互相可见，无需 broker：

- `MAGICLINK/1 BEACON boot=<hex16> dev=<hex16> car=<label> name=<hostname> ver=<ver> ip=<ip> tag=<free>`：每 2 秒广播一次。
- `MAGICLINK/1 QUERY boot=<hex16> dev=<hex16>`：板子启动/请求时发出，收到者立即回 REPLY。
- `MAGICLINK/1 REPLY ...`：响应 QUERY。

查在线车队：`curl http://<board-ip>/api/v1/fleet`，返回 `fleet.self` 与 `fleet.nodes`（含 `car`、`dev_id`、`ip`、`version`、`age_ms`）。也可用 `tools/fleet/discover.mjs`、`tools/fleet/lib.mjs`（Node 发现与统一会话客户端）。

## 3. 让 AI 精准识别目标板

推荐顺序：

1. 先用 `device_id`（来自 `GET /api/v1/network` 或热点 SSID 后缀）做唯一身份；把设备号抄到车号贴纸上最可靠。
2. 用 `mDNS` 名解析：`http://magiclink-<id>.local/`（`ping magiclink-<id>.local` 或 `dns-sd -B` / `avahi-browse` 可查列表）。
3. 如果 `.local` 被某些系统或路由器过滤组播，改用 `GET /api/v1/network` 的 `sta.ip` 或路由器 DHCP 列表里的 IP。
4. 若同一现场出现后 3 字节 MAC 冲突（概率很低但仍可能，尤其不同批次模块），需改为可自定义车号字段（当前未实现）。

### 用 Node 扫描（示例，不依赖仓库）

```js
// 对每块板：
const r = await fetch(`http://${ip}/api/v1/network`);
const s = await r.json();
console.log(s.device_id, s.mdns_host, s.sta.connected ? s.sta.ip : 'no-sta');
```

把候选 IP 批量列出来后按 `device_id` 匹配即可。

## 4. 远程烧录、观测、调试

- 协议与热点内完全一致：`http://<host>/api/v1/...`，WebSocket `ws://<host>/api/v1/stream`，GDB 端口 3333。
- 控制权：同一板同一时刻只有一个控制者（独占连接）；多个 AI/人同时操作会被拒绝（新 WS hello 返回 `connection_busy`）。本车队构建不提供 `observer` 只读角色，见 `GET /api/v1/capabilities`。
- 修改类 HTTP 请求需带控制连接的 `X-MagicLink-Connection` 与 `X-MagicLink-Request`。
- 安全性：共享路由器下 API 没有账号体系，靠 Wi-Fi 密码 + 网络隔离保护；不要在公共路由器的开放/弱密码环境里长期连。

## 5. 已知限制与待办

- 合并后已在 ESP-IDF 6.1.0（esp32s3）编译通过，产物 `MagicLink-Fleet/build/magiclink.bin`（约 1.39MB），ELF 中已链接 `magiclink_fleet_start` / `magiclink_dns_server_start` / `fleet_task`；**尚未在真机做过批量上板回归**。
- `.local` 依赖组播 DNS；不少安卓设备/企业路由器不解析 `.local`，请以 `.lan`（热点内）、`sta.ip` 或 DHCP 列表为准。
- 车号自定义：目前身份是 MAC 后 3 字节；如果现场需要“1号车/2号车”这类可读标签，需要再加一个 NVS 标签字段并同步到 AP SSID、mDNS 名与 `/network` 返回。
- 上板验证清单：烧录 `build/magiclink.bin` 到 `0x10000` → 配 STA 连现场路由器 → 从同一路由器的电脑 `curl http://magiclink-<id>.local/api/v1/network` → 确认 `sta.connected=true` 且返回 IP → 多板同时在线时 `GET /api/v1/fleet` 能列出彼此节点 → 依次做远程烧录与 GDB 连接。
