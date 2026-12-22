#pragma once
// Shared application state. Kept in one small header so the firmware modules
// can use the same config and session without passing pointers around.

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "cwcore/session.h"

struct Config {
    uint32_t wpm = WPM_DEFAULT;
    cw::Strictness strictness = cw::Strictness::Normal;
    uint16_t debounce_ms = DEBOUNCE_MS_DEFAULT;
    bool blind_mode = false;
    bool buzzer_enabled = true;
    uint16_t buzz_freq_hz = BUZZ_FREQ_DEFAULT;
};

extern Config g_config;
extern cw::Session g_session;

// The web callbacks run on the AsyncTCP task (other core). All access to the
// shared config/session state goes through this small mutex so a config change
// or reset can never tear a key event in progress.
void appBegin();
void appStateLock();
void appStateUnlock();

uint32_t unitUsForWpm(uint32_t wpm);
const char* strictnessName(cw::Strictness s);
bool parseStrictness(const char* text, cw::Strictness& out);

// Clamp values loaded from NVS or supplied by the API.
void sanitizeConfig(Config& c);

// Validate a complete config. Returns false and fills err on failure.
bool validateConfig(const Config& c, char* err, size_t err_len);

// Push the current config into the keyer and session. If wpm_changed, start a
// new session (the README requires a WPM change to reset the session).
void applyConfig(bool wpm_changed);
