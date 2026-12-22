#include "storage.h"

#include <Preferences.h>

#include "config.h"

namespace {

Preferences g_prefs;
bool g_ready = false;

constexpr const char* kNamespace = "cwtrainer";

}  // namespace

void storageBegin() {
    if (g_ready) return;
    g_ready = g_prefs.begin(kNamespace, false);
}

void storageLoad(Config& out) {
    Config c;  // defaults from config.h
    if (!g_ready) {
        out = c;
        return;
    }

    c.wpm = g_prefs.getUInt("wpm", WPM_DEFAULT);
    c.strictness = g_prefs.getUChar("strict", 0) == 0 ? cw::Strictness::Normal
                                                      : cw::Strictness::Strict;
    c.debounce_ms = g_prefs.getUShort("debounce", DEBOUNCE_MS_DEFAULT);
    c.blind_mode = g_prefs.getBool("blind", false);
    c.buzzer_enabled = g_prefs.getBool("buzzer", true);
    c.buzz_freq_hz = g_prefs.getUShort("buzzfreq", BUZZ_FREQ_DEFAULT);

    sanitizeConfig(c);
    out = c;
}

void storageSave(const Config& in) {
    if (!g_ready) return;
    Config c = in;
    sanitizeConfig(c);

    g_prefs.putUInt("wpm", c.wpm);
    g_prefs.putUChar("strict", c.strictness == cw::Strictness::Strict ? 1 : 0);
    g_prefs.putUShort("debounce", c.debounce_ms);
    g_prefs.putBool("blind", c.blind_mode);
    g_prefs.putBool("buzzer", c.buzzer_enabled);
    g_prefs.putUShort("buzzfreq", c.buzz_freq_hz);
}
