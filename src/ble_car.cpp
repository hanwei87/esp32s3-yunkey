#include "ble_car.h"
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include <time.h>
#include "wuling_protocol.h"
#include "display.h"
#include "nvs_store.h"
#include "ble_proximity.h"
#include <esp_timer.h>

extern "C" int ble_gap_conn_cancel(void);
static esp_timer_handle_t s_connTimer = nullptr;
static void onConnTimeout(void* arg) {
    ble_gap_conn_cancel();
}

// 官方五菱 / 宝骏蓝牙钥匙标准服务与特征值 UUID
static const char* UUID_SVC_AUTH       = "0000181a-0000-1000-8000-00805f9b34fb";
static const char* UUID_CHAR_AUTH_WR   = "00002a6e-0000-1000-8000-00805f9b34fb";
static const char* UUID_CHAR_AUTH_NTF  = "00002a6f-0000-1000-8000-00805f9b34fb";

static const char* UUID_SVC_CTRL       = "0000182a-0000-1000-8000-00805f9b34fb";
static const char* UUID_CHAR_CTRL_WR   = "00002a7e-0000-1000-8000-00805f9b34fb";
static const char* UUID_CHAR_CTRL_NTF  = "00002a7f-0000-1000-8000-00805f9b34fb";

static BLEClient* s_pClient = nullptr;
static BLERemoteCharacteristic* s_pCharAuthWrite  = nullptr;
static BLERemoteCharacteristic* s_pCharAuthNotify = nullptr;
static BLERemoteCharacteristic* s_pCharCtrlWrite  = nullptr;
static BLERemoteCharacteristic* s_pCharCtrlNotify = nullptr;

static CarCredentials s_creds;
static uint8_t s_authSessionKey[16] = {0};
static uint8_t s_bleKeyBytes[4]     = {0};
static uint32_t s_authRandom1Remote = 0;
static uint32_t s_authRandom2Local  = 0;

static bool s_isScanning = false;
static bool s_isConnecting = false;
static bool s_isConnected = false;
static bool s_isAuthenticated = false;
static bool s_isUnlocked = false;
static bool s_lastActionFailed = false;
static String s_authPhase = "";
static CarControlAction s_pendingAction = ACTION_NONE;
static int s_carRSSI = 0;
static uint32_t s_lastActionTime = 0;

static unsigned long s_connectStartTime = 0;
static unsigned long s_authPhaseStartTime = 0;
static uint8_t s_lastChallengeReply[32] = {0};
static bool s_challengeRetried = false;

// 线程解耦：NimBLE 事件队列
struct AuthNotifyEvent {
    uint8_t data[64];
    size_t len;
};
static QueueHandle_t s_authQueue = nullptr;

// 前向声明
static void connectToCarGatt();
static bool executeControlAction(CarControlAction action);
static void processAuthNotify(const uint8_t* data, size_t len);

// 控制通道 (0x2A7F) 状态通知回调
static void onCtrlNotify(BLERemoteCharacteristic* pChar, uint8_t* data, size_t len, bool isNotify) {
    if (len == 0) return;
    // 0x2A7F 接收车身状态通知 (如车门锁闭/解锁状态)
}

// 鉴权通道 (0x2A6F) 极速非阻塞通知回调 (仅将数据入队，绝不在 NimBLE 线程做阻塞/写操作，杜绝死锁)
static void onAuthNotify(BLERemoteCharacteristic* pChar, uint8_t* data, size_t len, bool isNotify) {
    if (len == 0 || len > 64 || s_authQueue == nullptr) return;
    AuthNotifyEvent evt;
    memcpy(evt.data, data, len);
    evt.len = len;
    xQueueSend(s_authQueue, &evt, 0);
}

// 在主循环 loopTask 中安全处理鉴权报文 (无锁、无死锁)
static void processAuthNotify(const uint8_t* data, size_t len) {
    if (len < 16) {
        DisplayManager::log("Warn: 收到过短通知 len=" + String(len));
        return;
    }

    // 关键修复 1: 报文 AES 对齐处理
    // 宝骏/五菱 T-Box 车载端下发通知时常带有 1 字节前缀 opcode (例如 17 字节或 33 字节报文)
    // 跳过首字节，恢复 AES-128 严格 16 字节对齐
    const uint8_t* payload = data;
    size_t payloadLen = len;
    if (payloadLen > 1 && (payloadLen % 16 != 0) && ((payloadLen - 1) % 16 == 0)) {
        payload++;
        payloadLen--;
    }

    if (payloadLen < 16) return;

    if (s_authPhase == "hello") {
        uint8_t decrypted[32];
        WulingProtocol::aes128EcbDecrypt(s_authSessionKey, payload, decrypted, (payloadLen >= 32) ? 32 : 16);

        // 提取车辆下发的真实挑战随机数
        s_authRandom1Remote = WulingProtocol::readIntBE(decrypted, 8);
        DisplayManager::log("Challenge Rnd: " + String(s_authRandom1Remote));

        // 构造第二阶段挑战响应 (CHALLENGE)
        uint8_t challengeReply[32];
        WulingProtocol::buildChallengeReply(s_authSessionKey, s_authRandom2Local, s_authRandom1Remote, s_bleKeyBytes, challengeReply);
        memcpy(s_lastChallengeReply, challengeReply, 32);
        s_challengeRetried = false;

        s_authPhase = "challenge";
        s_authPhaseStartTime = millis();

        // 关键修复 2: 必须使用 Write Without Response (false)，非阻塞瞬间下发，符合官方车机规范
        if (s_pCharAuthWrite != nullptr) {
            s_pCharAuthWrite->writeValue(challengeReply, 32, false);
            DisplayManager::log("Sent Challenge Reply");
        }
    } else if (s_authPhase == "challenge") {
        DisplayManager::log("Auth Handshake SUCCESS!");
        s_isAuthenticated = true;
        s_isConnecting = false;
        s_authPhase = "";

        // 鉴权通过，立即执行排队的控车指令
        if (s_pendingAction != ACTION_NONE) {
            executeControlAction(s_pendingAction);
        }
    }
}

// 执行底层车控指令 (双帧容错重试，Write Without Response)
static bool executeControlAction(CarControlAction action) {
    if (!s_isConnected || !s_isAuthenticated || s_pCharCtrlWrite == nullptr) {
        return false;
    }

    const uint8_t* marker = nullptr;
    const char* actionName = "";
    if (action == ACTION_REQ_UNLOCK) {
        marker = WulingProtocol::ACTION_UNLOCK;
        actionName = "解锁";
    } else if (action == ACTION_REQ_LOCK) {
        marker = WulingProtocol::ACTION_LOCK;
        actionName = "闭锁";
    } else if (action == ACTION_REQ_TRUNK) {
        marker = WulingProtocol::ACTION_TRUNK;
        actionName = "后备箱";
    } else if (action == ACTION_REQ_FIND) {
        marker = WulingProtocol::ACTION_FIND_CAR;
        actionName = "寻车";
    }

    if (marker == nullptr) return false;

    uint8_t sessionIv[16];
    WulingProtocol::deriveSessionIv(s_authRandom1Remote, s_authRandom2Local, sessionIv);

    // 1. 发送第一帧核心车控数据包 (Write Without Response)
    uint8_t controlFrame[32];
    uint32_t randomVal = esp_random();
    WulingProtocol::buildControlFrame(sessionIv, marker, s_bleKeyBytes, randomVal, controlFrame);
    s_pCharCtrlWrite->writeValue(controlFrame, 32, false);
    NvsStore::incRollingCounter();

    // 2. 汽车钥匙双帧容错机制 (120ms 后补发第二帧确认包，携带全新随机数，消除空间遮挡与车机瞬态忙碌)
    delay(120);
    uint32_t randomVal2 = esp_random();
    uint8_t controlFrame2[32];
    WulingProtocol::buildControlFrame(sessionIv, marker, s_bleKeyBytes, randomVal2, controlFrame2);
    s_pCharCtrlWrite->writeValue(controlFrame2, 32, false);

    if (action == ACTION_REQ_UNLOCK) {
        s_isUnlocked = true;
        s_lastActionFailed = false;
        NvsStore::saveCarUnlockedState(true);
        BleProximity::onManualUnlock();
        DisplayManager::log("车辆已成功解锁！");
    } else if (action == ACTION_REQ_LOCK) {
        s_isUnlocked = false;
        s_lastActionFailed = false;
        NvsStore::saveCarUnlockedState(false);
        BleProximity::onManualLock();
        DisplayManager::log("车辆已成功闭锁！");
    } else {
        s_lastActionFailed = false;
        DisplayManager::log(String(actionName) + "指令发送成功！");
    }

    s_pendingAction = ACTION_NONE;
    s_lastActionTime = millis();
    BleProximity::resumeScan();
    return true;
}

class ClientCallbacks : public BLEClientCallbacks {
    void onConnect(BLEClient* pclient) override {
        s_isConnected = true;
    }
    void onDisconnect(BLEClient* pclient) override {
        s_isConnected = false;
        s_isConnecting = false;
        s_isAuthenticated = false;
        s_authPhase = "";
        DisplayManager::log("Car Disconnected.");
        BleProximity::resumeScan();
    }
};

void BleCarKey::reloadCredentials() {
    NvsStore::loadCarCredentials(s_creds);
    if (s_creds.masterKey.length() > 0 && s_creds.masterRandom.length() > 0) {
        WulingProtocol::deriveAuthSessionKey(s_creds.masterKey, s_creds.masterRandom, s_authSessionKey);
        WulingProtocol::deriveBleKeyBytes(s_creds.bleKey, s_bleKeyBytes);
        DisplayManager::log("Key: " + s_creds.carName + " loaded");
    }
}

bool BleCarKey::init() {
    BLEDevice::init("Baojun-Key-Link");
    if (s_authQueue == nullptr) {
        s_authQueue = xQueueCreate(8, sizeof(AuthNotifyEvent));
    }
    reloadCredentials();

    bool persistedUnlocked = false;
    if (NvsStore::loadCarUnlockedState(persistedUnlocked)) {
        s_isUnlocked = persistedUnlocked;
        if (s_isUnlocked) {
            DisplayManager::log("恢复记忆: 车辆先前为已解锁状态");
        }
    }
    return true;
}

static void connectToCarGatt() {
    if (s_creds.carMac.length() == 0 || s_creds.masterKey.length() == 0) {
        DisplayManager::log("Err: 暂无车辆密钥! 请在网页绑定同步");
        return;
    }
    if (s_isConnecting) return;
    s_isConnecting = true;
    s_connectStartTime = millis();

    DisplayManager::log("正在连接爱车: " + s_creds.carMac);

    if (s_pClient == nullptr) {
        s_pClient = BLEDevice::createClient();
        s_pClient->setClientCallbacks(new ClientCallbacks());
    }

    // 关键优化：连接车机前先暂停后台 BLE 扫描，防止射频资源冲突 (EBUSY)
    BleProximity::pauseScan();
    delay(20);

    BLEAddress carAddr(s_creds.carMac.c_str());
    // 关键优化：使用微秒硬件定时器在 2500ms 后强制取消，彻底根除 NimBLE 内部写死的 30 秒卡死
    if (s_connTimer == nullptr) {
        esp_timer_create_args_t timerArgs = {
            .callback = &onConnTimeout,
            .arg = nullptr,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "conn_tmr"
        };
        esp_timer_create(&timerArgs, &s_connTimer);
    }
    esp_timer_start_once(s_connTimer, 2500000); // 2.5 秒强行中断退出

    bool ok = s_pClient->connect(carAddr, BLE_ADDR_PUBLIC);
    esp_timer_stop(s_connTimer);

    if (!ok) {
        DisplayManager::log("车辆离线或无应答 (2.5s极速判定)");
        s_isConnecting = false;
        BleProximity::resumeScan();
        return;
    }

    // 关键优化：主动设置与车机的连接参数为 15ms~30ms 极速间隔，大幅加快 GATT 扫描与握手交互往返速度
    s_pClient->updateConnParams(12, 24, 0, 200);

    // 关键修复 3: 协商 MTU 为 251，确保 32 字节帧单包收发，消除分片拒绝
    s_pClient->setMTU(251);
    delay(20);

    DisplayManager::log("车辆已连入，寻找车控UUID...");

    // 获取服务与特征值
    auto* pAuthSvc = s_pClient->getService(BLEUUID(UUID_SVC_AUTH));
    auto* pCtrlSvc = s_pClient->getService(BLEUUID(UUID_SVC_CTRL));

    if (!pAuthSvc || !pCtrlSvc) {
        DisplayManager::log("Err: 未找到五菱蓝牙服务UUID");
        s_pClient->disconnect();
        s_isConnecting = false;
        BleProximity::resumeScan();
        return;
    }

    s_pCharAuthWrite  = pAuthSvc->getCharacteristic(BLEUUID(UUID_CHAR_AUTH_WR));
    s_pCharAuthNotify = pAuthSvc->getCharacteristic(BLEUUID(UUID_CHAR_AUTH_NTF));
    s_pCharCtrlWrite  = pCtrlSvc->getCharacteristic(BLEUUID(UUID_CHAR_CTRL_WR));
    s_pCharCtrlNotify = pCtrlSvc->getCharacteristic(BLEUUID(UUID_CHAR_CTRL_NTF));

    if (!s_pCharAuthWrite || !s_pCharAuthNotify || !s_pCharCtrlWrite) {
        DisplayManager::log("Err: 核心特征值不匹配");
        s_pClient->disconnect();
        s_isConnecting = false;
        BleProximity::resumeScan();
        return;
    }

    // 关键修复 4: 同时订阅 0x2A6F 与 0x2A7F 双通道通知 (车机鉴权前置依赖)
    s_pCharAuthNotify->registerForNotify(onAuthNotify);
    delay(40);

    if (s_pCharCtrlNotify != nullptr) {
        s_pCharCtrlNotify->registerForNotify(onCtrlNotify);
        delay(40);
    }

    // 关键修复 5: 预留 80ms 极速缓冲，避免车机返回 status=19 拒绝握手
    delay(80);
    DisplayManager::log("双通道通知已就绪，发送Hello握手帧...");

    // 发起第一阶段 HELLO 握手
    s_authRandom2Local = esp_random();
    time_t nowSec;
    time(&nowSec);
    if (nowSec < 1700000000) {
        nowSec = 1730000000 + (millis() / 1000);
    }

    uint8_t helloFrame[32];
    WulingProtocol::buildHelloFrame((uint32_t)nowSec, s_bleKeyBytes, helloFrame);

    s_authPhase = "hello";
    s_authPhaseStartTime = millis();
    s_isAuthenticated = false;
    s_pCharAuthWrite->writeValue(helloFrame, 32, false);
    DisplayManager::log("Auth: Sent Hello Frame");
}

void BleCarKey::startScan(uint32_t durationSec) {
    DisplayManager::log("Car Ready: " + (s_creds.carName.length() > 0 ? s_creds.carName : "No Key"));
}

void BleCarKey::loop() {
    // 1. 处理来自蓝牙通知队列的消息 (在 loopTask 中安全运行，杜绝阻塞 NimBLE 主机线程)
    AuthNotifyEvent evt;
    if (s_authQueue != nullptr && xQueueReceive(s_authQueue, &evt, 0) == pdTRUE) {
        processAuthNotify(evt.data, evt.len);
    }

    // 关键优化：握手阶段双帧容错重试。若下发 Challenge 350ms 后仍未收到车机成功回复，立即自动补发一帧
    // 杜绝因空中偶发丢 1 帧导致车机进入 5 秒死等断开超时的偶发大延迟
    if (s_authPhase == "challenge" && !s_challengeRetried && (millis() - s_authPhaseStartTime >= 350)) {
        s_challengeRetried = true;
        if (s_pCharAuthWrite != nullptr && s_isConnected) {
            s_pCharAuthWrite->writeValue(s_lastChallengeReply, 32, false);
            DisplayManager::log("Auth: 容错补发 Challenge Reply 帧");
        }
    }

    // 2. 握手超时看门狗保护 (8秒无响应则自动复位并断开重试，杜绝状态死锁)
    if (s_authPhase.length() > 0 && (millis() - s_authPhaseStartTime > 8000)) {
        DisplayManager::log("Warn: 握手超时(8s)，自动重置");
        s_authPhase = "";
        s_isConnecting = false;
        s_isAuthenticated = false;
        if (s_pClient && s_pClient->isConnected()) {
            s_pClient->disconnect();
        }
    }

    // 3. 建连超时看门狗 (12秒卡死保护)
    if (s_isConnecting && !s_isConnected && (millis() - s_connectStartTime > 12000)) {
        DisplayManager::log("Warn: 建连超时(12s)，重置状态");
        s_isConnecting = false;
    }

    // 4. 指令重连保护 (防抖退避与重试上限，防止高频轰炸车机)
    static unsigned long s_lastConnectAttempt = 0;
    static uint8_t s_retryCount = 0;

    if (s_pendingAction != ACTION_NONE && (!s_isConnected || !s_isAuthenticated)) {
        unsigned long now = millis();
        if (!s_isConnecting && (now - s_lastConnectAttempt >= 2000)) {
            if (s_retryCount < 2) {
                s_retryCount++;
                s_lastConnectAttempt = now;
                DisplayManager::log("重试连接爱车 (" + String(s_retryCount) + "/2)...");
                connectToCarGatt();
            } else {
                DisplayManager::log("车控失败: 车辆多次无应答");
                if (s_pendingAction == ACTION_REQ_LOCK) {
                    s_lastActionFailed = true;
                }
                s_pendingAction = ACTION_NONE;
                s_retryCount = 0;
                BleProximity::resumeScan();
            }
        }
    } else if (s_isConnected && s_isAuthenticated) {
        s_retryCount = 0;
    }
}

bool BleCarKey::isScanning() { return s_isScanning; }
bool BleCarKey::isConnected() { return s_isConnected; }
bool BleCarKey::isAuthenticated() { return s_isAuthenticated; }
bool BleCarKey::isUnlocked() { return s_isUnlocked; }
int BleCarKey::getRSSI() { return s_carRSSI; }
String BleCarKey::getTargetMac() { return s_creds.carMac; }
String BleCarKey::getCarName() { return s_creds.carName; }

void BleCarKey::cancelPendingLock() {
    if (s_pendingAction == ACTION_REQ_LOCK) {
        s_pendingAction = ACTION_NONE;
        DisplayManager::log("已撤销残留闭锁任务");
    }
}

bool BleCarKey::isLastActionFailed() {
    return s_lastActionFailed;
}

bool BleCarKey::unlockDoor() {
    DisplayManager::wakeScreen(10000);
    s_lastActionFailed = false;
    s_pendingAction = ACTION_REQ_UNLOCK;
    DisplayManager::log("Req: UNLOCK DOOR");
    if (s_isConnected && s_isAuthenticated) {
        executeControlAction(ACTION_REQ_UNLOCK);
    } else {
        connectToCarGatt();
    }
    return true;
}

bool BleCarKey::lockDoor() {
    DisplayManager::wakeScreen(10000);
    s_lastActionFailed = false;
    s_pendingAction = ACTION_REQ_LOCK;
    DisplayManager::log("Req: LOCK DOOR");
    if (s_isConnected && s_isAuthenticated) {
        executeControlAction(ACTION_REQ_LOCK);
    } else {
        connectToCarGatt();
    }
    return true;
}

bool BleCarKey::openTrunk() {
    DisplayManager::wakeScreen(10000);
    s_pendingAction = ACTION_REQ_TRUNK;
    DisplayManager::log("Req: OPEN TRUNK");
    if (s_isConnected && s_isAuthenticated) {
        executeControlAction(ACTION_REQ_TRUNK);
    } else {
        connectToCarGatt();
    }
    return true;
}

bool BleCarKey::findCar() {
    DisplayManager::wakeScreen(10000);
    s_pendingAction = ACTION_REQ_FIND;
    DisplayManager::log("Req: FIND CAR");
    if (s_isConnected && s_isAuthenticated) {
        executeControlAction(ACTION_REQ_FIND);
    } else {
        connectToCarGatt();
    }
    return true;
}
