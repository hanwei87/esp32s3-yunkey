#include <Arduino.h>
#include <WiFi.h>
#include "config.h"
#include "display.h"
#include "nvs_store.h"
#include "ble_prov.h"
#include "ble_car.h"
#include "ble_proximity.h"
#include "web_server.h"

static SystemRuntime g_runtime;
static unsigned long g_lastDisplayUpdate = 0;
static unsigned long g_wifiSleepDeadline = 180000; // 3 分钟无连接自动休眠倒计时
static bool g_wifiSleeping = false;
static bool g_provCredentialsReceived = false;
static String g_targetSSID = "";
static String g_targetPWD = "";

static void wakeWifiAP() {
    DisplayManager::wakeScreen(10000);
    g_wifiSleeping = false;
    g_wifiSleepDeadline = millis() + 180000; // 激活 3 分钟窗口

    WiFi.mode(WIFI_AP);
    delay(40);
    bool ok = WiFi.softAP(PROV_AP_SSID, PROV_AP_PASSWORD);
    delay(40);
    g_runtime.wifiIP = WiFi.softAPIP().toString();
    g_runtime.wifiSSID = PROV_AP_SSID;
    WebConfigServer::startServer();
    if (ok) {
        DisplayManager::log("车载热点已激活: " + String(PROV_AP_SSID));
        DisplayManager::log("IP: " + g_runtime.wifiIP + " (3分钟无连接将自休眠)");
    } else {
        DisplayManager::log("Warn: 热点启动中...");
    }
}

static void sleepWifi() {
    if (!g_wifiSleeping && WiFi.getMode() != WIFI_OFF) {
        g_wifiSleeping = true;
        WebConfigServer::stop();
        WiFi.mode(WIFI_OFF);
        g_runtime.wifiIP = "";
        g_runtime.wifiSSID = "WiFi已休眠";
        DisplayManager::log("WiFi已关闭节能，释放蓝牙信道");
    }
}

// 手机通过 BLE 发送 WiFi 账号密码的回调
void onWifiCredentialsReceived(const String& ssid, const String& pwd) {
    g_targetSSID = ssid;
    g_targetPWD = pwd;
    g_provCredentialsReceived = true;
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("\n\n====================================");
    Serial.println("  Baojun Key S3 Firmware Starting   ");
    Serial.println("====================================");

    // 1. 初始化屏幕看板
    DisplayManager::init();
    DisplayManager::log("System Booting...");

    // 2. 初始化 NVS 存储
    NvsStore::init();
    g_runtime.state = STATE_BOOT;
    g_runtime.rollingCounter = NvsStore::getRollingCounter();

    // 3. 初始化车辆控制客户端与无感感应系统 (开机秒级就绪，绝不阻断)
    BleCarKey::init();
    BleCarKey::reloadCredentials();
    g_runtime.carMac = BleCarKey::getTargetMac();
    g_runtime.carName = BleCarKey::getCarName();
    BleProximity::init(); // 立即启动 BLE 广播与后台扫描
    g_runtime.state = STATE_BLE_SCANNING;

    // 配置主板 BOOT 物理按键 (GPIO 0: 单击秒级开锁，长按1秒开关车载 Wi-Fi 热点)
    pinMode(0, INPUT_PULLUP);

    // 4. 默认完全关闭 Wi-Fi 射频，让出 100% 物理信道资源给 BLE 蓝牙！
    WiFi.mode(WIFI_OFF);
    g_wifiSleeping = true;
    g_runtime.wifiSSID = "WiFi未开启";
    g_runtime.wifiIP = "";
    DisplayManager::log("WiFi未开启，蓝牙全速待命");
    DisplayManager::log("(长按BOOT键可随时激活车载热点)");
}

void loop() {
    // 0. 主板 BOOT 物理按键 (GPIO 0: 单击秒级开锁，长按1秒开关车载 Wi-Fi 热点)
    static unsigned long s_btnPressTime = 0;
    static bool s_btnWasPressed = false;
    static bool s_longPressHandled = false;

    bool btnDown = (digitalRead(0) == LOW);

    if (btnDown) {
        if (!s_btnWasPressed) {
            s_btnPressTime = millis();
            s_btnWasPressed = true;
            s_longPressHandled = false;
            DisplayManager::wakeScreen(10000); // 任何按键动作均亮屏 10 秒
        } else if (!s_longPressHandled && (millis() - s_btnPressTime >= 1000)) {
            // 长按达到 1.0 秒：切换 Wi-Fi 热点状态 (未开则开，已开则关)
            s_longPressHandled = true;
            if (g_wifiSleeping || WiFi.getMode() == WIFI_OFF) {
                DisplayManager::log("【按键长按】激活车载热点！");
                wakeWifiAP();
            } else {
                DisplayManager::log("【按键长按】关闭车载热点！");
                sleepWifi();
            }
        }
    } else {
        if (s_btnWasPressed) {
            unsigned long dur = millis() - s_btnPressTime;
            s_btnWasPressed = false;
            if (!s_longPressHandled && dur >= 30) {
                // 有效短按释放：立即触发开锁（无任何等待延迟，松手瞬间秒开）
                DisplayManager::log("【按键单击】强制开锁！");
                BleCarKey::unlockDoor();
                BleProximity::onManualUnlock();
            }
        }
    }

    // 1. 处理蓝牙配网数据流
    if (g_runtime.state == STATE_PROVISIONING) {
        BleProvisioner::loop();
    }

    // 2. 如果通过 BLE 收到了配网信息
    if (g_provCredentialsReceived) {
        g_provCredentialsReceived = false;

        bool saved = NvsStore::saveWifi(g_targetSSID, g_targetPWD);
        DisplayManager::log(saved ? "WiFi已存入NVS" : "Warn: NVS写入失败");
    }

    // 3. 处理车载 Wi-Fi 热点自休眠检查 (开启热点后若 3 分钟无连入则自动关闭，释放信道)
    if (!g_wifiSleeping && WiFi.getMode() != WIFI_OFF) {
        bool hasClient = false;
        if (WiFi.getMode() == WIFI_AP && WiFi.softAPgetStationNum() > 0) {
            hasClient = true;
        }
        if (millis() - WebConfigServer::getLastRequestTime() < 60000) {
            hasClient = true;
        }

        if (hasClient) {
            // 只要有手机连接或网页访问，持续刷新休眠倒计时
            g_wifiSleepDeadline = millis() + 180000;
        } else if (millis() >= g_wifiSleepDeadline) {
            sleepWifi();
        }
    }

    // 4. 处理网页控制台请求
    if (WebConfigServer::isRunning()) {
        WebConfigServer::handleClient();
    }

    // 5. 蓝牙控车任务调度与近场感应 (全时运行)
    BleCarKey::loop();
    BleProximity::loop();
    g_runtime.isCarConnected = BleCarKey::isConnected();
    g_runtime.isUnlocked = BleCarKey::isUnlocked();
    g_runtime.carRSSI = BleProximity::getLiveRssi();

    // 6. 串口调试快捷键
    if (Serial.available()) {
        char cmd = Serial.read();
        if (cmd == 'u' || cmd == 'U') {
            BleCarKey::unlockDoor();
            g_runtime.isUnlocked = true;
        } else if (cmd == 'l' || cmd == 'L') {
            BleCarKey::lockDoor();
            g_runtime.isUnlocked = false;
        } else if (cmd == 't' || cmd == 'T') {
            BleCarKey::openTrunk();
        } else if (cmd == 'f' || cmd == 'F') {
            BleCarKey::findCar();
        } else if (cmd == 'b' || cmd == 'B') {
            Serial.println("\n========== BLACKBOX LOGS START ==========");
            Serial.print(DisplayManager::getBlackboxLogs());
            Serial.println("========== BLACKBOX LOGS END ============\n");
        } else if (cmd == 'w' || cmd == 'W') {
            DisplayManager::log("Clearing WiFi config...");
            NvsStore::clearWifi();
            delay(500);
            ESP.restart();
        } else if (cmd == 'r' || cmd == 'R') {
            DisplayManager::log("Resetting all & Reboot...");
            NvsStore::clearWifi();
            NvsStore::clearCarCredentials();
            delay(800);
            ESP.restart();
        }
    }

    // 7. 周期刷新屏幕状态数据（每 300ms 一次）与安全落盘黑匣子日志
    if (millis() - g_lastDisplayUpdate > 300) {
        g_lastDisplayUpdate = millis();
        DisplayManager::flushLogs();
        g_runtime.rollingCounter = NvsStore::getRollingCounter();
        g_runtime.carMac = BleCarKey::getTargetMac();
        g_runtime.carName = BleCarKey::getCarName();
        g_runtime.isUnlocked = BleCarKey::isUnlocked();
        g_runtime.carRSSI = BleProximity::getLiveRssi();
        if (WiFi.getMode() == WIFI_AP) {
            g_runtime.wifiIP = WiFi.softAPIP().toString();
            g_runtime.wifiRSSI = 0;
            g_runtime.wifiSSID = PROV_AP_SSID;
        } else if (WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
            g_runtime.wifiIP = WiFi.localIP().toString();
            g_runtime.wifiRSSI = WiFi.RSSI();
        } else {
            g_runtime.wifiIP = "";
            g_runtime.wifiRSSI = 0;
            g_runtime.wifiSSID = "WiFi未开启";
        }
        DisplayManager::update(g_runtime);
    }
}
