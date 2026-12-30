# 车队联调准备（2026-12-28）

## 现场 Wi-Fi（来自手机截图）

- SSID: `Magician`
- 密码: `robomaster`
- 加密: 手机详情页显示带锁（已保存），未显示频段；笔记本扫描列表里始终未出现该 SSID

## 本机已做的准备

1. 在 WLAN 接口添加了 `Magician` 用户配置文件（WPA2-PSK / AES / 密码 `robomaster`，自动连接）。
2. 本机当前连在 `MagicLink-F7840C`（板子默认热点，192.168.4.1，`car=D1`，`dev_id=907069f7840c`）。
3. 多次断开/重扫，`netsh wlan show networks mode=bssid` 只看到：
   - `eduroam` / `ShanghaiTech` / `ShanghaiTech-Guest`（5 GHz，频道 149，33~38%）
   - `MagicLink-F7840C`（2.4 GHz，频道 1，83~86%）
   没有 `Magician`。`netsh wlan connect name=Magician` 返回：`The network specified by profile "Magician" is not available to connect.`

## 手机端 Wi-Fi 详情（15:54 手机截图）

- 手机已保存 `Magician`（显示「已保存」不是「已连接」），自动连接已开
- 分享二维码弹窗明确：SSID `Magician`，密码 `robomaster`
- 手机当前走 5G 移动数据（状态栏 5G + 7.30 MB/s），并未接在 `Magician` 上

## 结论与卡点

- `Magician` 的 SSID/密码已确认，但本机无线网卡扫描不到它，因此无法让电脑和板子同时在同一个 `Magician` 网段里做：
  - `node tools/fleet/discover.mjs` 真板发现
  - 多板同网段车号/租约互斥回归
- 需要确认其中一个：
  1. `Magician` 是 2.4G 还是 5G（ESP32-S3 只支持 2.4G；若是 5G 路由器，则需开 2.4G 或换 AP）；
  2. 路由器是否隐藏 SSID / 开了 AP 隔离 / 限速频段；
  3. 现场 AP 是否距离较远或未上电（手机连的是 5G 另一台 AP，笔记本位置搜不到）。

## 电脑侧当前可用状态

- 已以 `MagicLink-F7840C` 热点完成 UDP 42525 发现：`car=D1 dev_id=907069f7840c ip=192.168.4.1`。
- 主机侧测试 `node tools/fleet/test-discover.mjs` 两项 PASS（发现解析 + 租约门控）。
- 两块固件均已编译完成：magiclink 1,380,000 B / MagicLink-Fleet 1,387,440 B。
