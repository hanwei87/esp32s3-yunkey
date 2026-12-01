#pragma once

#include <Arduino.h>
#include "nvs_store.h"

enum ProximityState {
    PROX_STATE_AWAY,      // 离开车辆（已上锁状态）
    PROX_STATE_APPROACH,  // 探测到设备正在靠近
    PROX_STATE_NEAR,      // 设备在车旁或车内（已开锁状态）
    PROX_STATE_LEAVING    // 设备已断开，正在防抖倒计时准备锁车
};

class BleProximity {
public:
    static bool init();
    static void loop();
    static void reloadConfig();

    static ProximityConfig getConfig();
    static bool setConfig(const ProximityConfig& cfg);

    static bool isPhoneConnected();
    static int8_t getLiveRssi();
    static ProximityState getState();
    static String getStateStr();
    static uint32_t getLockCountdown();
    static String getActiveDeviceName();

    static void pauseScan();
    static void resumeScan();
    static void onManualLock();
    static void onManualUnlock();

    // 信任钥匙白名单管理
    static std::vector<TrustedDevice> getTrustedDevices();
    static bool addTrustedDevice(const TrustedDevice& dev);
    static bool removeTrustedDevice(size_t index);

    // 附近蓝牙设备雷达扫描 (用于一键发现并绑定手表/手环)
    struct DiscoveredBleDevice {
        String name;
        String mac;
        int8_t rssi;
    };
    static std::vector<DiscoveredBleDevice> scanNearby(uint32_t durationSec = 2);
};
