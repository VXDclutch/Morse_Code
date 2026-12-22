#pragma once
// Central configuration for the CW sending trainer.
//
// Pins, defaults and limits live here. Classification thresholds and quality
// bands are defined in lib/cwcore (pure C++, shared with the native unit
// tests); this header includes them so the whole firmware sees one set of
// values. See lib/cwcore/classifier.h and lib/cwcore/quality.h.

#include <stdint.h>

#include <cwcore/classifier.h>
#include <cwcore/quality.h>
#include <cwcore/types.h>

// ---------------------------------------------------------------------------
// Firmware
// ---------------------------------------------------------------------------
#define FW_VERSION "1.0.0"

// ---------------------------------------------------------------------------
// Hardware pins (NodeMCU-32S)
// ---------------------------------------------------------------------------
#define PIN_KEY 4              // straight key to GND, INPUT_PULLUP, active-low
#define PIN_BUZZER 18          // passive buzzer "+" to GPIO18, "-" to GND
#define KEY_ACTIVE_LOW 1       // pressed == LOW
#define BUZZ_FREQ_DEFAULT 600  // Hz; 2000 is louder on some buzzers
#define BUZZ_FREQ_MIN 200
#define BUZZ_FREQ_MAX 4000

// ---------------------------------------------------------------------------
// Morse timing (PARIS standard)
// ---------------------------------------------------------------------------
#define WPM_DEFAULT 8
#define WPM_MIN 5
#define WPM_MAX 25

// unit_us = 1200000 / wpm. 8 WPM => 150000 us (150 ms).
#define UNIT_US_FOR_WPM(wpm) (1200000UL / (wpm))

// ---------------------------------------------------------------------------
// Debounce
// ---------------------------------------------------------------------------
#define DEBOUNCE_MS_DEFAULT 5
#define DEBOUNCE_MS_MIN 2
#define DEBOUNCE_MS_MAX 20

// ---------------------------------------------------------------------------
// Event buffer / API limits
// ---------------------------------------------------------------------------
#define EVENT_RING_SIZE 512
#define API_EVENTS_DEFAULT_LIMIT 200
#define API_EVENTS_MAX_LIMIT 512

// ---------------------------------------------------------------------------
// Networking
// ---------------------------------------------------------------------------
#define SERIAL_BAUD 115200
#define WIFI_CONNECT_TIMEOUT_MS 15000
#define AP_SSID "CW-Trainer"
#define MDNS_NAME "cwtrainer"

// ---------------------------------------------------------------------------
// UI / serial
// ---------------------------------------------------------------------------
#define WS_STATS_INTERVAL_MS 1000
#define CW_SERIAL_CSV 0      // set to 1 for CSV debug lines