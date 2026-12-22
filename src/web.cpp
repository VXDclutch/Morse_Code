#include "web.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <cmath>
#include <esp_timer.h>
#include <stdlib.h>

#include "app.h"
#include "config.h"
#include "cwcore/session.h"
#include "storage.h"
#include "wifi_setup.h"

namespace {

AsyncWebServer g_server(80);
AsyncWebSocket g_ws("/ws");

uint32_t g_last_event_seq = 0;
uint64_t g_last_stats_us = 0;

constexpr uint64_t kStatsIntervalUs =
    static_cast<uint64_t>(WS_STATS_INTERVAL_MS) * 1000ULL;

double round1(double v) { return round(v * 10.0) / 10.0; }
double round2(double v) { return round(v * 100.0) / 100.0; }

void sendJsonDoc(AsyncWebServerRequest* request, int code, JsonDocument& doc) {
    String out;
    serializeJson(doc, out);
    request->send(code, "application/json", out);
}

void sendError(AsyncWebServerRequest* request, int code, const char* message) {
    JsonDocument doc;
    doc["error"] = message;
    sendJsonDoc(request, code, doc);
}

void eventToJson(const cw::Event& e, JsonDocument& doc) {
    doc.clear();
    doc["seq"] = e.seq;
    doc["type"] = cw::eventTypeName(e.type);
    doc["t_us"] = e.t_us;

    if (e.type == cw::EventType::Up || e.type == cw::EventType::Gap) {
        doc["dur_ms"] = round1(static_cast<double>(e.dur_us) / 1000.0);
        doc["dur_u"] = round2(e.dur_u);
        doc["class"] = cw::elementName(e.cls);
        if (e.has_quality) {
            doc["quality"] = cw::qualityName(e.quality);
        }
    }

    if (e.type == cw::EventType::Char) {
        char ch[2] = {e.ch, '\0'};
        doc["symbols"] = e.symbols;
        doc["char"] = ch;
        doc["known"] = e.known;
    }
}

void buildConfigDoc(JsonDocument& doc) {
    doc.clear();
    doc["wpm"] = g_config.wpm;
    doc["unit_ms"] = round2(static_cast<double>(g_session.unitUs()) / 1000.0);
    doc["strictness"] = strictnessName(g_config.strictness);
    doc["debounce_ms"] = g_config.debounce_ms;
    doc["blind_mode"] = g_config.blind_mode;
    doc["buzzer_enabled"] = g_config.buzzer_enabled;
    doc["buzz_freq_hz"] = g_config.buzz_freq_hz;
}

void addClassStat(JsonObject classes, const char* name, cw::ElementClass cls,
                  double ideal_u) {
    const cw::ClassStat& st = g_session.stats().stat(cls);
    JsonObject o = classes[name].to<JsonObject>();
    o["n"] = st.n;
    if (st.n == 0) {
        o["mean_u"] = nullptr;
        o["sd_u"] = nullptr;
        o["min_u"] = nullptr;
        o["max_u"] = nullptr;
    } else {
        o["mean_u"] = round2(st.mean_u);
        o["sd_u"] = round2(st.sd_u());
        o["min_u"] = round2(st.min_u);
        o["max_u"] = round2(st.max_u);
    }
    o["ideal_u"] = ideal_u;
}

void buildStatsDoc(JsonDocument& doc, bool for_websocket) {
    doc.clear();
    if (for_websocket) doc["type"] = "stats";

    doc["wpm_target"] = g_session.wpm();
    doc["unit_ms_target"] = round2(static_cast<double>(g_session.unitUs()) / 1000.0);

    const double measured = g_session.stats().unitMsMeasured();
    if (measured > 0.0) {
        doc["unit_ms_measured"] = round1(measured);
        doc["wpm_effective"] = round2(g_session.stats().wpmEffective());
    } else {
        doc["unit_ms_measured"] = nullptr;
        doc["wpm_effective"] = nullptr;
    }

    doc["chars_total"] = g_session.stats().charsTotal();
    doc["chars_unknown"] = g_session.stats().charsUnknown();

    JsonObject classes = doc["classes"].to<JsonObject>();
    addClassStat(classes, "dit", cw::ElementClass::Dit, 1.0);
    addClassStat(classes, "dah", cw::ElementClass::Dah, 3.0);
    addClassStat(classes, "intra", cw::ElementClass::Intra, 1.0);
    addClassStat(classes, "char", cw::ElementClass::Char, 3.0);
    addClassStat(classes, "word", cw::ElementClass::Word, 7.0);

    JsonArray findings = doc["findings"].to<JsonArray>();
    const std::vector<cw::Finding> list =
        g_session.stats().findings(g_config.strictness);
    for (const cw::Finding& f : list) {
        JsonObject o = findings.add<JsonObject>();
        o["class"] = f.class_name.c_str();
        o["severity"] = f.severity.c_str();
        o["message"] = f.message.c_str();
    }
}

void streamEvents(AsyncResponseStream* response, uint32_t since, size_t limit) {
    cw::Event chunk[32];
    JsonDocument doc;
    uint32_t cursor = since;
    size_t sent = 0;
    bool first = true;

    response->print('[');
    while (sent < limit) {
        size_t want = limit - sent;
        if (want > 32) want = 32;
        const size_t n = g_session.eventsSince(cursor, chunk, want);
        if (n == 0) break;
        for (size_t i = 0; i < n; ++i) {
            if (!first) response->print(',');
            eventToJson(chunk[i], doc);
            serializeJson(doc, *response);
            first = false;
            cursor = chunk[i].seq;
            ++sent;
        }
    }
    response->print(']');
}

void handleStatus(AsyncWebServerRequest* request) {
    JsonDocument doc;
    doc["version"] = FW_VERSION;
    doc["uptime_s"] = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
    doc["wifi_mode"] = wifiModeName();
    doc["ip"] = wifiIp();
    doc["mdns"] = String(MDNS_NAME) + ".local";
    doc["free_heap"] = ESP.getFreeHeap();
    sendJsonDoc(request, 200, doc);
}

void handleStats(AsyncWebServerRequest* request) {
    JsonDocument doc;
    appStateLock();
    buildStatsDoc(doc, false);
    appStateUnlock();
    sendJsonDoc(request, 200, doc);
}

void handleConfigGet(AsyncWebServerRequest* request) {
    JsonDocument doc;
    appStateLock();
    buildConfigDoc(doc);
    appStateUnlock();
    sendJsonDoc(request, 200, doc);
}

void handleConfigPost(AsyncWebServerRequest* request, JsonVariant& json) {
    if (!json.is<JsonObjectConst>()) {
        sendError(request, 400, "body must be a JSON object");
        return;
    }

    const JsonObjectConst obj = json.as<JsonObjectConst>();
    Config next;
    appStateLock();
    next = g_config;
    appStateUnlock();

    {
        const JsonVariantConst v = obj["wpm"];
        if (!v.isUnbound()) {
            if (!v.is<int>()) {
                sendError(request, 400, "wpm must be an integer");
                return;
            }
            const int value = v.as<int>();
            if (value < WPM_MIN || value > WPM_MAX) {
                sendError(request, 400, "wpm must be 5 to 25");
                return;
            }
            next.wpm = static_cast<uint32_t>(value);
        }
    }

    {
        const JsonVariantConst v = obj["strictness"];
        if (!v.isUnbound()) {
            if (!v.is<const char*>()) {
                sendError(request, 400, "strictness must be \"normal\" or \"strict\"");
                return;
            }
            if (!parseStrictness(v.as<const char*>(), next.strictness)) {
                sendError(request, 400, "strictness must be \"normal\" or \"strict\"");
                return;
            }
        }
    }

    {
        const JsonVariantConst v = obj["debounce_ms"];
        if (!v.isUnbound()) {
            if (!v.is<int>()) {
                sendError(request, 400, "debounce_ms must be an integer");
                return;
            }
            const int value = v.as<int>();
            if (value < DEBOUNCE_MS_MIN || value > DEBOUNCE_MS_MAX) {
                sendError(request, 400, "debounce_ms must be 2 to 20");
                return;
            }
            next.debounce_ms = static_cast<uint16_t>(value);
        }
    }

    {
        const JsonVariantConst v = obj["blind_mode"];
        if (!v.isUnbound()) {
            if (!v.is<bool>()) {
                sendError(request, 400, "blind_mode must be a boolean");
                return;
            }
            next.blind_mode = v.as<bool>();
        }
    }

    {
        const JsonVariantConst v = obj["buzzer_enabled"];
        if (!v.isUnbound()) {
            if (!v.is<bool>()) {
                sendError(request, 400, "buzzer_enabled must be a boolean");
                return;
            }
            next.buzzer_enabled = v.as<bool>();
        }
    }

    {
        const JsonVariantConst v = obj["buzz_freq_hz"];
        if (!v.isUnbound()) {
            if (!v.is<int>()) {
                sendError(request, 400, "buzz_freq_hz must be an integer");
                return;
            }
            const int value = v.as<int>();
            if (value < BUZZ_FREQ_MIN || value > BUZZ_FREQ_MAX) {
                sendError(request, 400, "buzz_freq_hz must be 200 to 4000");
                return;
            }
            next.buzz_freq_hz = static_cast<uint16_t>(value);
        }
    }

    char err[96] = {0};
    if (!validateConfig(next, err, sizeof(err))) {
        sendError(request, 400, err);
        return;
    }

    bool wpm_changed = false;
    appStateLock();
    wpm_changed = next.wpm != g_config.wpm;
    g_config = next;
    applyConfig(wpm_changed);
    if (wpm_changed) {
        g_last_event_seq = g_session.latestSeq();
    }
    appStateUnlock();

    storageSave(next);

    JsonDocument doc;
    appStateLock();
    buildConfigDoc(doc);
    appStateUnlock();
    sendJsonDoc(request, 200, doc);
}

void handleReset(AsyncWebServerRequest* request) {
    appStateLock();
    g_session.reset(g_config.wpm, g_config.strictness, esp_timer_get_time());
    g_last_event_seq = g_session.latestSeq();
    g_last_stats_us = esp_timer_get_time();
    appStateUnlock();

    JsonDocument doc;
    doc["ok"] = true;
    sendJsonDoc(request, 200, doc);
}

void handleEvents(AsyncWebServerRequest* request) {
    uint32_t since = 0;
    size_t limit = API_EVENTS_DEFAULT_LIMIT;

    if (request->hasParam("since")) {
        since = static_cast<uint32_t>(
            strtoul(request->getParam("since")->value().c_str(), nullptr, 10));
    }
    if (request->hasParam("limit")) {
        long v = strtol(request->getParam("limit")->value().c_str(), nullptr, 10);
        if (v < 0) v = 0;
        if (v > API_EVENTS_MAX_LIMIT) v = API_EVENTS_MAX_LIMIT;
        limit = static_cast<size_t>(v);
    }

    AsyncResponseStream* response = request->beginResponseStream("application/json");
    appStateLock();
    streamEvents(response, since, limit);
    appStateUnlock();
    request->send(response);
}

void handleExport(AsyncWebServerRequest* request) {
    AsyncResponseStream* response = request->beginResponseStream("application/json");
    response->addHeader("Content-Disposition",
                        "attachment; filename=\"cw-session.json\"");

    JsonDocument doc;
    appStateLock();

    buildConfigDoc(doc);
    String config_json;
    serializeJson(doc, config_json);

    buildStatsDoc(doc, false);
    String stats_json;
    serializeJson(doc, stats_json);

    response->print("{\"version\":\"");
    response->print(FW_VERSION);
    response->print("\",\"exported_at_us\":");
    response->print(static_cast<uint64_t>(esp_timer_get_time()));
    response->print(",\"config\":");
    response->print(config_json);
    response->print(",\"stats\":");
    response->print(stats_json);
    response->print(",\"events\":");
    streamEvents(response, 0, API_EVENTS_MAX_LIMIT);
    response->print('}');

    appStateUnlock();
    request->send(response);
}

void onWsEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
               AwsEventType type, void* arg, uint8_t* data, size_t len) {
    (void)server;
    (void)arg;
    (void)data;
    (void)len;

    if (type == WS_EVT_CONNECT) {
        JsonDocument doc;
        appStateLock();
        buildStatsDoc(doc, true);
        appStateUnlock();
        String out;
        serializeJson(doc, out);
        client->text(out);
    }
}

}  // namespace

void webBegin() {
    if (!LittleFS.begin(true)) {
        Serial.println("LittleFS: mount failed");
    }

    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Origin", "*");
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Headers", "Content-Type");
    DefaultHeaders::Instance().addHeader("Access-Control-Allow-Methods",
                                         "GET,POST,OPTIONS");

    g_ws.onEvent(onWsEvent);
    g_server.addHandler(&g_ws);

    g_server.on("/api/status", HTTP_GET, handleStatus);
    g_server.on("/api/stats", HTTP_GET, handleStats);
    g_server.on("/api/events", HTTP_GET, handleEvents);
    g_server.on("/api/config", HTTP_GET, handleConfigGet);
    g_server.on("/api/reset", HTTP_POST, handleReset);
    g_server.on("/api/export", HTTP_GET, handleExport);

    AsyncCallbackJsonWebHandler* config_post =
        new AsyncCallbackJsonWebHandler("/api/config", handleConfigPost);
    config_post->setMethod(HTTP_POST);
    config_post->setMaxContentLength(4096);
    g_server.addHandler(config_post);

    g_server.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");

    g_server.onNotFound([](AsyncWebServerRequest* request) {
        if (request->method() == HTTP_OPTIONS) {
            request->send(204);
            return;
        }
        if (request->url().startsWith("/api/")) {
            sendError(request, 404, "not found");
            return;
        }
        request->send(404, "text/plain", "Not found");
    });

    g_server.begin();

    appStateLock();
    g_last_event_seq = g_session.latestSeq();
    g_last_stats_us = esp_timer_get_time();
    appStateUnlock();
}

void webLoop() {
    const uint64_t now = esp_timer_get_time();

    if (g_ws.count() > 0) {
        cw::Event chunk[16];
        JsonDocument doc;

        while (true) {
            size_t n = 0;
            uint32_t latest = 0;

            appStateLock();
            latest = g_session.latestSeq();
            if (g_last_event_seq >= latest) {
                appStateUnlock();
                break;
            }
            n = g_session.eventsSince(g_last_event_seq, chunk, 16);
            if (n == 0) {
                // The ring was cleared by a reset. Move to the current head so
                // the next new event is picked up normally.
                g_last_event_seq = latest;
                appStateUnlock();
                break;
            }
            g_last_event_seq = chunk[n - 1].seq;
            appStateUnlock();

            for (size_t i = 0; i < n; ++i) {
                eventToJson(chunk[i], doc);
                String out;
                serializeJson(doc, out);
                g_ws.textAll(out);
            }
        }

        // At most one stats message per second.
        bool stats_due = false;
        appStateLock();
        stats_due = (now - g_last_stats_us >= kStatsIntervalUs);
        if (stats_due) g_last_stats_us = now;
        appStateUnlock();

        if (stats_due) {
            JsonDocument stats_doc;
            appStateLock();
            buildStatsDoc(stats_doc, true);
            appStateUnlock();
            String out;
            serializeJson(stats_doc, out);
            g_ws.textAll(out);
        }
    } else {
        // With no clients, keep the cursor current; a new client catches up
        // through /api/events?since=<last seq>.
        appStateLock();
        g_last_event_seq = g_session.latestSeq();
        if (now - g_last_stats_us >= kStatsIntervalUs) g_last_stats_us = now;
        appStateUnlock();
    }

    static uint64_t last_cleanup = 0;
    if (now - last_cleanup >= 1000000ULL) {
        g_ws.cleanupClients();
        last_cleanup = now;
    }
}
