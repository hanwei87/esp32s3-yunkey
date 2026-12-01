#include "ble_proximity.h"
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLESecurity.h>
#include <BLEHIDDevice.h>
#include <algorithm>
#include <math.h>
#include "ble_car.h"
#include "display.h"
#include "nvs_store.h"

extern "C" int ble_gap_conn_rssi(uint16_t conn_handle, int8_t *out_rssi);

static const char* PROX_SVC_UUID = "0000ffe0-0000-1000-8000-00805f9b34fb";
static const char* PROX_CHR_UUID = "0000ffe1-0000-1000-8000-00805f9b34fb";

// Consumer Control 描述符 (仅声明音量加减/媒体键，绝不影响手机内置软键盘弹出)
static const uint8_t hidReportDescriptor[] = {
    0x05, 0x0C,        // Usage Page (Consumer Devices)
    0x09, 0x01,        // Usage (Consumer Control)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x01,        //   Report ID (1)
    0x09, 0xE9,        //   Usage (Volume Up)
    0x09, 0xEA,        //   Usage (Volume Down)
    0x09, 0xCD,        //   Usage (Play/Pause)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x03,        //   Report Count (3)
    0x81, 0x02,        //   Input (Data, Variable, Absolute)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x05,        //   Report Count (5) - 填充对齐
    0x81, 0x03,        //   Input (Constant, Variable, Absolute)
    0xC0               // End Collection
};

class ProximitySecurityCallbacks : public BLESecurityCallbacks {
    bool onConfirmPIN(uint32_t pin) override { return true; }
    uint32_t onPassKeyRequest() override { return 0; }
    void onPassKeyNotify(uint32_t passkey) override {}
    bool onSecurityRequest() override { return true; }
    void onAuthenticationComplete(ble_gap_conn_desc* desc, int status) override {
        if (status == 0) {
            DisplayManager::log("蓝牙安全配对成功");
        } else {
            DisplayManager::log("配对状态码: " + String(status));
        }
    }
};

// =================== 智能抗多径与去抖 RSSI 滤波器 ===================
// 原理：5阶滑动窗口去极值均值滤波 + 自适应指数加权移动平均(EMA)
// 能够彻底消除 2.4GHz 空间多径反射造成的 ±13dBm 突发跳动，保持信号平滑且靠近时零延迟
class RssiFilter {
private:
    static const size_t WINDOW_SIZE = 5;
    int8_t m_window[WINDOW_SIZE];
    size_t m_count = 0;
    size_t m_head = 0;
    float m_ema = 0.0f;
    bool m_initialized = false;

public:
    void reset() {
        m_count = 0;
        m_head = 0;
        m_ema = 0.0f;
        m_initialized = false;
    }

    int8_t update(int8_t rawRssi, int8_t unlockThreshold = -75) {
        if (rawRssi >= 0 || rawRssi < -110) return m_initialized ? (int8_t)round(m_ema) : rawRssi;

        // 快速靠近直通旁路 (Fast Approach Bypass):
        // 当手机在远距离连入后，主人步行走到车门边，真实信号跳升进入靠近区 (rawRssi >= unlockThreshold 且高于当前滤波值)
        // 此时真实强信号绝对不能作为“噪声高尖峰”剔除，必须以大权重快速响应跟踪
        if (m_initialized && rawRssi >= unlockThreshold && rawRssi > m_ema) {
            float diff = (float)rawRssi - m_ema;
            float alpha = (diff > 8.0f) ? 0.75f : 0.50f;
            m_ema = alpha * (float)rawRssi + (1.0f - alpha) * m_ema;
            m_window[m_head] = rawRssi;
            m_head = (m_head + 1) % WINDOW_SIZE;
            return (int8_t)round(m_ema);
        }

        // 1. 压入滑动窗口 (环形队列)
        m_window[m_head] = rawRssi;
        m_head = (m_head + 1) % WINDOW_SIZE;
        if (m_count < WINDOW_SIZE) m_count++;

        // 2. 窗口内去极值均值滤波 (剔除多径反射突发高尖峰与多径深跌落)
        float windowAvg = rawRssi;
        if (m_count >= 3) {
            int8_t sorted[WINDOW_SIZE];
            for (size_t i = 0; i < m_count; i++) sorted[i] = m_window[i];
            std::sort(sorted, sorted + m_count);

            if (m_count >= 5) {
                // 剔除最高值 sorted[4] 和最低值 sorted[0]，对中间 3 个采样取均值
                windowAvg = (sorted[1] + sorted[2] + sorted[3]) / 3.0f;
            } else if (m_count >= 3) {
                // 3~4 个采样时取中位数
                windowAvg = sorted[1];
            }
        }

        // 3. 自适应 EMA 滤波 (快速靠近大步进时高权响应，微小抖动时平滑输出)
        if (!m_initialized) {
            m_ema = windowAvg;
            m_initialized = true;
        } else {
            float diff = fabs(windowAvg - m_ema);
            float alpha = (diff > 7.0f) ? 0.60f : 0.25f;
            m_ema = alpha * windowAvg + (1.0f - alpha) * m_ema;
        }

        return (int8_t)round(m_ema);
    }
};

static RssiFilter s_rssiFilter;
static uint8_t s_nearHitScore = 0;

static ProximityConfig s_config;
static std::vector<TrustedDevice> s_trustedList;
static String s_activeDeviceName = "";

static BLEServer* s_pServer = nullptr;
static BLEScan* s_pScan = nullptr;
static BLECharacteristic* s_pProxChar = nullptr;
static BLECharacteristic* s_pHidInputReport = nullptr;
static bool s_scanPaused = false;

static bool s_phoneConnected = false;
static uint16_t s_phoneConnId = 0;
static int8_t s_liveRssi = 0;
static ProximityState s_state = PROX_STATE_AWAY;
static unsigned long s_leavingStartTime = 0;
static unsigned long s_lastRssiUpdateTime = 0;
static unsigned long s_lastInCabinStrongTime = 0;
static unsigned long s_watchLastSeen = 0;
static unsigned long s_lastRssiRead = 0;
static bool s_watchNear = false;
static volatile bool s_pendingUnlock = false;
static unsigned long s_bootFallbackDeadline = 0;

struct DiscoveredRecord {
    String name;
    String mac;
    int8_t rssi;
    unsigned long lastSeen;
};
static std::vector<DiscoveredRecord> s_discoveredCache;
static SemaphoreHandle_t s_cacheMutex = nullptr;
static String s_cachedCarMac = "";

static void recordDiscoveredDevice(const String& name, const String& mac, int8_t rssi, const String& mfgData) {
    if (mac.length() == 0) return;
    if (s_cachedCarMac.length() > 0 && s_cachedCarMac.equalsIgnoreCase(mac)) return;

    // 智能品牌推断：即使手表隐私隐藏了广播名，通过蓝牙厂商 ID 也能精准识别
    String inferredName = name;
    if (inferredName.length() == 0 && mfgData.length() >= 2) {
        uint8_t b0 = (uint8_t)mfgData[0];
        uint8_t b1 = (uint8_t)mfgData[1];
        if (b0 == 0x7D && b1 == 0x02) {
            inferredName = "【华为智能穿戴/Watch】";
        } else if (b0 == 0x46 && b1 == 0x07) {
            inferredName = "【荣耀智能穿戴/Watch】";
        } else if (b0 == 0x8F && b1 == 0x03) {
            inferredName = "【小米智能手环/Watch】";
        } else if (b0 == 0x4C && b1 == 0x00) {
            inferredName = "【Apple 设备】";
        }
    }

    if (s_cacheMutex != nullptr && xSemaphoreTake(s_cacheMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        bool found = false;
        for (auto& item : s_discoveredCache) {
            if (item.mac.equalsIgnoreCase(mac)) {
                if (inferredName.length() > 0 && item.name.length() == 0) {
                    item.name = inferredName;
                } else if (name.length() > 0) {
                    item.name = name;
                }
                item.rssi = rssi;
                item.lastSeen = millis();
                found = true;
                break;
            }
        }
        if (!found) {
            if (s_discoveredCache.size() >= 35) {
                s_discoveredCache.erase(s_discoveredCache.begin());
            }
            s_discoveredCache.push_back({inferredName, mac, rssi, millis()});
        }
        xSemaphoreGive(s_cacheMutex);
    }
}

class ProximityServerCallbacks : public BLEServerCallbacks {
    void onConnect(BLEServer* pServer) override {
        s_phoneConnected = true;
        s_phoneConnId = pServer->getConnId();
        s_activeDeviceName = "主力手机";
        s_rssiFilter.reset();
        s_nearHitScore = 0;
        s_lastRssiUpdateTime = millis();

        // 关键优化：主动向手机请求 15ms~30ms 极速连接间隔，提升底层链路 ACK 与 RSSI 采样刷新速度
        pServer->requestConnParams(pServer->getConnId(), 12, 24, 0, 200);

        // 立即向手机发送空 HID 输入报告，唤醒手机 BLE 链路并强制底层回复 ACK 测量 RSSI
        if (s_pHidInputReport != nullptr) {
            uint8_t zeroKey[1] = {0};
            s_pHidInputReport->setValue(zeroKey, 1);
            s_pHidInputReport->notify();
        }

        int8_t rawRssi = 0;
        if (ble_gap_conn_rssi(s_phoneConnId, &rawRssi) == 0 && rawRssi != 0) {
            s_liveRssi = s_rssiFilter.update(rawRssi, s_config.unlockRssi);
            if (s_liveRssi >= -68) {
                s_lastInCabinStrongTime = millis();
            }
        } else {
            s_liveRssi = 0;
        }

        DisplayManager::log("手机蓝牙已连接(RSSI=" + String(s_liveRssi) + "dBm)，开始测距");

        if (s_config.enabled) {
            BleCarKey::cancelPendingLock(); // 手机连入立即撤销任何残留的闭锁请求
            if (s_state == PROX_STATE_AWAY) {
                if (s_liveRssi != 0 && s_liveRssi >= s_config.unlockRssi) {
                    s_nearHitScore = 3;
                    s_pendingUnlock = true;
                } else {
                    s_nearHitScore = 1;
                }
            } else if (s_state == PROX_STATE_LEAVING) {
                s_state = PROX_STATE_NEAR;
                DisplayManager::log("手机已回连，取消闭锁倒计时");
            }
        }
    }

    void onDisconnect(BLEServer* pServer) override {
        s_phoneConnected = false;
        s_liveRssi = 0;
        s_activeDeviceName = "";
        s_nearHitScore = 0;
        s_rssiFilter.reset();

        DisplayManager::log("手机蓝牙已断开");

        if (s_config.enabled) {
            // 只要处于解锁态或 NEAR 态，断开即启动防抖闭锁倒计时
            if (s_state == PROX_STATE_NEAR || BleCarKey::isUnlocked()) {
                s_state = PROX_STATE_LEAVING;
                s_leavingStartTime = millis();
                DisplayManager::log("手机断开，开始 " + String(s_config.lockDelaySec) + "s 闭锁倒计时...");
            }
        }

        BLEDevice::startAdvertising();
    }
};

class ProximityScanCallbacks : public BLEAdvertisedDeviceCallbacks {
    void onResult(BLEAdvertisedDevice advertisedDevice) override {
        String advMac = advertisedDevice.getAddress().toString().c_str();
        String advName = advertisedDevice.haveName() ? advertisedDevice.getName().c_str() : "";
        String mfgData = advertisedDevice.haveManufacturerData() ? advertisedDevice.getManufacturerData() : "";
        int8_t advRssi = advertisedDevice.getRSSI();

        // 持续记录周边设备
        recordDiscoveredDevice(advName, advMac, advRssi, mfgData);

        if (!s_config.enabled) return;

        String checkName = advName;
        checkName.toUpperCase();

        bool matched = false;
        String matchedKeyName = "";

        // 1. 优先在信任钥匙白名单中比对 (MAC 或 关键词)
        for (const auto& dev : s_trustedList) {
            if (dev.mac.length() > 0 && dev.mac.equalsIgnoreCase(advMac)) {
                matched = true;
                matchedKeyName = dev.name;
                break;
            }
            if (dev.keyword.length() > 0 && advName.length() > 0) {
                String k = dev.keyword;
                k.toUpperCase();
                if (checkName.indexOf(k) >= 0) {
                    matched = true;
                    matchedKeyName = dev.name;
                    break;
                }
            }
            // 厂商 ID 增强比对：当白名单填了 HUAWEI/FIT 且广播符合华为穿戴
            if (!matched && dev.keyword.length() > 0 && mfgData.length() >= 2) {
                String k = dev.keyword;
                k.toUpperCase();
                if ((k.indexOf("FIT") >= 0 || k.indexOf("HUAWEI") >= 0 || k.indexOf("华为") >= 0) &&
                    (uint8_t)mfgData[0] == 0x7D && (uint8_t)mfgData[1] == 0x02) {
                    matched = true;
                    matchedKeyName = dev.name;
                    break;
                }
            }
        }

        // 2. 默认通用关键词 fallback (增强对未广播名称的华为穿戴识别)
        if (!matched && s_config.watchName.length() > 0) {
            String filter = s_config.watchName;
            filter.toUpperCase();
            if (advName.length() > 0 && checkName.indexOf(filter) >= 0) {
                matched = true;
                matchedKeyName = advName;
            } else if (mfgData.length() >= 2 &&
                       (filter.indexOf("FIT") >= 0 || filter.indexOf("HUAWEI") >= 0 || filter.indexOf("华为") >= 0) &&
                       (uint8_t)mfgData[0] == 0x7D && (uint8_t)mfgData[1] == 0x02) {
                matched = true;
                matchedKeyName = "华为智能穿戴/Watch";
            }
        }

        // 仅在主力手机未连接时，允许手表作为随身感应钥匙驱动控车
        if (matched && !s_phoneConnected) {
            // 采用 5 阶滑动窗口去极值 + 自适应 EMA 平滑算法
            s_liveRssi = s_rssiFilter.update(advRssi);
            s_activeDeviceName = matchedKeyName;
            s_watchLastSeen = millis();

            if (s_state == PROX_STATE_AWAY) {
                // 尚未开锁：平滑信号必须达到靠近开锁门限，且防抖确认以防误触发
                if (s_liveRssi >= s_config.unlockRssi) {
                    s_nearHitScore += 2;
                    if (s_nearHitScore >= 3) {
                        s_watchNear = true;
                        s_pendingUnlock = true;
                        s_nearHitScore = 0;
                    }
                } else {
                    if (s_nearHitScore > 0) s_nearHitScore--;
                }
            } else if (s_state == PROX_STATE_NEAR) {
                if (s_liveRssi >= s_config.lockRssi) {
                    s_watchNear = true;
                }
            } else if (s_state == PROX_STATE_LEAVING) {
                if (s_liveRssi >= (s_config.lockRssi + 4)) {
                    s_state = PROX_STATE_NEAR;
                    s_watchNear = true;
                    s_nearHitScore = 0;
                    DisplayManager::log("手表重新靠近，取消闭锁倒计时");
                }
            }
        }
    }
};

bool BleProximity::init() {
    static bool s_proximityInited = false;
    if (s_proximityInited) return true;
    s_proximityInited = true;

    if (s_cacheMutex == nullptr) {
        s_cacheMutex = xSemaphoreCreateMutex();
    }

    NvsStore::loadProximityConfig(s_config);
    if (s_config.lockDelaySec > 2) {
        s_config.lockDelaySec = 2; // 升级为 2 秒极速防盗闭锁
        NvsStore::saveProximityConfig(s_config);
    }
    s_trustedList = NvsStore::loadTrustedDevices();

    CarCredentials creds;
    if (NvsStore::loadCarCredentials(creds)) {
        s_cachedCarMac = creds.carMac;
    }

    // 1. 初始化从机服务 (供手机发现与绑定)
    s_pServer = BLEDevice::createServer();
    s_pServer->setCallbacks(new ProximityServerCallbacks());

    // 注入 HID 多媒体配件服务 (使手机系统赋予后台静默自动回连特权，无需每次人工点击)
    BLEHIDDevice* pHid = new BLEHIDDevice(s_pServer);
    pHid->manufacturer()->setValue("Baojun");
    pHid->pnp(0x02, 0x05ac, 0x820a, 0x0110);
    pHid->hidInfo(0x00, 0x01);
    pHid->reportMap((uint8_t*)hidReportDescriptor, sizeof(hidReportDescriptor));
    pHid->setBatteryLevel(100);
    s_pHidInputReport = pHid->inputReport(1); // 关键：提前注册 Report ID 1 输入特征值，使手机系统自动订阅

    // 必须在 startServices 之前创建所有服务
    auto* pService = s_pServer->createService(BLEUUID(PROX_SVC_UUID));
    s_pProxChar = pService->createCharacteristic(
        BLEUUID(PROX_CHR_UUID),
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
    );
    pService->start();

    // 启动 HID 服务（其内部会调用 s_pServer->start() 正式激活 GATT 表）
    pHid->startServices();

    // 2. 配置安全绑定（Bonding）
    BLESecurity* pSecurity = new BLESecurity();
    pSecurity->setAuthenticationMode(true, false, true); // bonding=true, mitm=false, sc=true
    pSecurity->setCapability(ESP_IO_CAP_NONE);
    pSecurity->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
    BLESecurity::setForceAuthentication(false); // 关键：断开重连时允许直接恢复会话，彻底消除“重连必须取消配对”问题
    BLEDevice::setSecurityCallbacks(new ProximitySecurityCallbacks());

    // 3. 开启极速低延迟广播 (主广播包 <= 28 字节，设为 GENERIC_HID 0x03C0 媒体外观，消除键盘防注入阻断)
    BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
    pAdvertising->setName("Baojun-Key-Link");
    pAdvertising->setAppearance(GENERIC_HID); // 0x03C0: 通用人机交互配件，消除键盘防注入阻断
    pAdvertising->addServiceUUID(pHid->hidService()->getUUID()); // 仅广播标准 16 位 0x1812 HID 服务 (绝不把 18 字节 PROX 塞入主包，杜绝挤压名称)
    pAdvertising->setScanResponse(true);
    pAdvertising->setMinInterval(0x20);  // 20ms 极速广播间隔 (Apple/Android 规范上限推荐)
    pAdvertising->setMaxInterval(0x28);  // 25ms 紧密广播间隔，最大化命中安卓息屏微小扫描窗口
    pAdvertising->setMinPreferred(0x06); // 7.5ms 连接间隔
    pAdvertising->setMaxPreferred(0x10); // 20ms 连接间隔
    BLEDevice::startAdvertising();

    // 4. 初始化手表与信标扫描器 (常驻后台主动扫描，不过滤重复包以实时捕获 RSSI)
    s_pScan = BLEDevice::getScan();
    s_pScan->setAdvertisedDeviceCallbacks(new ProximityScanCallbacks(), true);
    s_pScan->setActiveScan(true);
    s_pScan->setDuplicateFilter(false);
    s_pScan->setInterval(160); // 100ms
    s_pScan->setWindow(80);    // 50ms
    s_pScan->start(0, nullptr, false); // 0 = 无限常驻扫描，绝不重启或冲突

    // 5. 开机车辆未锁状态兜底
    if (BleCarKey::isUnlocked()) {
        s_bootFallbackDeadline = millis() + 8000;
        DisplayManager::log("开机车辆记录为未锁，启动 8s 冷静期兜底");
    }

    DisplayManager::log("钥匙管理系统已就绪");
    return true;
}

void BleProximity::reloadConfig() {
    NvsStore::loadProximityConfig(s_config);
    s_trustedList = NvsStore::loadTrustedDevices();
    CarCredentials creds;
    if (NvsStore::loadCarCredentials(creds)) {
        s_cachedCarMac = creds.carMac;
    }
    DisplayManager::log("钥匙白名单已更新");
}

ProximityConfig BleProximity::getConfig() {
    return s_config;
}

bool BleProximity::setConfig(const ProximityConfig& cfg) {
    s_config = cfg;
    return NvsStore::saveProximityConfig(cfg);
}

bool BleProximity::isPhoneConnected() {
    return s_phoneConnected;
}

int8_t BleProximity::getLiveRssi() {
    return s_liveRssi;
}

ProximityState BleProximity::getState() {
    return s_state;
}

String BleProximity::getStateStr() {
    switch (s_state) {
        case PROX_STATE_AWAY:     return "AWAY";
        case PROX_STATE_APPROACH: return "APPROACH";
        case PROX_STATE_NEAR:     return "NEAR (UNLOCKED)";
        case PROX_STATE_LEAVING:  return "LEAVING (COUNTDOWN)";
        default:                  return "IDLE";
    }
}

uint32_t BleProximity::getLockCountdown() {
    if (s_state != PROX_STATE_LEAVING) return 0;
    unsigned long elapsed = (millis() - s_leavingStartTime) / 1000;
    if (elapsed >= s_config.lockDelaySec) return 0;
    return s_config.lockDelaySec - elapsed;
}

std::vector<TrustedDevice> BleProximity::getTrustedDevices() {
    return s_trustedList;
}

bool BleProximity::addTrustedDevice(const TrustedDevice& dev) {
    bool ok = NvsStore::addTrustedDevice(dev);
    if (ok) reloadConfig();
    return ok;
}

bool BleProximity::removeTrustedDevice(size_t index) {
    bool ok = NvsStore::removeTrustedDevice(index);
    if (ok) reloadConfig();
    return ok;
}

String BleProximity::getActiveDeviceName() {
    if (s_phoneConnected) return "主力手机";
    if (s_watchNear && s_activeDeviceName.length() > 0) return s_activeDeviceName;
    return "";
}

void BleProximity::pauseScan() {
    s_scanPaused = true;
    if (s_pScan != nullptr && s_pScan->isScanning()) {
        s_pScan->stop();
    }
}

void BleProximity::resumeScan() {
    s_scanPaused = false;
}

void BleProximity::onManualLock() {
    s_state = PROX_STATE_AWAY;
    s_nearHitScore = 0;
    s_pendingUnlock = false;
    s_bootFallbackDeadline = 0;
}

void BleProximity::onManualUnlock() {
    s_state = PROX_STATE_NEAR;
    s_nearHitScore = 0;
    s_bootFallbackDeadline = 0;
}

std::vector<BleProximity::DiscoveredBleDevice> BleProximity::scanNearby(uint32_t durationSec) {
    DisplayManager::log("雷达收集周边设备...");
    unsigned long scanStart = millis();

    // 在持续 durationSec 秒的窗口中采集所有周边广播包
    while (millis() - scanStart < durationSec * 1000) {
        delay(60);
    }

    std::vector<DiscoveredBleDevice> list;
    if (s_cacheMutex != nullptr && xSemaphoreTake(s_cacheMutex, pdMS_TO_TICKS(150)) == pdTRUE) {
        unsigned long now = millis();
        for (const auto& item : s_discoveredCache) {
            // 保留最近 10 秒内活跃的广播设备
            if (now - item.lastSeen <= 10000) {
                DiscoveredBleDevice dev;
                dev.name = item.name;
                dev.mac = item.mac;
                dev.rssi = item.rssi;
                list.push_back(dev);
            }
        }
        xSemaphoreGive(s_cacheMutex);
    }

    // 按信号强弱降序排列 (最近、信号最强的手表排在最前面)
    std::sort(list.begin(), list.end(), [](const DiscoveredBleDevice& a, const DiscoveredBleDevice& b) {
        return a.rssi > b.rssi;
    });

    DisplayManager::log("雷达发现 " + String(list.size()) + " 台设备");
    return list;
}

void BleProximity::loop() {
    // 0. 开机未锁车辆兜底保护 (8s 内未见主人在车旁，自动执行安全闭锁)
    if (s_bootFallbackDeadline > 0) {
        if (s_state == PROX_STATE_NEAR) {
            s_bootFallbackDeadline = 0;
            DisplayManager::log("检测到主人在车旁，已解除开机闭锁兜底");
        } else if (millis() >= s_bootFallbackDeadline) {
            s_bootFallbackDeadline = 0;
            if (BleCarKey::isUnlocked()) {
                DisplayManager::log("【开机/重启兜底】车门敞开且身边无人，强制补发闭锁！");
                BleCarKey::lockDoor();
            }
        }
    }

    // 1. 安全处理待执行的靠近开锁 (在主循环线程执行，杜绝跨线程破坏 SPI 屏幕)
    if (s_pendingUnlock) {
        s_pendingUnlock = false;
        if (s_state != PROX_STATE_NEAR || !BleCarKey::isUnlocked()) {
            s_state = PROX_STATE_NEAR;
            BleCarKey::unlockDoor();
            DisplayManager::log("钥匙 [" + s_activeDeviceName + "] 靠近，已开锁！");
        }
    }

    if (!s_config.enabled) return;

    // 2. 确保后台常驻扫描未被意外中断 (未处于主动连接车辆暂停状态时)
    if (!s_scanPaused && s_pScan != nullptr && !s_pScan->isScanning()) {
        s_pScan->start(0, nullptr, false);
    }

    // 3. 手机连入场景下的连续 RSSI 测距与防抖状态机
    if (s_phoneConnected) {
        // A. 定时主动通过 HID 输入报告向手机发送心跳，强制手机底层回复 ACK，保证 BLE 控制器硬件 RSSI 实时刷新
        static unsigned long s_lastStimTime = 0;
        if (millis() - s_lastStimTime >= 200) {
            s_lastStimTime = millis();
            if (s_pHidInputReport != nullptr) {
                uint8_t zeroKey[1] = {0};
                s_pHidInputReport->setValue(zeroKey, 1);
                s_pHidInputReport->notify();
            }
        }

        // B. 定时读取底层链路 RSSI (高频刷新 120ms)
        if (millis() - s_lastRssiRead >= 120) {
            s_lastRssiRead = millis();
            int8_t rawRssi = 0;
            if (ble_gap_conn_rssi(s_phoneConnId, &rawRssi) == 0 && rawRssi != 0) {
                s_liveRssi = s_rssiFilter.update(rawRssi, s_config.unlockRssi);
                s_lastRssiUpdateTime = millis();
                if (s_liveRssi >= -68) {
                    s_lastInCabinStrongTime = millis();
                }
            }
        }

        // C. 状态机迁移判定
        // 判定 1: 远离离开判定 (已在车旁/车内，准备离开)
        if (s_state == PROX_STATE_NEAR) {
            bool signalWeak = (s_liveRssi != 0 && s_liveRssi <= s_config.lockRssi);
            bool packetLost = (millis() - s_lastRssiUpdateTime > 3500); // 远距离信号衰竭丢包
            bool outsideCabin = (millis() - s_lastInCabinStrongTime >= 8000); // 必须已离开车厢至少 8 秒！彻底杜绝行车中颠簸或裤兜遮挡误锁

            if ((signalWeak || packetLost) && outsideCabin) {
                s_state = PROX_STATE_LEAVING;
                s_leavingStartTime = millis();
                s_nearHitScore = 0;
                DisplayManager::log("离开车厢(" + String(s_liveRssi) + "dBm)，开始 " + String(s_config.lockDelaySec) + "s 闭锁倒计时...");
            }
        }
        // 判定 2: 离开倒计时中
        else if (s_state == PROX_STATE_LEAVING) {
            // 如果用户折返，信号重新显著增强 (>= -72dBm)，取消离开倒计时
            if (s_liveRssi != 0 && s_liveRssi >= (s_config.lockRssi + 8)) {
                s_state = PROX_STATE_NEAR;
                s_nearHitScore = 0;
                BleCarKey::cancelPendingLock();
                DisplayManager::log("钥匙折返靠近(" + String(s_liveRssi) + "dBm)，已取消闭锁倒计时");
            } else {
                unsigned long elapsedSec = (millis() - s_leavingStartTime) / 1000;
                if (elapsedSec >= s_config.lockDelaySec) {
                    s_state = PROX_STATE_AWAY;
                    s_nearHitScore = 0;
                    DisplayManager::log("钥匙离开超时，正在执行自动闭锁...");
                    BleCarKey::lockDoor();
                }
            }
        }
        // 判定 3: 离开上锁状态 -> 靠近感应解锁 (漏斗计分平滑防抖，消除车门边罚站)
        else if (s_state == PROX_STATE_AWAY) {
            if (s_liveRssi != 0 && s_liveRssi >= s_config.unlockRssi) {
                s_nearHitScore += 2;
                if (s_nearHitScore >= 3) {
                    s_pendingUnlock = true;
                    s_nearHitScore = 0;
                }
            } else {
                if (s_nearHitScore > 0) s_nearHitScore--; // 漏斗平滑衰减，容忍单次空间衰落跌落，消除车门边罚站
            }
        }

        return;
    }

    // 4. 离开防抖倒计时检查 (针对手机蓝牙彻底断开的情形)
    if (s_state == PROX_STATE_LEAVING) {
        unsigned long elapsedSec = (millis() - s_leavingStartTime) / 1000;
        if (elapsedSec >= s_config.lockDelaySec) {
            s_state = PROX_STATE_AWAY;
            s_activeDeviceName = "";
            s_liveRssi = 0;
            s_nearHitScore = 0;
            s_rssiFilter.reset();
            DisplayManager::log("手机断开超时，正在执行自动闭锁...");
            BleCarKey::lockDoor();
        }
        return;
    }

    // 5. 手表靠近维持与丢失检查 (未连手机时生效)
    if (!s_phoneConnected) {
        if (s_watchNear && s_state == PROX_STATE_NEAR) {
            if (millis() - s_watchLastSeen > s_config.lockDelaySec * 1000) {
                s_watchNear = false;
                s_activeDeviceName = "";
                s_liveRssi = 0;
                s_nearHitScore = 0;
                s_rssiFilter.reset();
                s_state = PROX_STATE_AWAY;
                DisplayManager::log("手表离开超时，正在执行自动闭锁...");
                BleCarKey::lockDoor();
            }
        } else if (s_watchLastSeen > 0 && millis() - s_watchLastSeen > 3500) {
            s_liveRssi = 0;
            s_nearHitScore = 0;
            s_rssiFilter.reset();
        }
    }
}
