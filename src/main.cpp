#include <Arduino.h>
#include <esp_timer.h>

#include "app.h"
#include "config.h"
#include "keyer.h"
#include "storage.h"
#include "web.h"
#include "wifi_setup.h"

namespace {

uint32_t g_serial_seq = 0;

const char* gapTarget(const cw::Event& e) {
    switch (e.cls) {
        case cw::ElementClass::Intra: return "intra";
        case cw::ElementClass::Char:  return "char end";
        case cw::ElementClass::Word:  return "word end";
        case cw::ElementClass::Pause: return "pause";
        default:                      return "?";
    }
}

void logEvent(const cw::Event& e) {
    if (CW_SERIAL_CSV) {
        Serial.printf("%lu,%s,%llu,%lld,%.2f,%s",
                      static_cast<unsigned long>(e.seq), cw::eventTypeName(e.type),
                      static_cast<unsigned long long>(e.t_us),
                      static_cast<long long>(e.dur_us), e.dur_u,
                      cw::elementName(e.cls));
        if (e.has_quality) Serial.printf(",%s", cw::qualityName(e.quality));
        if (e.type == cw::EventType::Char) {
            Serial.printf(",%s,%c,%d", e.symbols, e.ch, e.known ? 1 : 0);
        }
        Serial.println();
        return;
    }

    switch (e.type) {
        case cw::EventType::Up:
            Serial.printf("%s %lld ms (%.2fu, %s)\n", cw::elementName(e.cls),
                          static_cast<long long>(e.dur_us / 1000), e.dur_u,
                          cw::qualityName(e.quality));
            break;

        case cw::EventType::Gap:
            if (e.has_quality) {
                Serial.printf("gap %lld ms (%.2fu, %s) -> %s\n",
                              static_cast<long long>(e.dur_us / 1000), e.dur_u,
                              cw::qualityName(e.quality), gapTarget(e));
            } else {
                Serial.printf("gap %lld ms (%.2fu, pause)\n",
                              static_cast<long long>(e.dur_us / 1000), e.dur_u);
            }
            break;

        case cw::EventType::Char:
            if (e.known) {
                Serial.printf("decoded: %c\n", e.ch);
            } else {
                Serial.printf("decoded: ? (raw %s)\n", e.symbols);
            }
            break;

        case cw::EventType::Word:
            Serial.println("word end");
            break;

        case cw::EventType::Down:
            break;
    }
}

void logNewEvents() {
    cw::Event chunk[16];
    while (true) {
        size_t n = 0;
        uint32_t latest = 0;

        appStateLock();
        n = g_session.eventsSince(g_serial_seq, chunk, 16);
        latest = g_session.latestSeq();
        appStateUnlock();

        if (n == 0) {
            // A reset clears the ring but keeps seq moving. Skip to the head.
            if (g_serial_seq < latest) g_serial_seq = latest;
            break;
        }
        for (size_t i = 0; i < n; ++i) {
            logEvent(chunk[i]);
            g_serial_seq = chunk[i].seq;
        }
    }
}

}  // namespace

void setup() {
    Serial.begin(SERIAL_BAUD);
    Serial.printf("\nCW Trainer %s (ESP32, fixed-speed decoder)\n", FW_VERSION);

    appBegin();
    storageBegin();
    storageLoad(g_config);

    keyerBegin(g_config.debounce_ms, g_config.buzzer_enabled, g_config.buzz_freq_hz);
    g_session.reset(g_config.wpm, g_config.strictness, esp_timer_get_time());
    g_serial_seq = g_session.latestSeq();

    wifiBegin();
    webBegin();

    Serial.printf("Config: %lu WPM, unit %lu us, strictness %s, debounce %u ms, "
                  "buzzer %s at %u Hz\n",
                  static_cast<unsigned long>(g_config.wpm),
                  static_cast<unsigned long>(unitUsForWpm(g_config.wpm)),
                  strictnessName(g_config.strictness), g_config.debounce_ms,
                  g_config.buzzer_enabled ? "on" : "muted", g_config.buzz_freq_hz);
}

void loop() {
    // Buzzer first: the debounced logical state is already updated by the ISR,
    // so the sidetone starts on this pass even before the session drains the
    // edge queue. Nothing here blocks.
    keyerLoop();

    appStateLock();
    KeyEdge edge;
    while (keyerPopEdge(edge)) {
        if (edge.pressed) {
            g_session.onDown(edge.t_us);
        } else {
            g_session.onUp(edge.t_us);
        }
    }
    g_session.poll(esp_timer_get_time());
    appStateUnlock();

    logNewEvents();
    wifiLoop();
    webLoop();

    // Let the idle task run without adding a fixed delay to the key path.
    yield();
}
