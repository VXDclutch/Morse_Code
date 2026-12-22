#include "app.h"

#include <Arduino.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <stdio.h>
#include <string.h>

#include "keyer.h"

Config g_config;
cw::Session g_session;

namespace {
SemaphoreHandle_t g_state_mutex = nullptr;
}

void appBegin() {
    if (g_state_mutex == nullptr) {
        g_state_mutex = xSemaphoreCreateMutex();
    }
}

void appStateLock() {
    if (g_state_mutex != nullptr) {
        xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    }
}

void appStateUnlock() {
    if (g_state_mutex != nullptr) {
        xSemaphoreGive(g_state_mutex);
    }
}

uint32_t unitUsForWpm(uint32_t wpm) {
    return 1200000UL / (wpm ? wpm : 1);
}

const char* strictnessName(cw::Strictness s) {
    return s == cw::Strictness::Strict ? "strict" : "normal";
}

bool parseStrictness(const char* text, cw::Strictness& out) {
    if (text == nullptr) return false;
    if (strcmp(text, "normal") == 0) {
        out = cw::Strictness::Normal;
        return true;
    }
    if (strcmp(text, "strict") == 0) {
        out = cw::Strictness::Strict;
        return true;
    }
    return false;
}

void sanitizeConfig(Config& c) {
    if (c.wpm < WPM_MIN) c.wpm = WPM_MIN;
    if (c.wpm > WPM_MAX) c.wpm = WPM_MAX;

    if (c.debounce_ms < DEBOUNCE_MS_MIN) c.debounce_ms = DEBOUNCE_MS_MIN;
    if (c.debounce_ms > DEBOUNCE_MS_MAX) c.debounce_ms = DEBOUNCE_MS_MAX;

    if (c.buzz_freq_hz < BUZZ_FREQ_MIN) c.buzz_freq_hz = BUZZ_FREQ_MIN;
    if (c.buzz_freq_hz > BUZZ_FREQ_MAX) c.buzz_freq_hz = BUZZ_FREQ_MAX;

    if (c.strictness != cw::Strictness::Normal &&
        c.strictness != cw::Strictness::Strict) {
        c.strictness = cw::Strictness::Normal;
    }
}

bool validateConfig(const Config& c, char* err, size_t err_len) {
    if (c.wpm < WPM_MIN || c.wpm > WPM_MAX) {
        snprintf(err, err_len, "wpm must be %d to %d", WPM_MIN, WPM_MAX);
        return false;
    }
    if (c.debounce_ms < DEBOUNCE_MS_MIN || c.debounce_ms > DEBOUNCE_MS_MAX) {
        snprintf(err, err_len, "debounce_ms must be %d to %d", DEBOUNCE_MS_MIN,
                 DEBOUNCE_MS_MAX);
        return false;
    }
    if (c.buzz_freq_hz < BUZZ_FREQ_MIN || c.buzz_freq_hz > BUZZ_FREQ_MAX) {
        snprintf(err, err_len, "buzz_freq_hz must be %d to %d", BUZZ_FREQ_MIN,
                 BUZZ_FREQ_MAX);
        return false;
    }
    if (c.strictness != cw::Strictness::Normal &&
        c.strictness != cw::Strictness::Strict) {
        snprintf(err, err_len, "strictness must be \"normal\" or \"strict\"");
        return false;
    }
    return true;
}

void applyConfig(bool wpm_changed) {
    keyerSetDebounce(g_config.debounce_ms);
    keyerSetBuzzer(g_config.buzzer_enabled, g_config.buzz_freq_hz);
    g_session.setStrictness(g_config.strictness);

    if (wpm_changed) {
        g_session.reset(g_config.wpm, g_config.strictness, esp_timer_get_time());
    }
}
