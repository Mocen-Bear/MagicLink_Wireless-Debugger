# 工作守则：任何时候都要先保证热点正常（硬性）

> 这是给接手这个交接包的所有人（包括 AI 助手）的硬性工作流程。
> 违反 = 重大失败：**做完任何工作后热点消失，都算失败**。

## 规则

1. **动手前先确认热点状态**（基线）
   ```powershell
   netsh wlan show networks | Select-String -Pattern 'MagicLink|SSID|There are'
   # 板子串口 115200 读 3 秒：应含 "AP MagicLink started"，且无 "AP stopped"
   ```
2. **改代码 / 烧写 / 改配置之后，立刻再确认一次热点还在**
   - 至少连续扫描 5 次、间隔 2s；
   - 同时读板子串口确认 `AP started`、无 `AP stopped`、无重启循环。
3. **如果热点消失了，这就是失败**：停下来，回到上一版可控状态，先恢复热点，再继续其他工作。
4. **不要通过“换模式/换参数碰运气”来让热点回来**：要按 `ap-ssid-disappear-fix.md` 的根因修。

## 两条硬性代码约束（改 `magiclink_network.c` 时不可破坏）

- `wifi_config_t ap = {0}` 后必须显式设置：
  ```c
  ap.ap.ssid_hidden = 0;
  ap.ap.beacon_interval = 100;   // 0 = IDF 不持续发 beacon → 热点必消失
  ap.ap.dtim_period = 1;
  ap.ap.pmf_cfg.required = false;
  ```
- 模式按 STA 开关选择，纯 AP 不碰 STA 接口：
  ```c
  esp_wifi_set_mode(s_config.sta_enabled ? WIFI_MODE_APSTA : WIFI_MODE_AP);
  if (err == ESP_OK && config->sta_enabled) { /* 才配置 WIFI_IF_STA */ }
  ```

## 排错前提：别把「电脑只扫 5GHz」当成固件坏了

```powershell
netsh wlan show networks mode=bssid | Select-String 'Band'
```
若所列网络全是 `5 GHz`，而热点是 2.4GHz（ch 1/6/11），电脑扫不到是**电脑侧**现象。
验证办法：换台手机/电脑扫；或临时把网卡「首选频带」设为 2.4GHz 再扫（测完改回）。

## 判定标准（做完任何工作的验收项）

- [ ] 电脑/手机扫描里能稳定看到 `MagicLink`（连续 5 次扫描都在）
- [ ] 板子串口有 `AP config: ssid=MagicLink channel=... authmode=3`
- [ ] 串口无 `AP stopped`、无 `rst:0x` 循环
- [ ] 能连上热点并打开 http://192.168.4.1/（或 http://magiclink.lan/）
