#pragma once

#include <Arduino.h>
#include "nvs_store.h"

class WulingCloud {
public:
    static bool syncFromCloud(const String& mobile, const String& password, String& outMsg);
};
