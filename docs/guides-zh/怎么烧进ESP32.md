# 怎么把 MagicLink 烧进 ESP32 盒子（人话版）

这一步是“给无线转发器装程序”。装好之后它才会开 Wi-Fi 热点、才有网页。**只需要做一次**。

## 需要的文件（就在本目录）

| 文件 | 烧到哪里 |
| --- | --- |
| `bootloader.bin` | 地址 `0x0` |
| `partition-table.bin` | 地址 `0x8000` |
| `magiclink.bin` | 地址 `0x10000` |
| `ota_data_initial.bin` | 地址 `0x810000` |
| `magiclink.elf` | **不烧**，调试用 |

## 方法一：用 ESP-IDF 一条命令（推荐，最省事）

1. 打开 ESP-IDF 6.1 的命令行窗口；
2. 用 USB 线把 ESP32 盒子插到电脑上；
3. 切到工程目录：
   ```
   cd <repo-path>\MagicLink-Handover
   ```
4. 先看串口号（设备管理器里“端口(COM 和 LPT)”出现的新 COM 号，比如 COM5）。
5. 执行：
   ```
   idf.py -p COM5 flash
   ```
   （把 COM5 换成你实际看到的号）
6. 看到 `Project build complete` 或烧录百分比走完、并且提示复位，就好了。

## 方法二：直接烧本目录的 bin（不编译，最快）

在 ESP-IDF 命令行里，先 `cd` 到本目录，然后：

```
esptool.py --chip esp32s3 -p COM5 -b 460800 write_flash ^
  --flash_mode dio --flash_freq 80m --flash_size 16MB ^
  0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 magiclink.bin 0x810000 ota_data_initial.bin
```

> 如果之前已经刷过正常工作的 MagicLink，`0x810000 ota_data_initial.bin` 这一项可以省掉，只烧前三个。

## 烧完检查

1. 拔掉再插上 USB（或按一下盒子上的 RST 键）；
2. 用手机/电脑搜 Wi-Fi，应出现 `MagicLink-xxxxxx` 热点，密码 `magiclink`；
3. 连上后浏览器打开 `http://192.168.4.1/`，能看到网页就说明 ESP32 这边 OK。

## 以后给盒子升级（不接电脑）

已经能用之后：打开网页 → 设备页 → 固件更新 → 只选 `magiclink.bin` → 上传并更新。

## 常见问题

- **找不到 COM 口**：换一根能传数据的 USB 线；装一下 CP210x/CH340 驱动（看板上 USB 转串口芯片丝印）。
- **烧录报错 Failed to connect**：按住盒子的 BOOT 键再点一下复位，然后立刻重试；或换波特率 `-b 115200`。
- **网页打不开**：确认连的是 `MagicLink-` 热点，不是家里 Wi-Fi；确认地址是 `192.168.4.1`。
- **烧录成功但热点名字不对**：正常，后缀跟着板子的 MAC 走，每个盒子不同；以串口日志里打印的名字为准。
