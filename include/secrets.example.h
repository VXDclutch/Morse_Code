#pragma once
// Copy this file to "secrets.h" (which is gitignored) and fill in your details.
// The firmware falls back to these placeholder values if secrets.h is missing.

#define WIFI_SSID "your-ssid"
#define WIFI_PASS "your-password"

// Password for the fallback access point "CW-Trainer" (8+ characters).
// Set to "" for an open AP. The AP is only started if station mode fails.
#define AP_FALLBACK_PASS "cwtrainer"