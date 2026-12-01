#pragma once

#include <Arduino.h>
#include "config.h"

class DisplayManager {
public:
    static bool init();
    static void update(const SystemRuntime& rt);
    static void log(const String& msg);
    static void setBrightness(uint8_t brightness);
    static String getBlackboxLogs();
    static void wakeScreen(uint32_t durationMs = 10000);
    static bool isAwake();
    static void flushLogs();
};
