#include "ble_prov.h"
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <ArduinoJson.h>
#include "display.h"

#define SERVICE_UUID_PROV  "0000fff0-0000-1000-8000-00805f9b34fb"
#define CHAR_UUID_RX       "0000fff1-0000-1000-8000-00805f9b34fb" // 手机向 ESP32 写入 WiFi 账号密码
#define CHAR_UUID_TX       "0000fff2-0000-1000-8000-00805f9b34fb" // ESP32 向手机通知联网状态

static BLEServer* s_pServer = nullptr;
static BLECharacteristic* s_pTxChar = nullptr;
static WifiProvCallback s_callback = nullptr;
static bool s_running = false;

// 异步接收缓冲区（确保 onWrite 在微秒级返回，避免阻塞 BLE 响应）
static volatile bool s_hasNewData = false;
static String s_receivedPayload = "";

class ProvCharCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic* pChar) override {
        String val = pChar->getValue().c_str();
        if (val.length() > 0) {
            s_receivedPayload = val;
            s_hasNewData = true;
        }
    }
};

void BleProvisioner::start(WifiProvCallback onCredentialsReceived) {
    s_callback = onCredentialsReceived;
    s_hasNewData = false;
    s_receivedPayload = "";

    BLEDevice::init("Baojun-Key-Prov");
    BLEDevice::setMTU(512); // 允许长报文传输

    s_pServer = BLEDevice::createServer();
    BLEService* pService = s_pServer->createService(SERVICE_UUID_PROV);

    // 接收特征值 (支持 Write 和 Write without response)
    BLECharacteristic* pRxChar = pService->createCharacteristic(
        CHAR_UUID_RX,
        BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR
    );
    pRxChar->setCallbacks(new ProvCharCallbacks());

    // 状态通知特征值 (Notify / Read)
    s_pTxChar = pService->createCharacteristic(
        CHAR_UUID_TX,
        BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
    );
    s_pTxChar->setValue("WAITING_CONFIG");

    pService->start();

    // 开启广播
    BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
    pAdvertising->addServiceUUID(SERVICE_UUID_PROV);
    pAdvertising->setScanResponse(true);
    pAdvertising->setMinPreferred(0x06);
    BLEDevice::startAdvertising();

    s_running = true;
    DisplayManager::log("BLE Adv: Baojun-Key-Prov");
}

void BleProvisioner::loop() {
    if (!s_running || !s_hasNewData) return;

    // 取出数据并重置标志
    String value = s_receivedPayload;
    s_hasNewData = false;

    DisplayManager::log("Rx: " + value);

    String ssid = "";
    String pwd = "";

    // 1. 尝试解析 JSON: {"ssid":"...","pwd":"..."}
    if (value.startsWith("{")) {
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, value);
        if (!err) {
            ssid = doc["ssid"].as<String>();
            pwd = doc["pwd"] | doc["password"] | "";
        }
    }

    // 2. 尝试解析逗号分隔格式: SSID,PASSWORD
    if (ssid.length() == 0) {
        int commaIdx = value.indexOf(',');
        if (commaIdx >= 0) {
            ssid = value.substring(0, commaIdx);
            pwd = value.substring(commaIdx + 1);
        } else {
            ssid = value;
            pwd = "";
        }
    }

    ssid.trim();
    pwd.trim();

    if (ssid.length() > 0 && s_callback != nullptr) {
        DisplayManager::log("Got SSID: " + ssid);
        if (s_pTxChar) {
            s_pTxChar->setValue("CONNECTING");
            s_pTxChar->notify();
        }
        s_callback(ssid, pwd);
    } else {
        DisplayManager::log("Invalid Format! Use: SSID,PWD");
        if (s_pTxChar) {
            s_pTxChar->setValue("ERR:FORMAT (Use: SSID,PWD)");
            s_pTxChar->notify();
        }
    }
}

void BleProvisioner::notifyStatus(const String& status) {
    if (s_pTxChar && s_running) {
        s_pTxChar->setValue(status.c_str());
        s_pTxChar->notify();
    }
}

void BleProvisioner::stop() {
    if (s_running) {
        BLEDevice::getAdvertising()->stop();
        BLEDevice::deinit(true);
        s_running = false;
        DisplayManager::log("BLE Prov Stopped.");
    }
}

bool BleProvisioner::isRunning() {
    return s_running;
}
