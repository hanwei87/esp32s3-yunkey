#pragma once

#include <Arduino.h>

class WebConfigServer {
public:
    static void startServer();
    static void handleClient();
    static void stop();
    static bool isRunning();
    static unsigned long getLastRequestTime();
};
