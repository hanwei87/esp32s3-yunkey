#include "nvs_store.h"
#include <Preferences.h>
#include <ArduinoJson.h>

static const char* NS_CONFIG = "car_cfg";

bool NvsStore::init() {
    Preferences p;
    bool ok = p.begin(NS_CONFIG, false);
    if (ok) p.end();
    return ok;
}

bool NvsStore::saveWifi(const String& ssid, const String& password) {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return false;
    p.putString("wifi_ssid", ssid);
    p.putString("wifi_pwd", password);
    p.putBool("has_wifi", true);
    p.end();
    return true;
}

bool NvsStore::loadWifi(String& ssid, String& password) {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) return false;
    ssid = p.getString("wifi_ssid", "");
    password = p.getString("wifi_pwd", "");
    bool has = p.getBool("has_wifi", false);
    p.end();
    return has && (ssid.length() > 0);
}

bool NvsStore::hasWifiConfig() {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) return false;
    bool has = p.getBool("has_wifi", false);
    p.end();
    return has;
}

void NvsStore::clearWifi() {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return;
    p.remove("wifi_ssid");
    p.remove("wifi_pwd");
    p.putBool("has_wifi", false);
    p.end();
}

bool NvsStore::saveCarCredentials(const CarCredentials& creds) {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return false;
    p.putString("car_mac", creds.carMac);
    p.putString("ble_key", creds.bleKey);
    p.putString("master_key", creds.masterKey);
    p.putString("master_rnd", creds.masterRandom);
    p.putString("car_vin", creds.vin);
    p.putString("car_name", creds.carName);
    p.putBool("has_car", true);
    p.end();
    return true;
}

bool NvsStore::loadCarCredentials(CarCredentials& creds) {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) return false;
    creds.carMac       = p.getString("car_mac", "");
    creds.bleKey       = p.getString("ble_key", "");
    creds.masterKey    = p.getString("master_key", "");
    creds.masterRandom = p.getString("master_rnd", "");
    creds.vin          = p.getString("car_vin", "");
    creds.carName      = p.getString("car_name", "");
    bool has = p.getBool("has_car", false);
    p.end();
    return has && (creds.carMac.length() > 0 && creds.masterKey.length() > 0);
}

bool NvsStore::hasCarCredentials() {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) return false;
    bool has = p.getBool("has_car", false);
    p.end();
    return has;
}

void NvsStore::clearCarCredentials() {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return;
    p.remove("car_mac");
    p.remove("ble_key");
    p.remove("master_key");
    p.remove("master_rnd");
    p.remove("car_vin");
    p.remove("car_name");
    p.putBool("has_car", false);
    p.end();
}

bool NvsStore::saveProximityConfig(const ProximityConfig& cfg) {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return false;
    p.putBool("prox_en", cfg.enabled);
    p.putChar("prox_unl_rssi", cfg.unlockRssi);
    p.putChar("prox_lck_rssi", cfg.lockRssi);
    p.putUShort("prox_lck_del", cfg.lockDelaySec);
    p.putString("prox_watch", cfg.watchName);
    p.end();
    return true;
}

bool NvsStore::loadProximityConfig(ProximityConfig& cfg) {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) {
        cfg.enabled = true;
        cfg.unlockRssi = -75; // 升级为 -75dBm（车外车门1.5~2米自然感应范围）
        cfg.lockRssi = -86;   // 离车衰减门限
        cfg.lockDelaySec = 2;
        cfg.watchName = "FIT";
        return false;
    }
    cfg.enabled      = p.getBool("prox_en", true);
    cfg.unlockRssi   = p.getChar("prox_unl_rssi", -75);
    cfg.lockRssi     = p.getChar("prox_lck_rssi", -86);
    cfg.lockDelaySec = p.getUShort("prox_lck_del", 2);
    if (cfg.unlockRssi > -70) {
        // 自动将过去过于严苛的 -65dBm 车内级门限平滑迁移升级为 -75dBm（车外1.5米开锁最佳门限）
        cfg.unlockRssi = -75;
        saveProximityConfig(cfg);
    }
    if (cfg.lockDelaySec == 10) {
        cfg.lockDelaySec = 2; // 自动从旧版 10 秒迁移升级为 2 秒极速防盗落锁
    }
    cfg.watchName    = p.getString("prox_watch", "FIT");
    p.end();
    return true;
}

std::vector<TrustedDevice> NvsStore::loadTrustedDevices() {
    std::vector<TrustedDevice> list;
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) return list;
    String raw = p.getString("trust_devs", "[]");
    p.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, raw);
    if (!err && doc.is<JsonArray>()) {
        for (JsonObject obj : doc.as<JsonArray>()) {
            TrustedDevice d;
            d.name = obj["name"].as<String>();
            d.mac = obj["mac"].as<String>();
            d.keyword = obj["keyword"].as<String>();
            list.push_back(d);
        }
    }
    return list;
}

bool NvsStore::saveTrustedDevices(const std::vector<TrustedDevice>& list) {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (const auto& d : list) {
        JsonObject obj = arr.add<JsonObject>();
        obj["name"] = d.name;
        obj["mac"] = d.mac;
        obj["keyword"] = d.keyword;
    }
    String out;
    serializeJson(doc, out);

    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return false;
    p.putString("trust_devs", out);
    p.end();
    return true;
}

bool NvsStore::addTrustedDevice(const TrustedDevice& dev) {
    auto list = loadTrustedDevices();
    for (const auto& item : list) {
        if (dev.mac.length() > 0 && item.mac.equalsIgnoreCase(dev.mac)) {
            return true; // 已存在相同的 MAC
        }
    }
    list.push_back(dev);
    return saveTrustedDevices(list);
}

bool NvsStore::removeTrustedDevice(size_t index) {
    auto list = loadTrustedDevices();
    if (index >= list.size()) return false;
    list.erase(list.begin() + index);
    return saveTrustedDevices(list);
}

bool NvsStore::saveCarConfig(const String& carMac, const String& bleKey, const String& masterKey) {
    CarCredentials c;
    loadCarCredentials(c);
    c.carMac = carMac;
    c.bleKey = bleKey;
    c.masterKey = masterKey;
    return saveCarCredentials(c);
}

bool NvsStore::loadCarConfig(String& carMac, String& bleKey, String& masterKey) {
    CarCredentials c;
    bool ok = loadCarCredentials(c);
    carMac = c.carMac;
    bleKey = c.bleKey;
    masterKey = c.masterKey;
    return ok;
}

uint32_t NvsStore::getRollingCounter() {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) return 1;
    uint32_t val = p.getUInt("roll_cnt", 1);
    p.end();
    return val;
}

void NvsStore::incRollingCounter() {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return;
    uint32_t val = p.getUInt("roll_cnt", 1);
    val++;
    p.putUInt("roll_cnt", val);
    p.end();
}

void NvsStore::setRollingCounter(uint32_t val) {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return;
    p.putUInt("roll_cnt", val);
    p.end();
}

bool NvsStore::saveCarUnlockedState(bool isUnlocked) {
    Preferences p;
    if (!p.begin(NS_CONFIG, false)) return false;
    p.putBool("car_unlocked", isUnlocked);
    p.end();
    return true;
}

bool NvsStore::loadCarUnlockedState(bool &isUnlocked) {
    Preferences p;
    if (!p.begin(NS_CONFIG, true)) {
        isUnlocked = false;
        return false;
    }
    isUnlocked = p.getBool("car_unlocked", false);
    p.end();
    return true;
}
