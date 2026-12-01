#include "display.h"
#include "ble_proximity.h"
#include "ble_car.h"
#include <WiFi.h>
#include <SPIFFS.h>
#include "config.h"
#include <vector>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

class LGFX_ST7789 : public lgfx::LGFX_Device {
    lgfx::Panel_ST7789      _panel_instance;
    lgfx::Bus_SPI           _bus_instance;
    lgfx::Light_PWM         _light_instance;

public:
    LGFX_ST7789() {
        {
            auto cfg = _bus_instance.config();
            cfg.spi_host = SPI2_HOST;
            cfg.spi_mode = 0;
            cfg.freq_write = 27000000;
            cfg.freq_read  = 16000000;
            cfg.pin_sclk = TFT_SCLK;
            cfg.pin_mosi = TFT_MOSI;
            cfg.pin_miso = -1;
            cfg.pin_dc   = TFT_DC;
            _bus_instance.config(cfg);
            _panel_instance.setBus(&_bus_instance);
        }
        {
            auto cfg = _panel_instance.config();
            cfg.pin_cs           = TFT_CS;
            cfg.pin_rst          = TFT_RES;
            cfg.pin_busy         = -1;
            cfg.panel_width      = 240;
            cfg.panel_height     = 320;
            cfg.offset_x         = 0;
            cfg.offset_y         = 0;
            cfg.offset_rotation  = 0;
            cfg.dummy_read_pixel = 8;
            cfg.dummy_read_bits  = 1;
            cfg.readable         = false;
            cfg.invert           = false;
            cfg.rgb_order        = false;
            cfg.dlen_16bit       = false;
            cfg.bus_shared       = false;
            _panel_instance.config(cfg);
        }
        {
            auto cfg = _light_instance.config();
            cfg.pin_bl = TFT_BLK;
            cfg.invert = false;
            cfg.freq   = 44100;
            cfg.pwm_channel = 7;
            _light_instance.config(cfg);
            _panel_instance.setLight(&_light_instance);
        }
        setPanel(&_panel_instance);
    }
};

static LGFX_ST7789 lcd;
static bool s_inited = false;
static SemaphoreHandle_t s_lcdMutex = nullptr;
static SemaphoreHandle_t s_logMutex = nullptr;
static std::vector<String> s_logHistory;
static std::vector<String> s_pendingLogs;
static std::vector<String> s_blackboxHistory;
static unsigned long s_wakeUntil = 10000; // 开机默认亮屏 10 秒展示系统启动状态
static bool s_screenAwake = true;

static const char* stateToStr(SystemState state) {
    switch(state) {
        case STATE_BOOT:             return "系统启动中";
        case STATE_PROVISIONING:     return "等待蓝牙配网";
        case STATE_WIFI_CONNECTING:  return "正在连网";
        case STATE_WIFI_CONNECTED:   return "网络就绪";
        case STATE_BLE_SCANNING:     return "探测车辆中";
        case STATE_BLE_CONNECTED:    return "已连接车辆";
        case STATE_BLE_AUTH_OK:      return "双向鉴权成功";
        case STATE_OTA_UPDATING:     return "OTA升级中";
        default:                     return "系统待命";
    }
}

static void renderLogHistory() {
    lcd.fillRect(6, 143, TFT_WIDTH - 12, 92, TFT_BLACK);
    lcd.setFont(&fonts::efontCN_12);
    for (size_t i = 0; i < s_logHistory.size(); ++i) {
        int y_pos = 144 + i * 18;
        if (i == s_logHistory.size() - 1) {
            lcd.setTextColor(TFT_GREENYELLOW, TFT_BLACK); // 最新一条高亮鲜绿
            lcd.drawString("▶ " + s_logHistory[i], 8, y_pos);
        } else {
            lcd.setTextColor(TFT_LIGHTGRAY, TFT_BLACK);   // 历史日志淡灰
            lcd.drawString("• " + s_logHistory[i], 8, y_pos);
        }
    }
}

static void drawFrame() {
    lcd.fillScreen(TFT_BLACK);

    // 1. 顶部标题栏 (y: 0~26)
    lcd.fillRect(0, 0, TFT_WIDTH, 26, 0x18E3); // 深蓝灰底色
    lcd.setFont(&fonts::efontCN_14);
    lcd.setTextColor(TFT_WHITE, 0x18E3);
    lcd.drawString("宝骏云海 智能钥匙", 8, 6);

    // 2. 车控状态主卡片 (y: 30~124)
    lcd.drawRoundRect(4, 30, TFT_WIDTH - 8, 94, 4, 0x3A68);

    // 3. 底部操作日志框 (y: 126~238) - 扩充为 112px 大区域，容纳 5 行日志！
    lcd.drawRect(4, 126, TFT_WIDTH - 8, 112, 0x2965);
    lcd.setFont(&fonts::efontCN_12);
    lcd.setTextColor(0x9CDF, TFT_BLACK);
    lcd.drawString("[操作日志]", 10, 128);

    renderLogHistory();
}

bool DisplayManager::init() {
    if (s_lcdMutex == nullptr) {
        s_lcdMutex = xSemaphoreCreateMutex();
    }
    if (s_logMutex == nullptr) {
        s_logMutex = xSemaphoreCreateMutex();
    }
    SPIFFS.begin(true); // 挂载 Flash SPIFFS 用于持久化黑匣子日志
    pinMode(TFT_BLK, OUTPUT);
    digitalWrite(TFT_BLK, HIGH);

    if (!lcd.init()) {
        return false;
    }
    lcd.setRotation(TFT_ROTATION);
    lcd.setBrightness(220);
    drawFrame();
    s_inited = true;
    return true;
}

void DisplayManager::setBrightness(uint8_t brightness) {
    if (s_inited) lcd.setBrightness(brightness);
}

void DisplayManager::wakeScreen(uint32_t durationMs) {
    unsigned long newUntil = millis() + durationMs;
    if (newUntil > s_wakeUntil) {
        s_wakeUntil = newUntil;
    }
}

bool DisplayManager::isAwake() {
    return s_screenAwake;
}

void DisplayManager::update(const SystemRuntime& rt) {
    if (!s_inited || s_lcdMutex == nullptr) return;
    if (xSemaphoreTake(s_lcdMutex, pdMS_TO_TICKS(100)) != pdTRUE) return;

    bool shouldBeAwake = (millis() < s_wakeUntil);
    if (!shouldBeAwake && s_screenAwake) {
        // 进入休眠状态：关闭背光 PWM，熄灭背光引脚，屏幕控制器进入低功耗休眠
        s_screenAwake = false;
        lcd.setBrightness(0);
        digitalWrite(TFT_BLK, LOW);
        lcd.sleep();
        xSemaphoreGive(s_lcdMutex);
        return;
    }
    if (shouldBeAwake && !s_screenAwake) {
        // 从休眠唤醒：屏幕控制器退出休眠，恢复背光引脚与工作亮度，重绘底框
        s_screenAwake = true;
        lcd.wakeup();
        digitalWrite(TFT_BLK, HIGH);
        lcd.setBrightness(220);
        drawFrame();
    }
    if (!s_screenAwake) {
        // 处于休眠状态时跳过耗电的 SPI 渲染，节约 CPU 与功耗
        xSemaphoreGive(s_lcdMutex);
        return;
    }

    // 检查并安全消费来自各个任务线程的待显示日志（仅由 loopTask 统一执行 SPI 刷屏）
    bool hasNewLogs = false;
    if (s_logMutex != nullptr && xSemaphoreTake(s_logMutex, pdMS_TO_TICKS(30)) == pdTRUE) {
        if (!s_pendingLogs.empty()) {
            for (const auto& logMsg : s_pendingLogs) {
                if (s_logHistory.size() >= 5) {
                    s_logHistory.erase(s_logHistory.begin());
                }
                s_logHistory.push_back(logMsg);
            }
            s_pendingLogs.clear();
            hasNewLogs = true;
        }
        xSemaphoreGive(s_logMutex);
    }

    if (hasNewLogs) {
        renderLogHistory();
    }

    // 1. 顶部栏右上角：WiFi 在线状态与网页控制台 IP 地址一体化显示
    lcd.fillRect(140, 2, 176, 22, 0x18E3);
    lcd.setFont(&fonts::efontCN_12);
    if ((WiFi.getMode() & WIFI_MODE_AP) != 0 || rt.wifiIP.startsWith("192.168.4.")) {
        lcd.setTextColor(TFT_YELLOW, 0x18E3);
        lcd.drawString("[热点]", 145, 7);
        lcd.setTextColor(TFT_CYAN, 0x18E3);
        lcd.drawString("192.168.4.1", 195, 7);
    } else if (rt.wifiIP.length() > 0 && WiFi.status() == WL_CONNECTED) {
        lcd.setTextColor(TFT_GREENYELLOW, 0x18E3);
        lcd.drawString("[WiFi在线]", 148, 7);
        lcd.setTextColor(TFT_CYAN, 0x18E3);
        lcd.drawString(rt.wifiIP, 218, 7);
    } else {
        lcd.setTextColor(0x9CDF, 0x18E3);
        lcd.drawString("[WiFi未开启/长按BOOT]", 150, 7);
    }

    // 2. 车型信息与开锁/锁车门限 (y: 35) - 去掉车型后方的信号，门限分别显示开锁与锁车
    lcd.fillRect(8, 34, 304, 18, TFT_BLACK);
    lcd.setFont(&fonts::efontCN_14);
    lcd.setTextColor(TFT_CYAN, TFT_BLACK);
    String carLabel = (rt.carName.length() > 0) ? rt.carName : "宝骏云海";
    lcd.drawString("车型: " + carLabel, 10, 35);

    ProximityConfig pCfg = BleProximity::getConfig();
    lcd.setFont(&fonts::efontCN_12);
    lcd.setTextColor(0x9CDF, TFT_BLACK);
    lcd.drawString("开锁:", 158, 37);
    lcd.setTextColor(TFT_GREENYELLOW, TFT_BLACK);
    lcd.drawString(String(pCfg.unlockRssi) + "dBm", 190, 37);

    lcd.setTextColor(0x9CDF, TFT_BLACK);
    lcd.drawString("锁车:", 248, 37);
    lcd.setTextColor(TFT_YELLOW, TFT_BLACK);
    lcd.drawString(String(pCfg.lockRssi) + "dBm", 280, 37);

    // 3. 车锁状态 (y: 54~78) - 超大 24px 加粗汉字！
    lcd.fillRect(8, 54, 304, 26, TFT_BLACK);
    lcd.setFont(&fonts::efontCN_24);
    if (BleCarKey::isLastActionFailed()) {
        lcd.setTextColor(TFT_ORANGE, TFT_BLACK);
        lcd.drawString("【 闭 锁 超 时 失 败 】", 16, 54);
    } else if (rt.isUnlocked) {
        lcd.setTextColor(TFT_GREEN, TFT_BLACK);
        lcd.drawString("【 车 门 已 解 锁 】", 16, 54);
    } else {
        lcd.setTextColor(TFT_RED, TFT_BLACK);
        lcd.drawString("【 车 门 已 闭 锁 】", 16, 54);
    }

    // 4. 无感链路状态 (y: 83)
    lcd.fillRect(8, 82, 304, 18, TFT_BLACK);
    lcd.setFont(&fonts::efontCN_14);
    String activeKey = BleProximity::getActiveDeviceName();
    if (activeKey.length() > 0) {
        lcd.setTextColor(TFT_GREENYELLOW, TFT_BLACK);
        String rssiStr = (rt.carRSSI != 0) ? " (" + String(rt.carRSSI) + "dBm)" : "";
        lcd.drawString("钥匙已在身边: " + activeKey + rssiStr, 10, 83);
    } else {
        lcd.setTextColor(TFT_YELLOW, TFT_BLACK);
        lcd.drawString("感应待命: 广播中 (Baojun-Key-Link)", 10, 83);
    }

    // 5. 系统状态与防重放码 (y: 104) - 彻底取消车辆MAC，排版更清爽
    lcd.fillRect(8, 102, 304, 18, TFT_BLACK);
    lcd.setFont(&fonts::efontCN_12);
    lcd.setTextColor(TFT_LIGHTGRAY, TFT_BLACK);
    lcd.drawString("状态: " + String(stateToStr(rt.state)), 10, 104);

    lcd.setTextColor(TFT_ORANGE, TFT_BLACK);
    lcd.drawString("防重放码: #" + String(rt.rollingCounter), 195, 104);

    xSemaphoreGive(s_lcdMutex);
}

void DisplayManager::log(const String& msg) {
    String timeTag = "[" + String(millis() / 1000) + "." + String((millis() % 1000) / 100) + "s] ";
    String timedMsg = timeTag + msg;
    Serial.println("[LOG] " + timedMsg);

    // 内存安全异步队列：杜绝在蓝牙中断/高优先线程同步写Flash引发系统死锁
    if (s_logMutex == nullptr) {
        s_logMutex = xSemaphoreCreateMutex();
    }
    if (s_logMutex != nullptr && xSemaphoreTake(s_logMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (s_blackboxHistory.size() >= 120) {
            s_blackboxHistory.erase(s_blackboxHistory.begin());
        }
        s_blackboxHistory.push_back(timedMsg);
        s_pendingLogs.push_back(timedMsg);
        xSemaphoreGive(s_logMutex);
    }
}

// 仅在主循环 loopTask 中安全执行 SPIFFS Flash 批量刷盘
void DisplayManager::flushLogs() {
    std::vector<String> toWrite;
    if (s_logMutex != nullptr && xSemaphoreTake(s_logMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (!s_pendingLogs.empty()) {
            toWrite.swap(s_pendingLogs);
        }
        xSemaphoreGive(s_logMutex);
    }

    if (toWrite.empty()) return;

    File f = SPIFFS.open("/blackbox.log", FILE_APPEND);
    if (f) {
        if (f.size() > 131072) { // 大于 128KB 轮转
            f.close();
            SPIFFS.remove("/blackbox.old");
            SPIFFS.rename("/blackbox.log", "/blackbox.old");
            f = SPIFFS.open("/blackbox.log", FILE_WRITE);
        }
        if (f) {
            for (const auto& line : toWrite) {
                f.println(line);
            }
            f.close();
        }
    }
}

String DisplayManager::getBlackboxLogs() {
    // 优先从 SPIFFS Flash 读取全量黑匣子日志
    if (SPIFFS.exists("/blackbox.log")) {
        File f = SPIFFS.open("/blackbox.log", "r");
        if (f) {
            String out = "";
            out.reserve(f.size() + 64);
            while (f.available()) {
                out += (char)f.read();
            }
            f.close();
            return out;
        }
    }

    String out = "";
    if (s_logMutex != nullptr && xSemaphoreTake(s_logMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        for (const auto& line : s_blackboxHistory) {
            out += line + "\n";
        }
        xSemaphoreGive(s_logMutex);
    }
    return out;
}
