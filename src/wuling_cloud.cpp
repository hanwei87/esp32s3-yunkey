#include "wuling_cloud.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <vector>
#include <mbedtls/aes.h>
#include <mbedtls/md5.h>
#include <mbedtls/sha256.h>
#include <mbedtls/base64.h>

#include "nvs_store.h"
#include "display.h"

extern "C" size_t tinfl_decompress_mem_to_mem(void *pOut_buf, size_t out_buf_len, const void *pSrc_buf, size_t src_buf_len, int flags);

static uint64_t s_baseServerTimeMs = 0;
static unsigned long s_baseLocalMillis = 0;

static String getVirtualImei() {
    uint64_t chipMac = ESP.getEfuseMac();
    char buf[24];
    snprintf(buf, sizeof(buf), "a-%012llx0000", (unsigned long long)(chipMac & 0xFFFFFFFFFFFFULL));
    return String(buf);
}

static uint64_t getCurrentServerTimeMs() {
    if (s_baseServerTimeMs > 0) {
        return s_baseServerTimeMs + (millis() - s_baseLocalMillis);
    }
    return 1794011300000ULL + millis();
}

static const uint8_t* getProdAesKey() {
    // F6F472F595B511EA9237685B35A8F866
    static const uint8_t key[16] = {
        0xF6, 0xF4, 0x72, 0xF5, 0x95, 0xB5, 0x11, 0xEA,
        0x92, 0x37, 0x68, 0x5B, 0x35, 0xA8, 0xF8, 0x66
    };
    return key;
}

static String sha256Hex(const String& input) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, (const unsigned char*)input.c_str(), input.length());
    uint8_t hash[32];
    mbedtls_sha256_finish(&ctx, hash);
    mbedtls_sha256_free(&ctx);

    char buf[65];
    for (int i = 0; i < 32; i++) {
        sprintf(buf + (i * 2), "%02x", hash[i]);
    }
    buf[64] = '\0';
    return String(buf);
}

static String reorderedMd5(const String& input) {
    mbedtls_md5_context ctx;
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    mbedtls_md5_update(&ctx, (const unsigned char*)input.c_str(), input.length());
    uint8_t hash[16];
    mbedtls_md5_finish(&ctx, hash);
    mbedtls_md5_free(&ctx);

    char hex[33];
    for (int i = 0; i < 16; i++) {
        sprintf(hex + (i * 2), "%02x", hash[i]);
    }
    hex[32] = '\0';
    String h(hex);
    return h.substring(24, 32) + h.substring(8, 24) + h.substring(0, 8);
}

static String base64Encode(const uint8_t* data, size_t len) {
    size_t dlen = 0;
    mbedtls_base64_encode(nullptr, 0, &dlen, data, len);
    std::vector<unsigned char> out(dlen + 1, 0);
    mbedtls_base64_encode(out.data(), out.size(), &dlen, data, len);
    return String((char*)out.data());
}

static bool base64Decode(const String& input, std::vector<uint8_t>& output) {
    size_t dlen = 0;
    mbedtls_base64_decode(nullptr, 0, &dlen, (const unsigned char*)input.c_str(), input.length());
    output.resize(dlen);
    int ret = mbedtls_base64_decode(output.data(), output.size(), &dlen, (const unsigned char*)input.c_str(), input.length());
    output.resize(dlen);
    return ret == 0;
}

static String decompressGzipIfPresent(const String& str) {
    if (!str.startsWith("H4sI")) {
        return str;
    }
    std::vector<uint8_t> gzBytes;
    if (!base64Decode(str, gzBytes) || gzBytes.size() <= 18) {
        return str;
    }

    if (gzBytes[0] != 0x1F || gzBytes[1] != 0x8B) {
        return str;
    }

    uint8_t flags = gzBytes[3];
    size_t offset = 10;
    if (flags & 4) { // FEXTRA
        if (offset + 2 >= gzBytes.size()) return str;
        size_t xlen = gzBytes[offset] | (gzBytes[offset + 1] << 8);
        offset += 2 + xlen;
    }
    if (flags & 8) { // FNAME
        while (offset < gzBytes.size() && gzBytes[offset] != 0) offset++;
        offset++;
    }
    if (flags & 16) { // FCOMMENT
        while (offset < gzBytes.size() && gzBytes[offset] != 0) offset++;
        offset++;
    }
    if (flags & 2) { // FHCRC
        offset += 2;
    }

    if (offset + 8 >= gzBytes.size()) return str;
    size_t deflateLen = gzBytes.size() - offset - 8;

    std::vector<char> outBuf(32768, 0);
    size_t decompLen = tinfl_decompress_mem_to_mem(outBuf.data(), outBuf.size() - 1, gzBytes.data() + offset, deflateLen, 4);
    if (decompLen == (size_t)(-1) || decompLen == 0) {
        return str;
    }
    outBuf[decompLen] = '\0';
    return String(outBuf.data());
}

static String encryptBangcle(const String& plainJson) {
    String checkcode = reorderedMd5(plainJson);
    String fullJson = plainJson;
    if (fullJson.endsWith("}")) {
        fullJson = fullJson.substring(0, fullJson.length() - 1) + ",\"checkcode\":\"" + checkcode + "\"}";
    }

    size_t inLen = fullJson.length();
    uint8_t pad = 16 - (inLen % 16);
    size_t totalLen = inLen + pad;
    std::vector<uint8_t> padded(totalLen);
    memcpy(padded.data(), fullJson.c_str(), inLen);
    for (size_t i = inLen; i < totalLen; i++) padded[i] = pad;

    uint8_t iv[16] = {0};
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, getProdAesKey(), 128);

    std::vector<uint8_t> encrypted(totalLen);
    mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, totalLen, iv, padded.data(), encrypted.data());
    mbedtls_aes_free(&aes);

    return "M" + base64Encode(encrypted.data(), encrypted.size());
}

static String decryptBangcle(const String& rawCipher) {
    String clean = rawCipher;
    clean.replace("\\/", "/");
    if (clean.startsWith("M")) clean = clean.substring(1);

    std::vector<uint8_t> decoded;
    if (!base64Decode(clean, decoded) || decoded.empty()) return "";

    uint8_t iv[16] = {0};
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_dec(&aes, getProdAesKey(), 128);

    std::vector<uint8_t> decrypted(decoded.size());
    mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, decoded.size(), iv, decoded.data(), decrypted.data());
    mbedtls_aes_free(&aes);

    if (decrypted.empty()) return "";
    uint8_t pad = decrypted.back();
    if (pad > 16 || pad == 0) return "";
    size_t plainLen = decrypted.size() - pad;

    String plain = String((char*)decrypted.data()).substring(0, plainLen);
    return decompressGzipIfPresent(plain);
}

static String randomNonce(int len = 10) {
    const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    String r = "";
    for (int i = 0; i < len; i++) {
        r += chars[random(0, sizeof(chars) - 1)];
    }
    return r;
}

static bool loginLlb(const String& mobile, const String& password, String& outToken, String& outUserId, String& outErr) {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient https;

    if (!https.begin(client, "https://hapi.00bang.cn/llb/oauth/llb/ucenter/login")) {
        outErr = "无法连接五菱登录服务器";
        return false;
    }

    https.addHeader("Content-Type", "application/x-www-form-urlencoded");
    https.addHeader("Accept", "application/json");
    https.addHeader("User-Agent", "okhttp/4.9.0");

    String postData = "mobile=" + mobile +
                      "&password=" + password +
                      "&client_id=2019041810222516127" +
                      "&client_secret=c5ad2a4290faa3df39683865c2e10310" +
                      "&response_type=token" +
                      "&state=" + randomNonce(8);

    int code = https.POST(postData);
    if (code <= 0) {
        outErr = "登录请求失败，网络异常: " + String(code);
        https.end();
        return false;
    }

    String payload = https.getString();
    https.end();

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload);
    if (err || !doc["result"].as<bool>()) {
        outErr = doc["errorMessage"].as<String>();
        if (outErr.isEmpty()) outErr = "账号或密码不正确";
        return false;
    }

    outToken = doc["data"]["access_token"].as<String>();
    if (outToken.isEmpty()) {
        outToken = doc["data"]["accessToken"].as<String>();
    }

    if (doc["systemTimeMillis"].is<uint64_t>()) {
        s_baseServerTimeMs = doc["systemTimeMillis"].as<uint64_t>();
        s_baseLocalMillis = millis();
    }

    outUserId = mobile;
    return (!outToken.isEmpty());
}

static bool queryCarStatus(const String& token, const String& mobile, String& outVin, String& outUserId, String& outCarName, String& outErr) {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient https;

    const char* url = "https://carc.baojun.net/sgmw/userCarRelation/queryDefaultCarStatus";
    if (!https.begin(client, url)) {
        outErr = "无法连接车联网网关";
        return false;
    }

    uint64_t nowMs = getCurrentServerTimeMs();
    String ts = String((unsigned long long)nowMs);
    String nonce = randomNonce(10);
    String canonical = "/sgmw/userCarRelation/queryDefaultCarStatus";
    String sig = sha256Hex(canonical + token + nonce + ts + "1920");

    https.addHeader("Content-Type", "application/json; charset=UTF-8");
    https.addHeader("Accept", "application/json");
    https.addHeader("User-Agent", "okhttp/4.9.0");
    https.addHeader("channel", "linglingbang");
    https.addHeader("platformNo", "Android");
    https.addHeader("appVersionCode", "1920");
    https.addHeader("appVersion", "V8.2.24");
    https.addHeader("version", "V8.2.24");
    String vImei = getVirtualImei();
    https.addHeader("imei", vImei);
    https.addHeader("imsi", "unknown");
    https.addHeader("deviceModel", "V1938CT");
    https.addHeader("deviceBrand", "vivo");
    https.addHeader("deviceType", "Android");
    https.addHeader("accessChannel", "1");
    https.addHeader("sgmwaccesstoken", token);
    https.addHeader("sgmwtimestamp", ts);
    https.addHeader("sgmwnonce", nonce);
    https.addHeader("sgmwappcode", "sgmw_llb");
    https.addHeader("sgmwappversion", "1920");
    https.addHeader("sgmwsystem", "android");
    https.addHeader("sgmwsystemversion", "10");
    https.addHeader("sgmwplatformno", "android");
    https.addHeader("safe-level", "1");
    https.addHeader("sgmwsignature", sig);

    String innerJson = "{\"ostype\":\"and\",\"imei\":\"" + vImei + "\",\"mac\":\"" + vImei + "\",\"model\":\"V1938CT\",\"sdk\":\"29\",\"serviceTime\":\"" + String((unsigned long long)(nowMs + 1)) + "\",\"mod\":\"vivo\"}";
    String encSd = encryptBangcle(innerJson);
    String body = "{\"sd\":\"" + encSd + "\"}";

    int code = https.POST(body);
    if (code <= 0) {
        outErr = "查询车辆网关异常: " + String(code);
        https.end();
        return false;
    }

    String resp = https.getString();
    https.end();

    JsonDocument rawDoc;
    deserializeJson(rawDoc, resp);
    String decryptedJson = resp;
    if (rawDoc["sd"].is<String>()) {
        decryptedJson = decryptBangcle(rawDoc["sd"].as<String>());
    }

    JsonDocument carDoc;
    DeserializationError err = deserializeJson(carDoc, decryptedJson);
    if (err) {
        outErr = "解析车辆档案失败";
        return false;
    }

    auto carInfo = carDoc["data"]["carInfo"];
    outVin = carInfo["vin"].as<String>();
    if (carInfo["bindCarUserMobile"].is<String>() && carInfo["bindCarUserMobile"].as<String>().length() > 0) {
        outUserId = carInfo["bindCarUserMobile"].as<String>();
    } else if (carInfo["userId"].is<String>()) {
        outUserId = carInfo["userId"].as<String>();
    } else {
        outUserId = mobile;
    }

    outCarName = carInfo["carName"].as<String>();
    if (outCarName.isEmpty()) outCarName = carInfo["carTypeName"].as<String>();
    if (outCarName.isEmpty()) outCarName = carInfo["carModelName"].as<String>();
    if (outCarName.isEmpty()) outCarName = carInfo["plateNum"].as<String>();
    if (outCarName.isEmpty()) outCarName = "宝骏云海";

    if (outVin.isEmpty()) {
        outErr = "账号下未查询到有效绑定的车辆 VIN";
        return false;
    }
    return true;
}

static bool queryBleKey(const String& token, const String& vin, const String& userId,
                        String& outMac, String& outKey, String& outMasterKey, String& outMasterRnd, String& outErr) {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient https;

    const char* url = "https://openapi.baojun.net/junApi/sgmw/car/control/ble/key/query";
    if (!https.begin(client, url)) {
        outErr = "无法连接蓝牙钥匙网关";
        return false;
    }

    uint64_t nowMs = getCurrentServerTimeMs();
    String ts = String((unsigned long long)nowMs);
    String nonce = randomNonce(10);
    String canonical = "/sgmw/car/control/ble/key/query";
    String sig = sha256Hex(canonical + token + nonce + ts + "1920");

    https.addHeader("Content-Type", "application/json; charset=UTF-8");
    https.addHeader("Accept", "application/json");
    https.addHeader("User-Agent", "okhttp/4.9.0");
    https.addHeader("channel", "linglingbang");
    https.addHeader("platformNo", "Android");
    https.addHeader("appVersionCode", "1920");
    https.addHeader("appVersion", "V8.2.24");
    https.addHeader("version", "V8.2.24");
    String vImei = getVirtualImei();
    https.addHeader("imei", vImei);
    https.addHeader("deviceModel", "V1938CT");
    https.addHeader("sgmwaccesstoken", token);
    https.addHeader("sgmwtimestamp", ts);
    https.addHeader("sgmwnonce", nonce);
    https.addHeader("sgmwappcode", "sgmw_llb");
    https.addHeader("sgmwappversion", "1920");
    https.addHeader("sgmwsystem", "android");
    https.addHeader("sgmwsystemversion", "10");
    https.addHeader("sgmwplatformno", "android");
    https.addHeader("safe-level", "1");
    https.addHeader("sgmwsignature", sig);

    String innerJson = "{\"vin\":\"" + vin + "\",\"userId\":\"" + userId + "\",\"ostype\":\"and\",\"imei\":\"" + vImei + "\",\"mac\":\"" + vImei + "\",\"model\":\"V1938CT\",\"sdk\":\"29\",\"serviceTime\":\"" + String((unsigned long long)(nowMs + 1)) + "\",\"mod\":\"vivo\"}";
    String encSd = encryptBangcle(innerJson);
    String body = "{\"sd\":\"" + encSd + "\"}";

    int code = https.POST(body);
    if (code <= 0) {
        outErr = "查询蓝牙钥匙网关异常: " + String(code);
        https.end();
        return false;
    }

    String resp = https.getString();
    https.end();

    JsonDocument rawDoc;
    deserializeJson(rawDoc, resp);
    String decryptedJson = resp;
    if (rawDoc["sd"].is<String>()) {
        decryptedJson = decryptBangcle(rawDoc["sd"].as<String>());
    }

    JsonDocument keyDoc;
    deserializeJson(keyDoc, decryptedJson);

    auto data = keyDoc["data"];
    outMac = data["bleMac"].as<String>();
    if (outMac.isEmpty()) outMac = data["macAddress"].as<String>();

    outKey = data["keyId"].as<String>();
    if (outKey.isEmpty()) outKey = data["bleKey"].as<String>();

    outMasterKey = data["masterKey"].as<String>();
    outMasterRnd = data["keyMasterRandom"].as<String>();
    if (outMasterRnd.isEmpty()) outMasterRnd = data["masterRandom"].as<String>();

    // 格式化 MAC 为标准 XX:XX:XX:XX:XX:XX
    outMac.replace(":", "");
    outMac.replace("-", "");
    outMac.toUpperCase();
    if (outMac.length() == 12) {
        String f = "";
        for (int i = 0; i < 12; i += 2) {
            if (i > 0) f += ":";
            f += outMac.substring(i, i + 2);
        }
        outMac = f;
    }

    // 格式化 bleKey 为 8 位大写十六进制
    uint32_t keyNum = (uint32_t)outKey.toInt();
    if (keyNum > 0) {
        char kBuf[16];
        sprintf(kBuf, "%08X", (unsigned int)keyNum);
        outKey = String(kBuf);
    }

    if (outMac.isEmpty() || outMasterKey.isEmpty()) {
        outErr = "官方未下发有效蓝牙钥匙数据，可能车辆尚未激活原厂数字钥匙";
        return false;
    }

    return true;
}

bool WulingCloud::syncFromCloud(const String& mobile, const String& password, String& outMsg) {
    if (WiFi.status() != WL_CONNECTED) {
        outMsg = "ESP32 尚未连入互联网 Wi-Fi，请先确保已联网！";
        DisplayManager::log("Cloud: WiFi disconnected");
        return false;
    }

    DisplayManager::log("Cloud: Login " + mobile);

    // 1. 登录菱菱邦 OAuth
    String accessToken = "";
    String userId = "";
    if (!loginLlb(mobile, password, accessToken, userId, outMsg)) {
        DisplayManager::log("Login Fail: " + outMsg);
        return false;
    }
    DisplayManager::log("OAuth Token OK!");

    // 2. 查询车辆档案
    String vin = "";
    String carName = "";
    if (!queryCarStatus(accessToken, mobile, vin, userId, carName, outMsg)) {
        DisplayManager::log("Query Car Fail: " + outMsg);
        return false;
    }
    DisplayManager::log("VIN: " + vin.substring(0, 8) + "...");

    // 3. 调取车辆蓝牙数字钥匙 (传入绑定手机号)
    String bleMac = "";
    String bleKey = "";
    String masterKey = "";
    String masterRandom = "";
    if (!queryBleKey(accessToken, vin, userId, bleMac, bleKey, masterKey, masterRandom, outMsg)) {
        DisplayManager::log("Query Key Fail: " + outMsg);
        return false;
    }

    // 4. 持久化存储到 NVS Flash
    CarCredentials creds;
    creds.carMac       = bleMac;
    creds.bleKey       = bleKey;
    creds.masterKey    = masterKey;
    creds.masterRandom = masterRandom;
    creds.vin          = vin;
    creds.carName      = carName;
    NvsStore::saveCarCredentials(creds);

    DisplayManager::log("Key Saved: " + bleMac);
    outMsg = "🎉 同步成功！\n车型: " + carName + "\nVIN: " + vin + "\n蓝牙MAC: " + bleMac + "\n钥匙已安全存入 Flash！";
    return true;
}
