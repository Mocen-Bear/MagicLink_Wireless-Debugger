# MagicLink 热点消失问题：根因与修复（交接必读）

> 适用：ESP32-S3 / ESP-IDF v6.1 / `components/magiclink_network/magiclink_network.c`
> 日期：2026-12-26（最终版）

## 症状

- 电脑/手机扫描里 `MagicLink` 时有时无；偶尔能连上一会儿，之后永久扫不到。
- 串口日志看似正常：`AP started`、`AP config: ssid=MagicLink channel=1 authmode=3`，且没有任何 `AP stopped`（我们最初也没有打印）。
- `netsh wlan connect` 报失败，WLAN-AutoConfig 事件里 `ReasonCode=163851`、`RSSI=255`（AP 宣告了 SSID，但连接时找不到 BSS）。

## 根因（三处叠加，缺一不可）

### 1. `wifi_config_t ap = {0}` 后没有初始化 802.11 基础字段（先修了这个，问题从“永久消失”变成“定时消失”）

```c
wifi_config_t ap = {0};
memcpy(ap.ap.ssid, ...);
memcpy(ap.ap.password, ...);
ap.ap.ssid_len = ...;
ap.ap.channel = ...;
ap.ap.max_connection = 4;
ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
```

其余字段全是 **0**，其中：

| 字段 | 零值后果 | 正确值 |
|---|---|---|
| `beacon_interval` | 0 不在 IDF 合法范围 `[100, 60000]`，beacon 发不出来 | `100` |
| `ssid_hidden` | 0 本身就是“不隐藏”，显式写更安全 | `0` |
| `dtim_period` | 0 | `1` |
| `pmf_cfg.required` | 旧版用 `capable=true`（IDF 6.1 已 deprecated） | `false` |

### 2. 纯 AP 模式下仍调用 `esp_wifi_set_config(WIFI_IF_STA, ...)`

`WIFI_MODE_AP` 下该调用返回 `ESP_ERR_WIFI_MODE`，`apply()` 失败，后续 `esp_wifi_start()` 被跳过。

修复：

```c
err = esp_wifi_set_mode(s_config.sta_enabled ? WIFI_MODE_APSTA : WIFI_MODE_AP);
err = apply(&s_config);
if (err == ESP_OK && config->sta_enabled) { /* 才配置 WIFI_IF_STA */ }
```

### 3. **最关键的一处：`esp_wifi_start()` 之后又调了 `esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20)`**

这是“修好后又定时消失”的真凶，非常隐蔽：

- 该调用在 AP 已启动后**会触发驱动停掉并重启 soft-AP**，串口可见：
  ```
  I (...) magiclink_network: AP started
  W (...) magiclink_network: AP stopped     ← 被 set_bandwidth 打掉
  I (...) magiclink_network: AP started     ← 驱动自动重启
  ```
- 重启后 802.11 栈状态被重置，SSID 只是**间歇性**出现在扫描结果里（实测：
  `netsh wlan show networks` 读的是 Windows 缓存，看起来“一直在”；
  但每 4 秒调一次 `WlanScan` 强制真实扫描，约 100 秒后 `MagicLink` 就**彻底扫不到**了）。
- 旁证：Windows 事件 8002 `ReasonCode=163851`（找不到可用 BSS）、`RSSI=255`。
- `esp_wifi_set_bandwidth()` 的返回值是 `ESP_OK`，**不会报错**，所以只靠返回值无法发现。

**结论：不要调用 `esp_wifi_set_bandwidth()`。** AP 带宽默认就是 HT20，本来就是我们想要的结果。

> ⚠️ 不要试图用 `ap.ap.secondary = WIFI_SECOND_CHAN_NONE` 来“关掉 HT40”——
> `wifi_ap_config_t` 没有 `secondary` 成员（编译直接报 `has no member named 'secondary'`）。

## 修复后的关键片段（不要删掉这些行）

```c
static esp_err_t apply(const network_config_t *config) {
  wifi_config_t ap = {0};
  wifi_config_t sta = {0};
  size_t ssid_length = strlen(config->ap_ssid);
  memcpy(ap.ap.ssid, config->ap_ssid, ssid_length);
  memcpy(ap.ap.password, config->ap_password, strlen(config->ap_password));
  ap.ap.ssid_len = ssid_length;
  ap.ap.channel = config->ap_channel;
  ap.ap.max_connection = 4;
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
  ap.ap.pmf_cfg.required = false;
  /* 关键：零值 beacon_interval=0 会让 AP 不再广播；显式填 802.11 基础字段 */
  ap.ap.ssid_hidden = 0;
  ap.ap.beacon_interval = 100;
  ap.ap.dtim_period = 1;
  esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap);
  /* 纯 AP 模式下不能碰 STA 接口，否则返回 ESP_ERR_WIFI_MODE */
  if (err == ESP_OK && config->sta_enabled) {
    memcpy(sta.sta.ssid, config->sta_ssid, strlen(config->sta_ssid));
    memcpy(sta.sta.password, config->sta_password, strlen(config->sta_password));
    sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    err = esp_wifi_set_config(WIFI_IF_STA, &sta);
  }
  return err;
}
```

初始化：

```c
err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
if (err == ESP_OK)
  err = esp_wifi_set_mode(s_config.sta_enabled ? WIFI_MODE_APSTA : WIFI_MODE_AP);
if (err == ESP_OK)
  err = apply(&s_config);
if (err == ESP_OK)
  err = esp_wifi_start();
if (err == ESP_OK)
  esp_wifi_set_ps(WIFI_PS_NONE);
/* 注意：这里绝不能调用 esp_wifi_set_bandwidth(...)！ */
```

## 验收方法（必须用“真实扫描”，不能只看 netsh 缓存）

`netsh wlan show networks` 读的是 Windows 的扫描**缓存**，长测会一直显示 `MagicLink` 在，
造成“热点很稳”的假象。必须用 `WlanScan` 强制真实扫描。仓库根目录已提供 `scan_wifi.py`：

```powershell
python scan_wifi.py 5          # 强制扫描并看结果
```

长测脚本：

```python
import sys, time
sys.path.insert(0, r'<repo-path>')
from scan_wifi import force_scan, visible
seen = total = 0
t = time.time()
while time.time() - t < 120:
    force_scan(); time.sleep(4)
    has, n = visible(); total += 1
    if has: seen += 1
    print('%5.1f' % (time.time() - t), 'ML' if has else '-', 'n=%d' % n)
print('seen', seen, '/', total)
```

验收标准：

- [ ] 连续 120 秒强制扫描：**`seen == total`**
- [ ] 连上热点可用：`netsh wlan connect name=MagicLink2`（WPA2-PSK profile，见下）
      → `State: connected`、`Signal: 82%`，`http://192.168.4.1/` 返回 200
- [ ] 断开客户端后再测 90 秒：仍然全中（已实测 22/22）
- [ ] 串口无 `AP stopped`

> 提醒：`MagicLink` 的 Windows profile 常被识别成 WPA3-Personal，而我们的 AP 是 WPA2-PSK。
> 用下面这个只含 WPA2 的 profile 连接，避免 profile 不匹配导致的“连不上”误判：
>
> ```xml
> <WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
>   <name>MagicLink2</name>
>   <SSIDConfig><SSID><name>MagicLink</name></SSID></SSIDConfig>
>   <connectionType>ESS</connectionType>
>   <connectionMode>manual</connectionMode>
>   <MSM><security><authEncryption><authentication>WPA2PSK</authentication>
>   <encryption>AES</encryption><useOneX>false</useOneX></authEncryption>
>   <sharedKey><keyType>passPhrase</keyType><protected>false</protected>
>   <keyMaterial>magiclink</keyMaterial></sharedKey></security></MSM>
> </WLANProfile>
> ```
> `netsh wlan add profile filename=MagicLink2.xml user=current`

## 常见误判（我踩过的坑）

- ❌ 用 `netsh wlan show networks` 做长测：它读缓存，永远显示热点在。**必须用 `WlanScan`**。
- ❌ 改 `WIFI_MODE_APSTA`：只是假性恢复，STA 未连接时不断扫描抢射频，热点仍断续。
- ❌ 无条件调用 `esp_wifi_set_config(WIFI_IF_STA)`：纯 AP 下返回 `ESP_ERR_WIFI_MODE`。
- ❌ 以为 `pmf_cfg.capable = true` 必须：旧版语义，新版 deprecated。
- ❌ 用 `ap.ap.secondary`：`wifi_ap_config_t` 没这个成员，编译报错。
- ❌ 用 `esp_wifi_set_bandwidth()` 修“HT40 副信道问题”：**它会把 AP 停掉重启**，是本次的根因。
- ❌ 看到电脑只扫到 5GHz 校园网就以为固件坏了：先看 Band，电脑可能此刻只扫 5GHz。
- ❌ 把“客户端的 WPA3-Personal profile”当成 AP 坏：AP 是 WPA2-PSK，用 WPA2 profile 连。

## 变更文件

- `MagicLink-Handover/components/magiclink_network/magiclink_network.c`
  - `apply()`：补 `ssid_hidden`/`beacon_interval`/`dtim_period`；`pmf_cfg.required=false`；STA 配置改为条件执行。
  - `magiclink_network_init()`：模式按 `sta_enabled` 选择 APSTA / AP；**删除启动后的 `esp_wifi_set_bandwidth()`**。
  - `worker()`：新增 `AP heartbeat: channel/…` 运行态心跳日志，便于确认 AP 存活。
- `scan_wifi.py`（仓库根目录）：用 `wlanapi.WlanScan` 强制真实扫描，替代读缓存的 `netsh wlan show networks`。
