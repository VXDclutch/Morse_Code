#pragma once
// Key capture (ISR + debounce + queue) and the passive-buzzer sidetone.
//
// The ISR only timestamps edges and pushes them to a FreeRTOS queue. All
// tone()/noTone() calls happen in loop() via keyerLoop(), never in the ISR.

#include <stdint.h>

struct KeyEdge {
    int64_t t_us;   // absolute esp_timer_get_time() timestamp
    bool pressed;
};

void keyerBegin(uint16_t debounce_ms, bool buzzer_enabled, uint16_t buzz_freq_hz);
void keyerLoop();

// Non-blocking queue pop. Returns false when no edge is waiting.
bool keyerPopEdge(KeyEdge& out);

bool keyerPressed();
void keyerSetDebounce(uint16_t debounce_ms);
void keyerSetBuzzer(bool enabled, uint16_t buzz_freq_hz);
