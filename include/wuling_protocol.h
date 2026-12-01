#pragma once

#include <Arduino.h>
#include <mbedtls/aes.h>

class WulingProtocol {
public:
    // 动作特征标记 (6 字节)
    static constexpr uint8_t ACTION_UNLOCK[6]   = {0x01, 0x01, 0xF2, 0x00, 0x00, 0x00};
    static constexpr uint8_t ACTION_LOCK[6]     = {0x01, 0x02, 0xF2, 0x00, 0x00, 0x00};
    static constexpr uint8_t ACTION_TRUNK[6]    = {0x01, 0x03, 0xF2, 0x00, 0x00, 0x00};
    static constexpr uint8_t ACTION_FIND_CAR[6] = {0x01, 0x04, 0xF2, 0x00, 0x00, 0x00};

    // 协议前缀
    static constexpr uint8_t HELLO_PREFIX[8]    = {0x38, 0xC7, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
    static constexpr uint8_t CHALLENGE_HDR[4]   = {0x38, 0xC7, 0x00, 0x02};
    static constexpr uint8_t CONTROL_PREFIX[8]  = {0x39, 0xD6, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};

    // CRC16-CCITT 校验计算 (多项式 0x1021, 初始值 0xFFFF)
    static uint16_t crc16ccitt(const uint8_t* data, size_t length = 23) {
        uint16_t crc = 0xFFFF;
        for (size_t i = 0; i < length; i++) {
            crc ^= ((uint16_t)data[i]) << 8;
            for (int j = 0; j < 8; j++) {
                if (crc & 0x8000) {
                    crc = (crc << 1) ^ 0x1021;
                } else {
                    crc <<= 1;
                }
            }
        }
        return crc & 0xFFFF;
    }

    static void writeCrc(uint16_t crc, uint8_t* data) {
        data[23] = (crc >> 8) & 0xFF;
        data[24] = crc & 0xFF;
    }

    static void writeIntBE(uint8_t* data, size_t offset, uint32_t value) {
        data[offset]     = (value >> 24) & 0xFF;
        data[offset + 1] = (value >> 16) & 0xFF;
        data[offset + 2] = (value >> 8) & 0xFF;
        data[offset + 3] = value & 0xFF;
    }

    static uint32_t readIntBE(const uint8_t* data, size_t offset) {
        return (((uint32_t)data[offset]) << 24) |
               (((uint32_t)data[offset + 1]) << 16) |
               (((uint32_t)data[offset + 2]) << 8) |
               ((uint32_t)data[offset + 3]);
    }

    static bool hexToBytes(const String& hexStr, uint8_t* out, size_t expectedLen) {
        String clean = hexStr;
        clean.replace(" ", "");
        clean.replace("-", "");
        clean.replace(":", "");
        if (clean.length() < expectedLen * 2) return false;

        for (size_t i = 0; i < expectedLen; i++) {
            char high = clean[i * 2];
            char low  = clean[i * 2 + 1];
            auto parseNibble = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return 0;
            };
            out[i] = (parseNibble(high) << 4) | parseNibble(low);
        }
        return true;
    }

    static String bytesToHex(const uint8_t* data, size_t len) {
        String result = "";
        result.reserve(len * 2);
        const char hexChars[] = "0123456789ABCDEF";
        for (size_t i = 0; i < len; i++) {
            result += hexChars[(data[i] >> 4) & 0x0F];
            result += hexChars[data[i] & 0x0F];
        }
        return result;
    }

    // AES-128-ECB 加密
    static void aes128EcbEncrypt(const uint8_t* key, const uint8_t* plainText, uint8_t* cipherText, size_t length = 32) {
        mbedtls_aes_context ctx;
        mbedtls_aes_init(&ctx);
        mbedtls_aes_setkey_enc(&ctx, key, 128);
        for (size_t i = 0; i < length; i += 16) {
            mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, plainText + i, cipherText + i);
        }
        mbedtls_aes_free(&ctx);
    }

    // AES-128-ECB 解密
    static void aes128EcbDecrypt(const uint8_t* key, const uint8_t* cipherText, uint8_t* plainText, size_t length = 32) {
        mbedtls_aes_context ctx;
        mbedtls_aes_init(&ctx);
        mbedtls_aes_setkey_dec(&ctx, key, 128);
        for (size_t i = 0; i < length; i += 16) {
            mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_DECRYPT, cipherText + i, plainText + i);
        }
        mbedtls_aes_free(&ctx);
    }

    // 派生认证会话密钥：masterKey XOR masterRandom
    static bool deriveAuthSessionKey(const String& masterKeyHex, const String& masterRandomHex, uint8_t* outKey16) {
        uint8_t k1[16], k2[16];
        if (!hexToBytes(masterKeyHex, k1, 16) || !hexToBytes(masterRandomHex, k2, 16)) {
            return false;
        }
        for (int i = 0; i < 16; i++) {
            outKey16[i] = k1[i] ^ k2[i];
        }
        return true;
    }

    // 派生控车指令会话 IV 密钥：[remoteRandom, localRandom, remoteRandom, localRandom]
    static void deriveSessionIv(uint32_t remoteRandom, uint32_t localRandom, uint8_t* outIv16) {
        writeIntBE(outIv16, 0, remoteRandom);
        writeIntBE(outIv16, 4, localRandom);
        writeIntBE(outIv16, 8, remoteRandom);
        writeIntBE(outIv16, 12, localRandom);
    }

    // 格式化并派生 4 字节的 bleKey
    static void deriveBleKeyBytes(const String& keyIdStr, uint8_t* out4B) {
        String clean = keyIdStr;
        clean.replace(" ", "");
        clean.replace("-", "");
        while (clean.length() < 8) clean = "0" + clean;
        clean = clean.substring(clean.length() - 8);
        hexToBytes(clean, out4B, 4);
    }

    // 第一阶段认证握手帧 (HELLO 帧，32 字节)
    static void buildHelloFrame(uint32_t timestampSec, const uint8_t* bleKeyBytes, uint8_t* outFrame32) {
        memset(outFrame32, 0, 32);
        memcpy(outFrame32, HELLO_PREFIX, 8);
        writeIntBE(outFrame32, 8, timestampSec);
        memcpy(outFrame32 + 12, bleKeyBytes, 4);
        outFrame32[16] = 6;
        writeCrc(crc16ccitt(outFrame32, 23), outFrame32);
    }

    // 第二阶段认证挑战应答帧 (CHALLENGE 帧，32 字节密文)
    static void buildChallengeReply(
        const uint8_t* authSessionKey,
        uint32_t localRandom,
        uint32_t remoteRandom,
        const uint8_t* bleKeyBytes,
        uint8_t* outEncryptedFrame32
    ) {
        uint8_t plain[32];
        memset(plain, 0, 32);
        memcpy(plain, CHALLENGE_HDR, 4);
        writeIntBE(plain, 4, localRandom);
        writeIntBE(plain, 8, remoteRandom);
        memcpy(plain + 12, bleKeyBytes, 4);
        plain[16] = 6;
        writeCrc(crc16ccitt(plain, 23), plain);
        aes128EcbEncrypt(authSessionKey, plain, outEncryptedFrame32, 32);
    }

    // 车控指令数据帧 (开锁、关锁、后备箱、寻车，32 字节密文)
    static void buildControlFrame(
        const uint8_t* sessionIv,
        const uint8_t* actionMarker6B,
        const uint8_t* bleKeyBytes,
        uint32_t randomVal,
        uint8_t* outEncryptedFrame32
    ) {
        uint8_t plain[32];
        memset(plain, 0, 32);
        memcpy(plain, CONTROL_PREFIX, 8);
        writeIntBE(plain, 8, randomVal);
        memcpy(plain + 12, bleKeyBytes, 4);
        plain[16] = 6;
        memcpy(plain + 17, actionMarker6B, 6);
        writeCrc(crc16ccitt(plain, 23), plain);
        aes128EcbEncrypt(sessionIv, plain, outEncryptedFrame32, 32);
    }
};
