#include "wifi_setup.h"

#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_timer.h>

#include "config.h"

// Local credentials are optional. Without include/secrets.h the example
// placeholders are used, which deliberately fail and bring up the fallback AP.
#if defined(__has_include)
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
#else
#include "secrets.example.h"
#endif

#ifndef AP_FALLBACK_PASS
#define AP_FALLBACK_PASS "cwtrainer"
#endif

namespace {

enum class State { Connecting, Station, Ap, Reconnecting };

State g_state = State::Connecting;
uint64_t g_state_since_us = 0;
uint64_t g_last_reconnect_us = 0;
bool g_mdns_started = false;

void startMdns() {
    if (g_mdns_started) return;
    if (MDNS.begin(MDNS_NAME)) {
        MDNS.addService("http", "tcp", 80);
        g_mdns_started = true;
    } else {
        Serial.println("WiFi: mDNS failed to start");
    }
}

void printStationReady() {
    Serial.printf("WiFi: station connected, IP %s, mDNS %s.local\n",
                  WiFi.localIP().toString().c_str(), MDNS_NAME);
}

void startFallbackAp() {
    WiFi.mode(WIFI_AP);
    bool ok = false;
    if (AP_FALLBACK_PASS[0] == '\0') {
        ok = WiFi.softAP(AP_SSID);
    } else {
        ok = WiFi.softAP(AP_SSID, AP_FALLBACK_PASS);
    }
    g_state = State::Ap;
    g_state_since_us = esp_timer_get_time();
    if (ok) {
        Serial.printf("WiFi: AP fallback \"%s\" at %s\n", AP_SSID,
                      WiFi.softAPIP().toString().c_str());
    } else {
        Serial.println("WiFi: AP fallback failed to start");
    }
}

}  // namespace

void wifiBegin() {
    Serial.printf("WiFi STATUS: CONNECTING in station mode to SSID \"%s\"; fallback AP starts after %u seconds if it fails.\n",
                  WIFI_SSID, WIFI_CONNECT_TIMEOUT_MS / 1000);

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);  // keep the radio responsive; timing itself is in the ISR
    WiFi.setAutoReconnect(true);
    WiFi.setHostname(MDNS_NAME);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    g_state = State::Connecting;
    g_state_since_us = esp_timer_get_time();
    g_last_reconnect_us = g_state_since_us;
}

void wifiLoop() {
    const uint64_t now = esp_timer_get_time();

    switch (g_state) {
        case State::Connecting:
            if (WiFi.status() == WL_CONNECTED) {
                g_state = State::Station;
                startMdns();
                printStationReady();
            } else if (now - g_state_since_us >=
                       static_cast<uint64_t>(WIFI_CONNECT_TIMEOUT_MS) * 1000ULL) {
                startFallbackAp();
            }
            break;

        case State::Station:
            if (WiFi.status() != WL_CONNECTED) {
                if (g_mdns_started) {
                    MDNS.end();
                    g_mdns_started = false;
                }
                g_state = State::Reconnecting;
                g_state_since_us = now;
                g_last_reconnect_us = now;
                Serial.printf("WiFi STATUS: DISCONNECTED from \"%s\"; reconnecting.\n", WIFI_SSID);
            }
            break;

        case State::Reconnecting:
            if (WiFi.status() == WL_CONNECTED) {
                g_state = State::Station;
                startMdns();
                printStationReady();
            } else if (now - g_last_reconnect_us >= 5000000ULL) {
                Serial.printf("WiFi STATUS: STILL RECONNECTING to \"%s\"...\n", WIFI_SSID);
                WiFi.reconnect();
                g_last_reconnect_us = now;
            }
            break;

        case State::Ap:
            break;
    }
}

bool wifiIsConnected() {
    return g_state == State::Station || g_state == State::Ap;
}

const char* wifiModeName() {
    switch (g_state) {
        case State::Station:      return "station";
        case State::Ap:           return "ap";
        case State::Reconnecting: return "reconnecting";
        case State::Connecting:   return "connecting";
    }
    return "unknown";
}

String wifiIp() {
    if (g_state == State::Station) return WiFi.localIP().toString();
    if (g_state == State::Ap) return WiFi.softAPIP().toString();
    return String("0.0.0.0");
}
