#pragma once

#include <Arduino.h>

// =================== 固件版本信息 ===================
#define FW_VERSION       "v0.1.0-alpha"
#define DEVICE_NAME      "Baojun-Key-S3"

// =================== ST7789 2.4寸 SPI 屏幕引脚定义 ===================
// 注意：ESP32-S3 N16R8 的 GPIO 33~37 被 8MB PSRAM 占用，切勿使用
#define TFT_SCLK         12  // SCL
#define TFT_MOSI         11  // SDA
#define TFT_RES          10  // RST / RESET
#define TFT_DC           9   // DC / RS
#define TFT_CS           8   // CS
#define TFT_BLK          7   // BLK (背光控制)

#define TFT_WIDTH        320
#define TFT_HEIGHT       240
#define TFT_ROTATION     1   // 1 = 横屏 320x240

// =================== 预设配网热点 ===================
#define PROV_AP_SSID     "Baojun-Key-Setup"
#define PROV_AP_PASSWORD ""  // 默认无密码，方便手机直连

// =================== 系统状态枚举 ===================
enum SystemState {
    STATE_BOOT = 0,
    STATE_PROVISIONING,    // 手机配网中（启动了 Web 配网热点）
    STATE_WIFI_CONNECTING, // 正在连接 Wi-Fi 热点
    STATE_WIFI_CONNECTED,  // Wi-Fi 已连接
    STATE_BLE_SCANNING,    // 正在扫描宝骏云海车身蓝牙
    STATE_BLE_CONNECTED,   // 蓝牙已连接到车辆
    STATE_BLE_AUTH_OK,     // 挑战-应答双向鉴权成功
    STATE_OTA_UPDATING     // 固件 OTA 升级中
};

// =================== 系统运行时状态结构体 ===================
struct SystemRuntime {
    SystemState state;
    String wifiSSID;
    String wifiIP;
    int wifiRSSI;
    
    String carMac;
    String carName;
    String vin;
    int carRSSI;
    bool isCarConnected;
    bool isUnlocked;
    uint32_t rollingCounter;
    String statusText;
    String lastLog;
};
