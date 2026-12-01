# ESP32-S3 YunKey (宝骏云海 / 五菱 BLE 无感蓝牙钥匙)

基于 **ESP32-S3 (N16R8)** + **ST7789 2.4寸 SPI 彩屏** 打造的离线车载 BLE 蓝牙数字钥匙与智能穿戴无感控车终端。

> **免责声明**：本项目仅供个人学习、研究嵌入式 BLE 通信协议及物联网开发使用，请勿用于任何非法用途。使用本项目对车辆进行控制产生的任何风险由使用者自行承担。

## 核心特性

- **原厂 BLE 双向鉴权与车控**：实现本地蓝牙建连、AES-128-ECB 挑战-应答双向鉴权，以及解锁、闭锁、开后备箱、寻车鸣笛指令下发。
- **无感靠近解锁 / 离车自动闭锁**：
  - 持续后台 BLE 扫描 + 5 阶截尾中值与自适应 EMA RSSI 滤波，抗信号抖动。
  - 支持手机 BLE HID 广播及智能穿戴设备（如智能手表/手环）白名单与厂商特征识别。
  - 可配置解锁/闭锁 RSSI 阈值与离车防抖延迟。
- **车载离线一键调试与 Web 管理台**：
  - 默认关闭 Wi-Fi 射频，将 100% 2.4GHz 信道让给 BLE，保证低延迟响应。
  - **BOOT 按键 (GPIO 0)**：单击直接触发开锁，长按 1 秒开启/关闭车载 SoftAP 热点（`Baojun-Key-Setup`，无密码，`http://192.168.4.1`），3 分钟无连接自动休眠。
  - 支持网页端实时查看黑匣子日志、管理白名单设备、配置 Wi-Fi 及 OTA 无线固件升级。
- **云端密钥同步**：连入互联网 Wi-Fi 后，可通过 Web 管理台输入个人账号密码，从云端拉取名下车辆的蓝牙密钥并持久化保存到 ESP32 NVS Flash。
- **ST7789 彩屏看板**：实时显示连接状态、RSSI 信号强度、阈值、热点信息与滚动运行日志。

## 硬件准备

- **主控**：ESP32-S3-DevKitC-1 (N16R8，16MB Flash / 8MB OPI PSRAM)
- **屏幕**：2.4 寸 ST7789 SPI TFT LCD (320x240)

### 屏幕引脚定义 (`include/config.h`)

| 屏幕引脚 | ESP32-S3 GPIO |
| :--- | :--- |
| `SCL` (SCLK) | `GPIO 12` |
| `SDA` (MOSI) | `GPIO 11` |
| `RES` (RST) | `GPIO 10` |
| `DC` (RS) | `GPIO 9` |
| `CS` | `GPIO 8` |
| `BLK` (背光) | `GPIO 7` |

> 注意：ESP32-S3 N16R8 的 GPIO 33~37 被 Octal PSRAM 占用，请勿使用。

## 快速开始

### 1. 编译与烧录

本项目使用 [PlatformIO](https://platformio.org/) 管理构建与依赖：

```bash
# 编译固件
pio run

# 烧录固件
pio run -t upload

# 查看串口日志
pio device monitor
```

### 2. 配网与密钥同步

1. 上电后，长按主板 **BOOT (GPIO 0)** 按键 1 秒，激活车载热点 `Baojun-Key-Setup`。
2. 手机连接该热点，浏览器访问 `http://192.168.4.1`。
3. 在 Web 管理台中配置可用的 Wi-Fi 热点并重启联网，随后在「云端登录与密钥同步」卡片中登录账号同步名下车辆密钥到 NVS。
4. 也可通过 Web 管理台扫描并绑定你的智能手表/手环作为无感钥匙信标。

## 项目结构

```text
├── include/
│   ├── config.h            # 硬件引脚与系统状态定义
│   ├── nvs_store.h         # NVS 持久化配置接口
│   ├── ble_car.h           # 车端 BLE 连接与协议控制
│   ├── ble_proximity.h     # 无感靠近/离车 RSSI 滤波与状态机
│   ├── ble_prov.h          # BLE 辅助配网
│   ├── display.h           # ST7789 屏幕驱动与 UI 看板
│   ├── web_server.h        # Web 管理台与 OTA 接口
│   ├── wuling_cloud.h      # 云端密钥同步接口
│   └── wuling_protocol.h   # BLE 鉴权与车控帧加解密协议
├── src/                    # 对应模块实现与 main.cpp 主循环
├── partitions.csv          # ESP32-S3 16MB 自定义分区表
├── platformio.ini          # PlatformIO 构建配置
└── ble_config.html         # BLE 配网辅助网页工具
```

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。
