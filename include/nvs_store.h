#pragma once

#include <Arduino.h>
#include <vector>

struct CarCredentials {
    String carMac;
    String bleKey;
    String masterKey;
    String masterRandom;
    String vin;
    String carName;
};

struct ProximityConfig {
    bool enabled;            // 是否开启靠近感应
    int8_t unlockRssi;       // 解锁信号门限 (默认 -65 dBm)
    int8_t lockRssi;         // 锁车信号门限 (默认 -85 dBm)
    uint16_t lockDelaySec;   // 离开断开后防抖延时 (默认 10 秒)
    String watchName;        // 手表关键词 (默认 "FIT")
};

struct TrustedDevice {
    String name;      // 设备显示名称或别名，例如 "华为 Watch Fit 4"
    String mac;       // 物理 MAC 地址 (例如 "AA:BB:CC:DD:EE:FF")
    String keyword;   // 广播名关键词 (例如 "FIT")
};

class NvsStore {
public:
    static bool init();
    
    // Wi-Fi 配置
    static bool saveWifi(const String& ssid, const String& password);
    static bool loadWifi(String& ssid, String& password);
    static bool hasWifiConfig();
    static void clearWifi();

    // 车辆与数字钥匙凭据
    static bool saveCarCredentials(const CarCredentials& creds);
    static bool loadCarCredentials(CarCredentials& creds);
    static bool hasCarCredentials();
    static void clearCarCredentials();

    // 无感感应控车配置
    static bool saveProximityConfig(const ProximityConfig& cfg);
    static bool loadProximityConfig(ProximityConfig& cfg);

    // 信任随身钥匙白名单 (多手表/手环管理)
    static std::vector<TrustedDevice> loadTrustedDevices();
    static bool saveTrustedDevices(const std::vector<TrustedDevice>& list);
    static bool addTrustedDevice(const TrustedDevice& dev);
    static bool removeTrustedDevice(size_t index);

    // 兼容原先的简单接口
    static bool saveCarConfig(const String& carMac, const String& bleKey, const String& masterKey);
    static bool loadCarConfig(String& carMac, String& bleKey, String& masterKey);

    // 滚动码防重放计数器
    static uint32_t getRollingCounter();
    static void incRollingCounter();
    static void setRollingCounter(uint32_t val);

    // 车辆开闭锁状态记忆持久化
    static bool saveCarUnlockedState(bool isUnlocked);
    static bool loadCarUnlockedState(bool &isUnlocked);
};
