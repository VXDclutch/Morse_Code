# CW Sending Trainer (ESP32 + straight key)

Specification and working notes for AI coding agents. Read this whole file before writing any code.

## 1. What this project is

A practice tool for a human learning to **send** Morse code (CW) with a **straight key** at **8 WPM**, for the Indian amateur radio licence (WPC) exam. The real exam is judged by a human examiner, so this tool is a **mirror**, not a judge. Its job is to show the user, with exact numbers, whether their dit/dah lengths and spacing are consistent and close to the ideal ratios, and to tell them *what* to fix.

An ESP32 reads the key, sounds a passive buzzer (driven with a square-wave tone) instantly, measures every key-down and key-up in microseconds, classifies and decodes them with **fixed** thresholds, and serves a live dashboard and JSON endpoints over WiFi.

### Priorities, in order
1. **Timing accuracy** of the measurements (microsecond timestamps taken at the key contact).
2. **Instant sidetone** (buzzer follows the key in under 1 ms, never delayed by WiFi or the UI).
3. **Clear feedback** (live bar, symbols, per-element quality, summary stats with plain-language findings).
4. Simplicity. Do not add features not listed here.

### Non-goals (do not build)
- Adaptive speed tracking. The decoder is **fixed-speed** on purpose; drifting must show up as errors.
- Receiving/copy trainer, audio decoding, radio interfacing.
- Cloud services, accounts, OTA updates, Bluetooth.
- Earphone/DAC output, paddle/iambic keyer logic (straight key only).
- A claim that a correct decode means the user will pass the exam.

## 2. Decisions already made (do not revisit)

| Topic | Decision |
|---|---|
| Board | NodeMCU-32S (classic ESP32, ESP-WROOM-32) |
| Toolchain | PlatformIO in VS Code, framework **Arduino**, platform `espressif32` |
| Delivery | ESP32 hosts the dashboard over WiFi and exposes JSON + WebSocket endpoints |
| Speed | Fixed. `WPM` constant, default **8**, user-changeable 5 to 25 |
| Unit time | `unit_ms = 1200 / WPM` (PARIS standard). 8 WPM = 150 ms |
| Key | Straight key, GPIO 4 to GND, internal pull-up, active-low |
| Buzzer | **Passive** buzzer on GPIO 18, other leg to GND. It must be driven with a square-wave tone; steady DC only produces a click. Confirmed on the user's hardware: `tone(18, 600)` while the key is down works |
| Sidetone pitch | 600 Hz default (`BUZZ_FREQ`, configurable; 2000 Hz is louder on a passive buzzer). Pitch is irrelevant to the exam |
| Frontend | Vanilla HTML/CSS/JS, **no CDN or external requests** (must work offline), mobile friendly |

## 3. Hardware and pins

| Function | GPIO | Notes |
|---|---|---|
| Key | 4 | `INPUT_PULLUP`; key closes to GND; pressed = LOW |
| Passive buzzer "+" | 18 | driven with a square-wave tone; other leg to GND |
| USB serial | built in | 115200 baud, debug output |

- Avoid strapping pins (0, 2, 5, 12, 15) and input-only pins (34 to 39) for anything above.
- Put pin numbers and polarity in a single `config.h` (`PIN_KEY`, `PIN_BUZZER`, `KEY_ACTIVE_LOW`, `BUZZ_FREQ`).
- A small buzzer on a GPIO is acceptable. If it is weak or the pin runs warm, the hardware fix is an NPN transistor driver; this is a user-side change and needs no code change. Do not implement it.

## 4. Project structure

```
cw-trainer/
  platformio.ini
  README.md
  include/
    config.h              # pins, defaults, thresholds, quality bands
    secrets.example.h     # copy to secrets.h (gitignored): WIFI_SSID, WIFI_PASS
  src/
    main.cpp              # setup/loop, wiring of modules
    keyer.cpp/.h          # ISR, debounce, buzzer, edge queue
    wifi_setup.cpp/.h     # STA with AP fallback, mDNS
    web.cpp/.h            # HTTP routes, WebSocket, JSON
    storage.cpp/.h        # Preferences (NVS) for config
  lib/
    cwcore/               # PURE C++, no Arduino/ESP headers, unit-testable on host
      classifier.h/.cpp   # durations -> dit/dah/gap classes
      decoder.h/.cpp      # symbols -> characters (ITU table)
      stats.h/.cpp        # running stats, findings
      quality.h/.cpp      # good/ok/bad bands
  data/                   # served from LittleFS
    index.html
    app.js
    style.css
  test/
    test_cwcore/          # Unity tests, run with `pio test -e native`
```

Keep all timing logic, classification, decoding and statistics inside `lib/cwcore` with no hardware dependencies, so it can be tested on the host with synthetic timings.

## 5. Toolchain and build

Recommended `platformio.ini` (adjust versions to what actually resolves and pin them):

```ini
[env:nodemcu-32s]
platform = espressif32
board = nodemcu-32s
framework = arduino
monitor_speed = 115200
board_build.filesystem = littlefs
lib_deps =
    ESP32Async/ESPAsyncWebServer
    ESP32Async/AsyncTCP
    bblanchon/ArduinoJson@^7

[env:native]
platform = native
test_framework = unity
build_flags = -std=gnu++17
lib_deps = throwtheswitch/Unity
test_build_src = no
```

Commands:
- Build: `pio run`
- Flash firmware: `pio run -t upload`
- Upload dashboard files (LittleFS): `pio run -t uploadfs`
- Serial monitor: `pio device monitor`
- Host tests: `pio test -e native`

If a library choice fails to build, substitute an equivalent (for example the built-in `WebServer` plus `WebSocketsServer` by links2004) and record the change in the "Deviations" section at the end of this file. Do not leave the project unbuildable.

## 6. Timing model

- `unit_us = 1200000 / WPM` (use integers; 8 WPM = 150000 us).
- Express every duration in **units**: `dur_u = dur_us / unit_us`, always against the **target** unit (not an adaptive estimate).
- Timestamps use `esp_timer_get_time()` (64-bit microseconds). Do **not** use `micros()` (32-bit, wraps at about 71 minutes).
- Timestamps in events are relative to session start (`t_us`); a reset or WPM change starts a new session at `t_us = 0`.

At 8 WPM: dit 150 ms, dah 450 ms, intra-character gap 150 ms, character gap 450 ms, word gap 1050 ms.

## 7. Firmware behaviour

### 7.1 Key capture and buzzer (the critical path)
- Attach a **CHANGE** interrupt on `PIN_KEY` (from `setup()`, so it runs on the same core as `loop()`). The ISR is `IRAM_ATTR`.
- In the ISR: read the level, take `esp_timer_get_time()`, apply debounce, and push `{t_us, pressed}` to a FreeRTOS queue or lock-free single-producer ring buffer. **No** `Serial`, heap allocation, WiFi, JSON, or `tone()`/LEDC calls in the ISR.
- **Debounce:** ignore edges that arrive within `debounce_ms` (default 5, range 2 to 20) of the last accepted edge. Additionally, in `loop()`, after the debounce window passes, re-read the pin; if its level disagrees with the logical state, emit a corrective edge so state can never get stuck.
- **Buzzer:** the buzzer is passive, so it needs a tone, not DC. Drive it from `loop()` (which must never block) using the debounced key state: on key-down start a `BUZZ_FREQ` square wave (`tone(PIN_BUZZER, BUZZ_FREQ)` is confirmed to work on the user's board; LEDC PWM is an acceptable alternative), on key-up stop it (`noTone`). Call it only when the state changes, not every loop iteration. Latency from key edge to tone must stay under about 1 ms and must not depend on WiFi activity. Do not start or stop the tone from inside the ISR. `buzzer_enabled=false` mutes it without affecting measurement.

### 7.2 Classification (fixed thresholds, in units)

Key-down duration (known at release):
- `< 2.0u` is a **dit**
- `>= 2.0u` is a **dah**

Key-up (gap) duration:
- `< 2.0u` is an **intra** gap (between elements of one character)
- `>= 2.0u` and `< 5.0u` is a **character** gap
- `>= 5.0u` and `< 15.0u` is a **word** gap
- `>= 15.0u` is a **pause** (user stopped; emitted but excluded from statistics)

Boundaries use `>=` on the upper class. Thresholds are named constants in `config.h`.

### 7.3 Live emission of gaps
A gap's final length is only known when the next key-down occurs, but the UI needs the character and word to appear while the user waits. Therefore, while the key is up, `loop()` checks the elapsed time since the last release:
1. When elapsed reaches **2.0u** (once): finalize the pending symbols, emit a `char` event.
2. When elapsed reaches **5.0u** (once): emit a `word` event.
3. When the next key-down occurs: emit the `gap` event with the full measured duration and class, then the `down` event.

### 7.4 Decoding
- Accumulate `.` and `-` for the current character; on character finalization look up the ITU Morse table: A to Z, 0 to 9, and `. , ? / = + - ' ! ( ) : ; " @ &` (use the standard ITU patterns).
- Unknown pattern: emit `char` with `"char":"?"`, `"known":false`, and the raw `symbols`.
- Sending more than 8 elements without a gap: finalize as unknown.
- Prosigns are out of scope.

### 7.5 Quality bands (per element, for colouring and findings)

Bands are **configuration data** in `config.h`, not hard-coded in logic. Values below are the defaults; two profiles selectable via `strictness`.

Normal profile (good range, then ok range; anything outside is bad), in units:

| Class | good | ok |
|---|---|---|
| dit | 0.7 to 1.4 | 0.5 to 1.8 |
| dah | 2.5 to 3.5 | 2.0 to 4.0 |
| intra gap | 0.7 to 1.5 | 0.5 to 1.9 |
| character gap | 2.5 to 4.0 | 2.0 to 5.0 |
| word gap | 6.0 to 9.0 | 5.0 to 12.0 |

Strict profile:

| Class | good | ok |
|---|---|---|
| dit | 0.8 to 1.25 | 0.6 to 1.5 |
| dah | 2.7 to 3.3 | 2.4 to 3.6 |
| intra gap | 0.8 to 1.3 | 0.6 to 1.6 |
| character gap | 2.7 to 3.5 | 2.4 to 4.0 |
| word gap | 6.5 to 8.0 | 5.5 to 9.5 |

Quality labels: `"good"`, `"ok"`, `"bad"`.

### 7.6 Statistics
Per class (`dit`, `dah`, `intra`, `char`, `word`) keep: count, mean, standard deviation (Welford's algorithm), min, max, all in units. Also:
- `unit_ms_measured`: median of dit durations in ms (fall back to dah/3 if there are fewer than 3 dits).
- `wpm_effective = 1200 / unit_ms_measured`.
- Counts of characters decoded and unknown characters.

**Findings** (plain-language, max 5, sorted by severity then by size of error). For each class with `n >= 5`:
- Mean outside the *good* band gives a finding, for example `"Letter gaps average 1.8u (target 3.0u): you are running letters together"`.
- Coefficient of variation `sd/mean > 0.25` gives an inconsistency finding, for example `"Dahs vary a lot (spread 0.9u)"`.
- If `wpm_effective` differs from the target by more than 15 percent, give a speed finding.
Severity is `"bad"` if the mean is outside the *ok* band, otherwise `"ok"`.

### 7.7 Persistence
Store `wpm`, `strictness`, `debounce_ms`, `blind_mode`, `buzzer_enabled`, `buzz_freq_hz` in NVS via `Preferences`. Statistics and events are RAM only.

### 7.8 Event buffer
Keep the most recent **512** events in a ring buffer with a monotonically increasing `seq` (never reused within a boot).

### 7.9 Serial debug output (115200 baud)
One human-readable line per classified element, for use with the Serial Monitor, for example:

```
dah 462 ms (3.08u, good) | gap 410 ms (2.73u, good) -> char end | decoded: K
```

Also print the IP address, the mDNS name and firmware version at boot. A compile-time flag may switch to CSV.

## 8. Networking

- **WiFi:** try station mode with `WIFI_SSID` / `WIFI_PASS` from `include/secrets.h` (gitignored; commit `secrets.example.h`). If not connected within 15 s, start a fallback access point named `CW-Trainer` (password configurable in `secrets.h`), address `192.168.4.1`.
- **mDNS:** `cwtrainer.local` in station mode.
- **WiFi must never affect measurement.** Timing capture happens in the ISR; networking runs on the other core. Do not do heavy work inside web callbacks. Send WebSocket messages from the main loop or a queue consumer, not from the ISR.
- Allow `Access-Control-Allow-Origin: *` on API routes (local network device, helps development).

## 9. API contract

All JSON is UTF-8. Errors use HTTP 4xx/5xx with `{"error":"message"}`.

### 9.1 Endpoints

| Method | Path | Purpose |
|---|---|---|
| GET | `/` | Dashboard (`index.html` from LittleFS) |
| GET | `/api/status` | Firmware version, uptime, WiFi mode and IP, free heap |
| GET | `/api/stats` | Current summary statistics and findings |
| GET | `/api/events?since=N&limit=M` | Events with `seq > N` (default `since=0`, `limit=200`, max 512) |
| GET | `/api/config` | Current configuration |
| POST | `/api/config` | Update any subset of config fields; changing `wpm` also starts a new session |
| POST | `/api/reset` | Clear stats, events and decoder state; start a new session |
| GET | `/api/export` | Full session JSON with `Content-Disposition: attachment` |
| WS | `/ws` | Live stream of the event objects below plus periodic `stats` messages |

### 9.2 Config object

```json
{
  "wpm": 8,
  "unit_ms": 150,
  "strictness": "normal",
  "debounce_ms": 5,
  "blind_mode": false,
  "buzzer_enabled": true,
  "buzz_freq_hz": 600
}
```

Validation: `wpm` 5 to 25, `strictness` is `"normal"` or `"strict"`, `debounce_ms` 2 to 20, `buzz_freq_hz` 200 to 4000.

### 9.3 Event objects (same shape over `/api/events` and WebSocket)

```json
{"seq":101,"type":"gap","t_us":1503100,"dur_ms":152.0,"dur_u":1.01,"class":"intra","quality":"good"}
{"seq":102,"type":"down","t_us":1503100}
{"seq":103,"type":"up","t_us":1953400,"dur_ms":450.3,"dur_u":3.00,"class":"dah","quality":"good"}
{"seq":104,"type":"char","t_us":2253400,"symbols":".-","char":"A","known":true}
{"seq":105,"type":"word","t_us":2703400}
```

Rules:
- At a key-down edge, emit `gap` (if a previous release exists) **then** `down`.
- `up` carries the dit/dah classification and its quality.
- `char` and `word` are emitted by the idle timers in 7.3; their `t_us` is the detection time.
- `gap.class` is one of `intra`, `char`, `word`, `pause`.
- Durations are numbers, `dur_u` rounded to 2 decimals, `dur_ms` to 1.

### 9.4 Stats object

```json
{
  "wpm_target": 8,
  "unit_ms_target": 150,
  "unit_ms_measured": 138.2,
  "wpm_effective": 8.68,
  "chars_total": 42,
  "chars_unknown": 3,
  "classes": {
    "dit":   {"n":50,"mean_u":0.95,"sd_u":0.12,"min_u":0.7,"max_u":1.3,"ideal_u":1},
    "dah":   {"n":38,"mean_u":2.8,"sd_u":0.31,"min_u":2.1,"max_u":3.6,"ideal_u":3},
    "intra": {"n":60,"mean_u":1.1,"sd_u":0.2,"min_u":0.8,"max_u":1.6,"ideal_u":1},
    "char":  {"n":30,"mean_u":1.8,"sd_u":0.4,"min_u":1.2,"max_u":2.9,"ideal_u":3},
    "word":  {"n":6,"mean_u":6.4,"sd_u":1.0,"min_u":5.1,"max_u":8.0,"ideal_u":7}
  },
  "findings": [
    {"class":"char","severity":"bad","message":"Letter gaps average 1.8u (target 3.0u): you are running letters together"}
  ]
}
```

Over WebSocket, send `{"type":"stats", ...}` at most once per second and after each `char` event. Classes with no data have `n: 0` and null values.

## 10. Dashboard requirements (`data/`)

Vanilla JS, no frameworks, no CDN. Works offline once loaded from the ESP32. Layout works at phone width.

1. **Live bar (current press).** On a `down` event the bar starts growing, animated locally from the browser clock. It shows a dot at first and flips to a dash at **2u** (the classification boundary). Tick markers at **1u** and **3u** show the ideal lengths. On `up`, snap to the authoritative `dur_u` from the device and tint by `quality`.
2. **Live gap bar.** While the key is up, a bar grows with markers at 1u, 3u and 7u (the ideal intra/character/word gaps). The classification boundaries (2u, 5u) are shown subtly. This is the main aid for fixing letter spacing.
3. **Symbol line.** Append each element on release, for example `- . - .   - - . -   /   . - - .`. Characters separated by a wider space, words by `/`. Each symbol is tinted by quality, and its measured length in units appears on hover or tap.
4. **Decoded text** directly under the symbol line. Unknown characters show as `?` with raw symbols visible.
5. **Stats panel** from `/api/stats` (refresh on WebSocket `stats`): measured vs target WPM, a table of the five classes (mean, spread, ideal, a good/ok/bad badge), and the findings list.
6. **Controls:** WPM selector, strictness toggle, blind mode toggle, buzzer mute, Reset, Export (downloads `/api/export`).
7. **Blind mode:** hide the live bar, gap bar, symbol line and decoded text while keying. Show the review (symbols, text, per-element results, stats) when the user presses **Reveal**, or automatically after 10 s of idle.
8. **Accessibility:** do not rely on colour alone; show a text label or symbol for good/ok/bad. Dark theme friendly.
9. **Connection handling:** auto-reconnect the WebSocket, show a connection indicator, and on reconnect fetch `/api/events?since=<last seq>` to catch up.

## 11. Coding rules for the agent

- No blocking `delay()` in `loop()`; use non-blocking timing.
- ISR rules: `IRAM_ATTR`, only touch `volatile` data or the lock-free queue, no `Serial`, no `new`/`malloc`, no `String`.
- All timestamps from `esp_timer_get_time()`; never compare wrapped 32-bit values.
- Do not read or write the `lib/cwcore` state from the ISR; hand over edges via the queue.
- ArduinoJson: size documents explicitly; avoid per-event heap fragmentation where practical (reuse a buffer).
- Keep `lib/cwcore` free of Arduino/ESP headers so it compiles in the `native` environment.
- Comment the **why** for anything timing-critical. Keep functions small.
- Never commit `include/secrets.h`.

## 12. Testing

### 12.1 Host unit tests (`pio test -e native`, synthetic input only)
- **PARIS at 8 WPM**, ideal timings (dit 150, dah 450, intra 150, character gap 450, word gap 1050, in ms) decodes to `PARIS` with every element rated `good`.
- **Boundaries at 8 WPM:** key-down 299.9 ms is a dit and 300.0 ms is a dah; gap 299.9 ms is intra and 300.0 ms is a character gap; gap 749.9 ms is a character gap and 750.0 ms is a word gap; gap 2250 ms (15u) is a pause.
- **Quality bands:** values just inside and outside each band edge, for both profiles.
- **Stats:** known synthetic series give the expected mean, standard deviation and findings; a series with character gaps around 1.8u produces the "running letters together" finding.
- **Decoder:** every table entry round-trips; unknown patterns give `?`; over-long patterns are rejected.
- **Speed change:** WPM 10 gives `unit_us = 120000` and all thresholds scale accordingly.

### 12.2 Firmware checks (manual, on hardware)
- Buzzer sounds with no perceptible lag while WiFi is busy (open the dashboard on two devices and key continuously).
- Debounce: a deliberately dirty press produces exactly one down/up pair.
- 10 minutes of continuous keying with no missed events and monotonically increasing `seq`.
- The device recovers from WiFi loss without stopping the buzzer or the measurements.

## 13. Acceptance criteria (definition of done)

1. `pio run` and `pio test -e native` both pass.
2. Flashed device connects to WiFi (or starts the fallback AP), prints its address on serial, and `/` loads the dashboard with no external requests.
3. Keying PARIS at 8 WPM with decent timing shows `PARIS`, and the stats show means close to the ideals.
4. Deliberately short dahs and squeezed letter gaps produce correct `bad` tints and the matching findings.
5. All endpoints in 9.1 respond with the documented shapes; config changes persist across reboot; changing `wpm` starts a new session.
6. Blind mode hides the live feed and reveals the review on request.
7. README "How to use" section (below) is filled in with the real build and flash steps that worked.

## 14. Notes for the human user

- The exam format (text type, error tolerance, duration) should be confirmed with the WPC/WMO site or the exam centre; this tool does not define the standard.
- A human who can read your sending is the real test. Record yourself and let a licensed ham listen.
- Practise at 8 WPM; use 10 only as a headroom check. When you want to stop depending on the screen, use blind mode.

## 15. How to use

### Wiring

| From | To | Notes |
|---|---|---|
| Straight key | GPIO 4 | The other key terminal goes to GND. Internal pull-up is enabled; pressed reads LOW. |
| Passive buzzer `+` | GPIO 18 | The other leg goes to GND. This must be a **passive** buzzer; it is driven with `tone(18, 600)`. |
| USB | NodeMCU-32S | Serial monitor at **115200** baud. |

If the buzzer is very quiet, try `buzz_freq_hz` around 2000 in the dashboard, or use an NPN
transistor driver. No code change is needed for the transistor.

### WiFi credentials

1. Copy `include/secrets.example.h` to `include/secrets.h`.
2. Set `WIFI_SSID` and `WIFI_PASS` to your network.
3. Optionally set `AP_FALLBACK_PASS` (8+ characters). If you leave it out, the fallback
   password is `cwtrainer`.
4. Do not commit `include/secrets.h`; it is already in `.gitignore`.

If `secrets.h` is missing or the station connection fails within 15 seconds, the board starts
the fallback access point **CW-Trainer**. Join it and open `http://192.168.4.1/`.

### Build, flash and monitor

Run these from the project root (`Morse_Code`). The board may need the **BOOT** button held
while the upload starts, as with any ESP32 board.

```text
pio run                 # build firmware only
pio run -t upload       # flash firmware (hold BOOT if the upload cannot connect)
pio run -t uploadfs     # flash the data/ dashboard to LittleFS
pio device monitor      # 115200 baud serial log
```

The firmware and the dashboard are separate images. Flash **both** the first time, and run
`pio run -t uploadfs` again whenever you change anything in `data/`.

### Dashboard address

- Station mode: the serial log prints the IP address. Open `http://<ip>/` or
  `http://cwtrainer.local/`.
- AP fallback: join the `CW-Trainer` network and open `http://192.168.4.1/`.

The dashboard is fully local: no CDN, no fonts, no external requests. It works offline once the
page has loaded from the ESP32.

### Practising

- Set the speed to 8 WPM (the default). The unit time is 150 ms.
- Watch the **key down** bar while sending: a dot becomes a dash at 2u. Ticks show the ideal
  1u and 3u lengths.
- Watch the **gap** bar after release: the 1u, 3u and 7u markers are the ideal element, letter
  and word gaps. The 2u and 5u lines are the classification boundaries.
- The symbol line shows every element tinted good/ok/bad. Tap or hover a symbol to see its
  measured length in units.
- Use **Blind mode** to hide the live feed while keying. Press **Reveal** or wait 10 seconds
  idle to review the symbols, text, element results and statistics.
- **Speaker beep** (optional) mutes the on-board buzzer and plays the sidetone from this
  computer's speakers instead, useful if you practise with headphones on. The pitch slider
  covers 200-1000 Hz. The browser renders it with a continuously running oscillator that is
  opened and closed by the key events, so the added delay is only the LAN/WebSocket hop
  (a few milliseconds). Speaker beep is a page-local setting kept in `localStorage`; the
  device only receives `buzzer_enabled: false`, so nothing about the normal buzzer path
  changes when it is off.
- **Reset session** clears statistics and events. **Export JSON** downloads the current session.
- Host tests: `pio test -e native`.

## 16. Deviations and open items

- **No library substitution was needed.** `esp32async/ESPAsyncWebServer@3.12.1`,
  `esp32async/AsyncTCP@3.6.1` and `bblanchon/ArduinoJson@7.4.3` all build with
  `espressif32@8.0.0` and Arduino-ESP32 3.3.12.
- `default_envs = nodemcu-32s` was added to `platformio.ini`. Without it, a plain `pio run`
  also tries to link the Arduino firmware in the test-only `native` environment. The command
  `pio test -e native` is unchanged and still builds the pure C++ core on the host.
- Classification thresholds live in `lib/cwcore/include/cwcore/classifier.h`, and the two
  quality-band tables live in `lib/cwcore/src/quality.cpp`. They are configuration data, not
  logic. `include/config.h` includes the cwcore headers so the firmware sees the same values,
  but `lib/cwcore` itself stays free of Arduino/ESP headers as required. Pins and firmware
  defaults remain in `include/config.h`.
- The session/event state machine was added as `lib/cwcore/session.h/.cpp`. It is pure C++ and
  host-testable, and it keeps the idle-timer, event-order and statistics logic out of the ISR
  and out of the web callbacks.
- `/api/config` returns `unit_ms` as a number rounded to 2 decimals. Most WPM values divide
  1200 evenly (8 WPM = 150), but e.g. 7 WPM is returned as 171.43 while the internal unit is
  still the integer `1200000 / WPM` microseconds.
- Pause gaps are emitted with `"class":"pause"` but without a `quality` field, because pause is
  deliberately excluded from quality rating and statistics. All graded gaps carry
  `"quality":"good|ok|bad"`.
- The serial debug output prints one line per classified element (`up` and `gap`) plus a
  `decoded:` line, rather than the single combined example line in section 7.9. It carries the
  same information. Set `CW_SERIAL_CSV` to 1 in `include/config.h` for CSV lines.
- The speed estimate keeps a 1024-sample ring of recent dit/dah durations for the median;
  Welford statistics cover the whole session. This bounds RAM on long sessions.
- `blind_mode` is persisted in NVS as specified and is applied by the dashboard on load.
- **Browser speaker beep is an addition, not a replacement.** The on-board buzzer on GPIO 18 is
  untouched and still driven by `tone()` from `loop()`. The dashboard switch only sends the
  existing `buzzer_enabled: false` field so both sounds cannot play at once, and restores the
  previous value when switched off. No new device-side config field, endpoint or event was
  added. Its pitch slider (200-1000 Hz) is a page-local Web Audio setting; the device's
  `buzz_freq_hz` is unchanged. Latency is one always-on oscillator gated by a gain node (about
  one audio render quantum) plus the LAN WebSocket hop, so expect roughly 5-30 ms depending on
  the WiFi link; the hardware buzzer remains the zero-latency path.
- No `include/secrets.h` was created. Only `include/secrets.example.h` is present; the fallback
  AP password defaults to `cwtrainer` if `AP_FALLBACK_PASS` is not defined.
- Open items that need real hardware: confirm the <1 ms sidetone feel, run the dirty-key
  debounce check, key continuously for 10 minutes and verify monotonically increasing `seq`,
  and pull the WiFi router to confirm recovery. These cannot be tested from a host build.

