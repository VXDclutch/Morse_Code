#pragma once
// WiFi station mode with a non-blocking AP fallback, plus mDNS.

#include <Arduino.h>

void wifiBegin();
void wifiLoop();

bool wifiIsConnected();
const char* wifiModeName();
String wifiIp();
