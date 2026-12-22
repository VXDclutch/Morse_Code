#include "keyer.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "config.h"

namespace {

constexpr UBaseType_t kEdgeQueueLength = 64;

QueueHandle_t g_edge_queue = nullptr;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

volatile bool g_logical_pressed = false;
volatile int64_t g_last_edge_us = 0;
volatile uint32_t g_debounce_us = DEBOUNCE_MS_DEFAULT * 1000UL;

volatile bool g_buzzer_enabled = true;
volatile uint16_t g_buzz_freq_hz = BUZZ_FREQ_DEFAULT;

bool g_buzzer_on = false;
uint16_t g_buzzer_freq_on = 0;

inline bool readPressed() {
#if KEY_ACTIVE_LOW
    return gpio_get_level(static_cast<gpio_num_t>(PIN_KEY)) == 0;
#else
    return gpio_get_level(static_cast<gpio_num_t>(PIN_KEY)) != 0;
#endif
}

// Runs in interrupt context. It must not call Serial, tone(), WiFi, or any
// heap-allocating code. The critical section protects the 64-bit timestamp and
// the logical state shared with loop().
void IRAM_ATTR keyIsr() {
    const int64_t now = esp_timer_get_time();
    const bool pressed = readPressed();

    BaseType_t higher_priority_woken = pdFALSE;
    portENTER_CRITICAL_ISR(&g_mux);
    if (now - g_last_edge_us >= static_cast<int64_t>(g_debounce_us)) {
        KeyEdge edge{now, pressed};
        if (xQueueSendFromISR(g_edge_queue, &edge, &higher_priority_woken) == pdTRUE) {
            g_last_edge_us = now;
            g_logical_pressed = pressed;
        }
    }
    portEXIT_CRITICAL_ISR(&g_mux);

    if (higher_priority_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

}  // namespace

void keyerBegin(uint16_t debounce_ms, bool buzzer_enabled, uint16_t buzz_freq_hz) {
    pinMode(PIN_KEY, INPUT_PULLUP);
    pinMode(PIN_BUZZER, OUTPUT);
    noTone(PIN_BUZZER);

    g_debounce_us = static_cast<uint32_t>(debounce_ms) * 1000UL;
    g_buzzer_enabled = buzzer_enabled;
    g_buzz_freq_hz = buzz_freq_hz;
    g_buzzer_on = false;
    g_buzzer_freq_on = 0;

    g_edge_queue = xQueueCreate(kEdgeQueueLength, sizeof(KeyEdge));

    const int64_t now = esp_timer_get_time();
    const bool pressed = readPressed();
    g_logical_pressed = pressed;
    g_last_edge_us = now;

    if (pressed && g_edge_queue != nullptr) {
        // A key held at boot must still produce a down edge for the session.
        KeyEdge edge{now, true};
        xQueueSend(g_edge_queue, &edge, 0);
    }

    // Attached from setup(), so this ISR runs on the same core as loop(). That
    // keeps the critical sections above short and avoids cross-core surprises.
    attachInterrupt(digitalPinToInterrupt(PIN_KEY), keyIsr, CHANGE);
}

void keyerLoop() {
    if (g_edge_queue == nullptr) return;

    const int64_t now = esp_timer_get_time();
    const bool pin_pressed = readPressed();

    bool logical = false;
    int64_t last_edge = 0;
    uint32_t debounce = 0;
    bool buzzer_enabled = false;
    uint16_t buzz_freq = 0;

    portENTER_CRITICAL(&g_mux);
    logical = g_logical_pressed;
    last_edge = g_last_edge_us;
    debounce = g_debounce_us;
    buzzer_enabled = g_buzzer_enabled;
    buzz_freq = g_buzz_freq_hz;
    portEXIT_CRITICAL(&g_mux);

    // Safety net: if an edge was lost (for example a full queue) and the pin
    // level disagrees with the logical state after the debounce window, inject
    // a corrective edge. Re-check under the lock so an ISR cannot race us.
    if (pin_pressed != logical && now - last_edge >= static_cast<int64_t>(debounce)) {
        portENTER_CRITICAL(&g_mux);
        if (pin_pressed != g_logical_pressed &&
            now - g_last_edge_us >= static_cast<int64_t>(g_debounce_us)) {
            KeyEdge edge{now, pin_pressed};
            if (xQueueSend(g_edge_queue, &edge, 0) == pdTRUE) {
                g_logical_pressed = pin_pressed;
                g_last_edge_us = now;
            }
        }
        portEXIT_CRITICAL(&g_mux);
    }

    // Buzzer follows the debounced logical state, but the tone is started and
    // stopped here in loop() only. A passive buzzer needs a square wave; steady
    // DC would just click.
    bool pressed_now = false;
    portENTER_CRITICAL(&g_mux);
    pressed_now = g_logical_pressed;
    portEXIT_CRITICAL(&g_mux);

    const bool want_tone = buzzer_enabled && pressed_now;
    if (want_tone) {
        if (!g_buzzer_on || g_buzzer_freq_on != buzz_freq) {
            tone(PIN_BUZZER, buzz_freq);
            g_buzzer_on = true;
            g_buzzer_freq_on = buzz_freq;
        }
    } else if (g_buzzer_on) {
        noTone(PIN_BUZZER);
        g_buzzer_on = false;
    }
}

bool keyerPopEdge(KeyEdge& out) {
    if (g_edge_queue == nullptr) return false;
    return xQueueReceive(g_edge_queue, &out, 0) == pdTRUE;
}

bool keyerPressed() {
    portENTER_CRITICAL(&g_mux);
    const bool pressed = g_logical_pressed;
    portEXIT_CRITICAL(&g_mux);
    return pressed;
}

void keyerSetDebounce(uint16_t debounce_ms) {
    portENTER_CRITICAL(&g_mux);
    g_debounce_us = static_cast<uint32_t>(debounce_ms) * 1000UL;
    portEXIT_CRITICAL(&g_mux);
}

void keyerSetBuzzer(bool enabled, uint16_t buzz_freq_hz) {
    portENTER_CRITICAL(&g_mux);
    g_buzzer_enabled = enabled;
    g_buzz_freq_hz = buzz_freq_hz;
    portEXIT_CRITICAL(&g_mux);
}
