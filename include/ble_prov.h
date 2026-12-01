#pragma once

#include <Arduino.h>

typedef void (*WifiProvCallback)(const String& ssid, const String& pwd);

class BleProvisioner {
public:
    static void start(WifiProvCallback onCredentialsReceived);
    static void loop();
    static void notifyStatus(const String& status);
    static void stop();
    static bool isRunning();
};
