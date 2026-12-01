#pragma once

#include <Arduino.h>

enum CarControlAction {
    ACTION_NONE,
    ACTION_REQ_UNLOCK,
    ACTION_REQ_LOCK,
    ACTION_REQ_TRUNK,
    ACTION_REQ_FIND
};

class BleCarKey {
public:
    static bool init();
    static void reloadCredentials();
    static void startScan(uint32_t durationSec = 15);
    static void loop();
    static bool isScanning();
    static bool isConnected();
    static bool isAuthenticated();
    static bool isUnlocked();
    static int getRSSI();
    static String getTargetMac();
    static String getCarName();

    // 车辆动作指令触发与状态
    static void cancelPendingLock();
    static bool isLastActionFailed();
    static bool unlockDoor();
    static bool lockDoor();
    static bool openTrunk();
    static bool findCar();
};
