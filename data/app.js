/* CW Trainer dashboard. Vanilla JS, same-origin requests only. */
(function () {
  "use strict";

  const MAX_PRESS_U = 5;
  const MAX_GAP_U = 8;
  const BLIND_IDLE_MS = 10000;
  const RECONNECT_MAX_MS = 10000;
  const MAX_GROUPS = 240;
  const MAX_DECODED_CHARS = 800;

  // Browser sidetone. The oscillator runs continuously and is gated by a gain
  // node, so a press never pays oscillator start-up cost: only one 128-sample
  // render quantum (about 3 ms) plus the WiFi/WebSocket hop.
  const SPEAKER_FREQ_MIN = 200;
  const SPEAKER_FREQ_MAX = 1000;
  const SPEAKER_FREQ_DEFAULT = 600;
  const SPEAKER_GAIN = 0.22;
  const SPEAKER_STUCK_MS = 5000;
  const LS_SPEAKER_ON = "cw.speakerOn";
  const LS_SPEAKER_FREQ = "cw.speakerFreq";
  const MAX_RECENT_ELEMENTS = 14;

  // Same default bands as lib/cwcore/src/quality.cpp. The badge is only a
  // convenience; the device's findings remain authoritative.
  const BANDS = {
    normal: {
      dit:   { good: [0.7, 1.4], ok: [0.5, 1.8] },
      dah:   { good: [2.5, 3.5], ok: [2.0, 4.0] },
      intra: { good: [0.7, 1.5], ok: [0.5, 1.9] },
      char:  { good: [2.5, 4.0], ok: [2.0, 5.0] },
      word:  { good: [6.0, 9.0], ok: [5.0, 12.0] }
    },
    strict: {
      dit:   { good: [0.8, 1.25], ok: [0.6, 1.5] },
      dah:   { good: [2.7, 3.3], ok: [2.4, 3.6] },
      intra: { good: [0.8, 1.3], ok: [0.6, 1.6] },
      char:  { good: [2.7, 3.5], ok: [2.4, 4.0] },
      word:  { good: [6.5, 8.0], ok: [5.5, 9.5] }
    }
  };

  const state = {
    config: null,
    stats: null,
    lastSeq: 0,
    ws: null,
    wsConnected: false,
    reconnectTimer: null,
    reconnectDelay: 1000,
    keyDown: false,
    pressStart: 0,
    pressFinal: null,
    gapStart: 0,
    gapFinal: null,
    groups: [],
    current: [],
    decoded: "",
    elements: [],
    blindMode: false,
    revealed: false,
    lastActivity: performance.now(),
    unitMs: 150,
    speakerEnabled: false,
    speakerFreq: SPEAKER_FREQ_DEFAULT,
    deviceBuzzerBackup: true
  };

  const $ = (id) => document.getElementById(id);

  // ---------------------------------------------------------------------
  // Browser sidetone (Web Audio)
  // ---------------------------------------------------------------------
  const audio = {
    ctx: null,
    osc: null,
    gain: null,
    supported: !!(window.AudioContext || window.webkitAudioContext)
  };

  function ensureAudio() {
    if (!audio.supported) return null;
    if (audio.ctx) return audio.ctx;

    const Ctor = window.AudioContext || window.webkitAudioContext;
    try {
      // "interactive" asks the browser for the smallest output buffer it can
      // give a page; combined with the always-on oscillator this keeps the
      // sidetone as close to the key edge as the WebSocket allows.
      audio.ctx = new Ctor({ latencyHint: "interactive" });
    } catch (err) {
      audio.supported = false;
      return null;
    }

    const ctx = audio.ctx;
    const osc = ctx.createOscillator();
    osc.type = "sine";
    osc.frequency.value = state.speakerFreq;

    const gain = ctx.createGain();
    gain.gain.value = 0;

    osc.connect(gain);
    gain.connect(ctx.destination);
    osc.start();

    audio.osc = osc;
    audio.gain = gain;
    return ctx;
  }

  function resumeAudio() {
    if (audio.ctx && audio.ctx.state === "suspended") {
      audio.ctx.resume().catch(() => {});
    }
  }

  function speakerOn() {
    if (!state.speakerEnabled) return;
    const ctx = ensureAudio();
    if (!ctx) return;
    resumeAudio();

    const now = ctx.currentTime;
    audio.osc.frequency.setTargetAtTime(state.speakerFreq, now, 0.001);
    audio.gain.gain.cancelScheduledValues(now);
    audio.gain.gain.setTargetAtTime(SPEAKER_GAIN, now, 0.0015);
  }

  function speakerOff() {
    if (!audio.ctx) return;
    const now = audio.ctx.currentTime;
    audio.gain.gain.cancelScheduledValues(now);
    audio.gain.gain.setTargetAtTime(0, now, 0.004);
  }

  function storeValue(key, value) {
    try {
      localStorage.setItem(key, value);
    } catch (err) {
      /* private mode: settings stay in memory only */
    }
  }

  function readValue(key, fallback) {
    try {
      const raw = localStorage.getItem(key);
      return raw === null ? fallback : raw;
    } catch (err) {
      return fallback;
    }
  }

  function clampFreq(value) {
    const n = Number(value);
    if (!isFinite(n)) return SPEAKER_FREQ_DEFAULT;
    return Math.min(SPEAKER_FREQ_MAX, Math.max(SPEAKER_FREQ_MIN, Math.round(n)));
  }

  function updateSpeakerFreqUI() {
    $("speaker-freq").value = String(state.speakerFreq);
    $("speaker-freq-value").textContent = state.speakerFreq + " Hz";
  }

  function applySpeakerFreq(value) {
    state.speakerFreq = clampFreq(value);
    storeValue(LS_SPEAKER_FREQ, String(state.speakerFreq));
    updateSpeakerFreqUI();
    if (audio.ctx) {
      audio.osc.frequency.setTargetAtTime(
        state.speakerFreq, audio.ctx.currentTime, 0.01);
    }
  }

  // The speaker switch is page-local: it only pushes buzzer_enabled=false to
  // the device so the hardware buzzer stays quiet, and restores the previous
  // value when switched off. No new device-side fields are introduced.
  async function setSpeakerEnabled(on) {
    state.speakerEnabled = !!on;
    storeValue(LS_SPEAKER_ON, state.speakerEnabled ? "1" : "0");

    $("speaker-toggle").checked = state.speakerEnabled;
    $("buzzer-toggle").disabled = state.speakerEnabled;

    if (!state.speakerEnabled) {
      speakerOff();
    } else if (!audio.supported) {
      setStatus("This browser has no Web Audio support.", true);
    } else {
      ensureAudio();
      resumeAudio();
    }

    try {
      if (state.speakerEnabled) {
        if (state.config && state.config.buzzer_enabled) {
          state.deviceBuzzerBackup = true;
        }
        await postConfig({ buzzer_enabled: false }, true);
        setStatus("Speaker beep on. On-board buzzer muted.");
      } else {
        await postConfig({ buzzer_enabled: state.deviceBuzzerBackup }, true);
        setStatus("Speaker beep off. On-board buzzer restored.");
      }
    } catch (err) {
      setStatus(err.message, true);
      await loadConfig().catch(() => {});
    }
  }

  function setStatus(text, isError) {
    const el = $("status-line");
    el.textContent = text;
    el.classList.toggle("error", !!isError);
    if (setStatus.timer) clearTimeout(setStatus.timer);
    setStatus.timer = setTimeout(() => {
      el.textContent = "";
      el.classList.remove("error");
    }, 5000);
  }

  function setConnection(online, text) {
    const el = $("connection");
    el.classList.toggle("online", online);
    el.classList.toggle("offline", !online);
    $("connection-text").textContent = text;
  }

  async function fetchJson(url, options) {
    const response = await fetch(url, options);
    const text = await response.text();
    let data = null;
    if (text) {
      try {
        data = JSON.parse(text);
      } catch (err) {
        data = null;
      }
    }
    if (!response.ok) {
      throw new Error((data && data.error) || ("HTTP " + response.status));
    }
    return data;
  }

  function initWpmSelect() {
    const select = $("wpm-select");
    select.textContent = "";
    for (let wpm = 5; wpm <= 25; wpm += 1) {
      const option = document.createElement("option");
      option.value = String(wpm);
      option.textContent = wpm + " WPM";
      select.appendChild(option);
    }
  }

  function applyConfig(cfg) {
    if (!cfg) return;
    state.config = cfg;
    state.unitMs = Number(cfg.unit_ms) > 0 ? Number(cfg.unit_ms) : 1200 / Number(cfg.wpm || 8);
    state.blindMode = !!cfg.blind_mode;

    $("wpm-select").value = String(cfg.wpm);
    $("strictness-select").value = cfg.strictness === "strict" ? "strict" : "normal";
    $("blind-toggle").checked = state.blindMode;
    $("buzzer-toggle").checked = !!cfg.buzzer_enabled;
    $("buzzer-toggle").disabled = state.speakerEnabled;
    $("stats-caption").textContent = "target " + cfg.wpm + " WPM";

    if (!state.blindMode) state.revealed = false;
    updateBlind();
  }

  function updateBlind() {
    document.body.classList.toggle("blind", state.blindMode);
    document.body.classList.toggle("revealed", state.blindMode && state.revealed);
    $("reveal-button").textContent = state.revealed ? "Hide review" : "Reveal review";
  }

  function markActivity() {
    state.lastActivity = performance.now();
    if (state.blindMode) {
      state.revealed = false;
      updateBlind();
    }
  }

  function gapLabel(cls) {
    switch (cls) {
      case "intra": return "element gap";
      case "char": return "letter gap";
      case "word": return "word gap";
      case "pause": return "pause";
      default: return "gap";
    }
  }

  function addSymbol(cls, durU, quality) {
    state.current.push({
      sym: cls === "dah" ? "-" : ".",
      dur_u: Number(durU),
      quality: quality || null
    });
    renderSymbols();
  }

  function addElement(name, durU, quality) {
    state.elements.push({
      name: name,
      dur_u: durU === null || durU === undefined ? null : Number(durU),
      quality: quality || null
    });
    if (state.elements.length > MAX_RECENT_ELEMENTS) state.elements.shift();
    renderElements();
  }

  function trimHistory() {
    if (state.groups.length > MAX_GROUPS) {
      state.groups.splice(0, state.groups.length - MAX_GROUPS);
    }
    if (state.decoded.length > MAX_DECODED_CHARS) {
      state.decoded = "…" + state.decoded.slice(-MAX_DECODED_CHARS);
    }
  }

  function handleEvent(event, replay) {
    if (!event || !event.seq) return;
    if (!replay) markActivity();

    switch (event.type) {
      case "down":
        if (!replay) {
          state.keyDown = true;
          state.pressStart = performance.now();
          state.pressFinal = null;
          state.gapStart = 0;
          // Keep the authoritative gap result (emitted just before this down)
          // visible while the new press is being measured.
          speakerOn();
        }
        break;

      case "up":
        if (!replay) {
          state.keyDown = false;
          state.pressStart = 0;
          state.pressFinal = {
            dur_u: Number(event.dur_u),
            quality: event.quality,
            cls: event.class
          };
          state.gapStart = performance.now();
          state.gapFinal = null;
          speakerOff();
        }
        addSymbol(event.class, event.dur_u, event.quality);
        addElement(event.class, event.dur_u, event.quality);
        break;

      case "gap":
        if (!replay) {
          state.gapStart = 0;
          state.gapFinal = {
            dur_u: Number(event.dur_u),
            quality: event.quality || null,
            cls: event.class
          };
        }
        // Long idle pauses are breaks, not useful practice feedback. Keep
        // actual event timing on the device, but omit pause chips in the UI.
        if (event.class !== "pause") {
          const gapU = Number(event.dur_u);
          const capped = gapU >= MAX_GAP_U;
          addElement(gapLabel(event.class) + (capped ? "+" : ""),
            capped ? MAX_GAP_U : gapU, event.quality || null);
        }
        break;

      case "char":
        finalizeChar(event);
        break;

      case "word":
        finalizeWord();
        break;

      default:
        break;
    }
  }

  function finalizeChar(event) {
    let group = state.current;
    if (!group.length && event.symbols) {
      group = Array.from(event.symbols).map((sym) => ({
        sym: sym,
        dur_u: null,
        quality: null
      }));
    }
    if (group.length) {
      state.groups.push({
        type: "symbols",
        items: group,
        known: !!event.known,
        char: event.char,
        raw: event.symbols || ""
      });
      state.current = [];
    }
    state.decoded += event.known ? event.char : "?";
    trimHistory();
    renderSymbols();
    renderDecoded();
  }

  function finalizeWord() {
    if (state.current.length) {
      state.groups.push({ type: "symbols", items: state.current, known: true });
      state.current = [];
    }
    state.groups.push({ type: "word" });
    if (!state.decoded.endsWith(" ")) state.decoded += " ";
    renderSymbols();
    renderDecoded();
  }

  function renderSymbols() {
    const line = $("symbol-line");
    line.textContent = "";

    function appendGroup(group) {
      const wrap = document.createElement("span");
      wrap.className = "char-group";
      group.items.forEach((item) => {
        const symbol = document.createElement("span");
        symbol.className = "symbol" + (item.quality ? " " + item.quality : "");
        symbol.textContent = item.sym;
        if (item.dur_u !== null && item.dur_u !== undefined) {
          const text = item.sym + " " + item.dur_u.toFixed(2) + "u (" +
            (item.quality || "unrated") + ")";
          symbol.title = text;
          symbol.setAttribute("aria-label", text);
        }
        wrap.appendChild(symbol);
      });
      if (group.known === false) {
        const mark = document.createElement("span");
        mark.className = "unknown-mark";
        mark.textContent = "?";
        mark.title = "unknown pattern " + (group.raw || "");
        wrap.appendChild(mark);
      }
      line.appendChild(wrap);
    }

    state.groups.forEach((group) => {
      if (group.type === "word") {
        const sep = document.createElement("span");
        sep.className = "word-sep";
        sep.textContent = "/";
        line.appendChild(sep);
      } else {
        appendGroup(group);
      }
    });

    if (state.current.length) {
      appendGroup({ type: "symbols", items: state.current, known: true });
    }
  }

  function renderDecoded() {
    $("decoded").textContent = state.decoded;
  }

  function renderElements() {
    const box = $("element-list");
    box.textContent = "";
    if (!state.elements.length) {
      const empty = document.createElement("span");
      empty.className = "element-chip";
      empty.textContent = "no elements yet";
      box.appendChild(empty);
      return;
    }

    state.elements.forEach((element) => {
      const chip = document.createElement("span");
      chip.className = "element-chip" + (element.quality ? " " + element.quality : "");
      const accessibleQuality = element.quality ? ", " + element.quality : "";
      chip.setAttribute("aria-label", element.name + " " +
        (element.dur_u === null ? "unmeasured" : element.dur_u.toFixed(2) + " units") +
        accessibleQuality);

      const label = document.createElement("span");
      label.textContent = element.name;

      const value = document.createElement("span");
      value.textContent = element.dur_u === null ? "—" : element.dur_u.toFixed(2) + "u";

      chip.appendChild(label);
      chip.appendChild(value);

      box.appendChild(chip);
    });

    // Keep only the newest chips that fit in this single row. Older entries
    // are discarded from both the display and its in-memory history.
    while (state.elements.length > 1 && box.scrollWidth > box.clientWidth) {
      state.elements.shift();
      box.removeChild(box.firstElementChild);
    }
  }

  function qualityFor(key, mean) {
    const profile = BANDS[(state.config && state.config.strictness) || "normal"];
    const band = profile && profile[key];
    if (!band) return "none";
    if (mean >= band.good[0] && mean <= band.good[1]) return "good";
    if (mean >= band.ok[0] && mean <= band.ok[1]) return "ok";
    return "bad";
  }

  function makeBadge(text, cls) {
    const badge = document.createElement("span");
    badge.className = "badge " + (cls || "none");
    badge.textContent = text;
    return badge;
  }

  function makeCell(text) {
    const td = document.createElement("td");
    td.textContent = text;
    return td;
  }

  function renderStats() {
    const stats = state.stats;
    if (!stats) return;

    $("measured-wpm").textContent =
      stats.wpm_effective === null || stats.wpm_effective === undefined
        ? "—" : Number(stats.wpm_effective).toFixed(2);
    $("measured-unit").textContent =
      stats.unit_ms_measured === null || stats.unit_ms_measured === undefined
        ? "—" : Number(stats.unit_ms_measured).toFixed(1) + " ms";
    $("chars-total").textContent = stats.chars_total || 0;
    $("chars-unknown").textContent = stats.chars_unknown || 0;
    $("stats-caption").textContent = "target " + stats.wpm_target + " WPM";

    const rows = [
      ["dit", "Dit"],
      ["dah", "Dah"],
      ["intra", "Intra gap"],
      ["char", "Letter gap"],
      ["word", "Word gap"]
    ];

    const body = $("stats-body");
    body.textContent = "";
    rows.forEach(([key, label]) => {
      const data = stats.classes ? stats.classes[key] : null;
      const tr = document.createElement("tr");
      tr.appendChild(makeCell(label));

      if (!data || !data.n) {
        tr.appendChild(makeCell("—"));
        tr.appendChild(makeCell("—"));
        tr.appendChild(makeCell(data ? Number(data.ideal_u).toFixed(1) + "u" : "—"));
        const td = document.createElement("td");
        td.appendChild(makeBadge("—", "none"));
        tr.appendChild(td);
      } else {
        const mean = Number(data.mean_u);
        tr.appendChild(makeCell(mean.toFixed(2) + "u"));
        tr.appendChild(makeCell(Number(data.sd_u).toFixed(2) + "u"));
        tr.appendChild(makeCell(Number(data.ideal_u).toFixed(1) + "u"));
        const quality = qualityFor(key, mean);
        const td = document.createElement("td");
        td.appendChild(makeBadge(quality.toUpperCase(), quality));
        tr.appendChild(td);
      }
      body.appendChild(tr);
    });

    renderFindings(stats.findings || []);
  }

  function renderFindings(findings) {
    const list = $("findings");
    list.textContent = "";

    if (!findings.length) {
      const li = document.createElement("li");
      li.className = "empty";
      li.textContent = "No findings yet — keep practising.";
      list.appendChild(li);
      return;
    }

    findings.forEach((finding) => {
      const li = document.createElement("li");
      li.className = finding.severity || "ok";
      li.appendChild(makeBadge((finding.severity || "ok").toUpperCase(),
        finding.severity || "ok"));
      const text = document.createElement("span");
      text.textContent = finding.message;
      li.appendChild(text);
      list.appendChild(li);
    });
  }

  function resetPressBar() {
    $("press-fill").style.width = "0%";
    $("press-fill").className = "bar-fill";
    $("press-value").textContent = "0.00u";
    $("press-shape").textContent = "•";
    $("press-class").textContent = "waiting for a press";
  }

  function resetGapBar() {
    $("gap-fill").style.width = "0%";
    $("gap-fill").className = "bar-fill";
    $("gap-value").textContent = "0.00u";
    $("gap-class").textContent = "intra · letter · word";
  }

  function animateBars() {
    const unit = state.unitMs > 0 ? state.unitMs : 150;

    if (state.keyDown) {
      const units = (performance.now() - state.pressStart) / unit;
      const capped = Math.min(units, MAX_PRESS_U);
      $("press-fill").style.width = (capped / MAX_PRESS_U * 100) + "%";
      $("press-fill").className = "bar-fill";
      $("press-value").textContent = units.toFixed(2) + "u";
      $("press-shape").textContent = units >= 2 ? "–" : "•";
      $("press-class").textContent = units >= 2 ? "dah territory" : "dit territory";
    } else if (state.pressFinal) {
      const units = state.pressFinal.dur_u;
      $("press-fill").style.width =
        (Math.min(units, MAX_PRESS_U) / MAX_PRESS_U * 100) + "%";
      $("press-fill").className = "bar-fill " + (state.pressFinal.quality || "");
      $("press-value").textContent = units.toFixed(2) + "u";
      $("press-shape").textContent = state.pressFinal.cls === "dah" ? "–" : "•";
      $("press-class").textContent =
        state.pressFinal.cls + " · " + state.pressFinal.quality;
    }

    if (state.gapStart && !state.keyDown) {
      const units = (performance.now() - state.gapStart) / unit;
      const capped = Math.min(units, MAX_GAP_U);
      $("gap-fill").style.width = (capped / MAX_GAP_U * 100) + "%";
      $("gap-fill").className = "bar-fill";
      if (units >= MAX_GAP_U) {
        $("gap-value").textContent = MAX_GAP_U.toFixed(2) + "u+";
        $("gap-class").textContent = "word gap · bar full";
        state.gapStart = 0;
        state.gapFinal = { dur_u: MAX_GAP_U, quality: null, cls: "word", capped: true };
      } else {
        $("gap-value").textContent = units.toFixed(2) + "u";
        $("gap-class").textContent =
          units < 2 ? "element gap" : units < 5 ? "letter gap" : "word gap";
      }
    } else if (state.gapFinal) {
      const units = Math.min(state.gapFinal.dur_u, MAX_GAP_U);
      $("gap-fill").style.width =
        (units / MAX_GAP_U * 100) + "%";
      $("gap-fill").className = "bar-fill " + (state.gapFinal.quality || "");
      $("gap-value").textContent = units.toFixed(2) + "u" +
        (state.gapFinal.capped || state.gapFinal.dur_u > MAX_GAP_U ? "+" : "");
      $("gap-class").textContent = gapLabel(state.gapFinal.cls) +
        (state.gapFinal.capped || state.gapFinal.dur_u > MAX_GAP_U ? " · bar full" : "") +
        (state.gapFinal.quality ? " · " + state.gapFinal.quality : "");
    }

    requestAnimationFrame(animateBars);
  }

  function clearDisplay() {
    speakerOff();
    state.keyDown = false;
    state.pressStart = 0;
    state.pressFinal = null;
    state.gapStart = 0;
    state.gapFinal = null;
    state.groups = [];
    state.current = [];
    state.decoded = "";
    state.elements = [];
    resetPressBar();
    resetGapBar();
    renderSymbols();
    renderDecoded();
    renderElements();
  }

  async function loadConfig() {
    const cfg = await fetchJson("/api/config");
    applyConfig(cfg);
  }

  async function loadStats() {
    state.stats = await fetchJson("/api/stats");
    renderStats();
  }

  async function loadEvents(since) {
    const events = await fetchJson("/api/events?since=" + since + "&limit=512");
    if (!Array.isArray(events)) return;
    events.forEach((event) => {
      if (event.seq && event.seq > state.lastSeq) {
        handleEvent(event, true);
        state.lastSeq = event.seq;
      }
    });
  }

  async function postConfig(patch, quiet) {
    const cfg = await fetchJson("/api/config", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(patch)
    });
    applyConfig(cfg);
    if (!quiet) setStatus("Settings saved.");
    return cfg;
  }

  function scheduleReconnect() {
    if (state.reconnectTimer) return;
    const delay = state.reconnectDelay;
    state.reconnectTimer = setTimeout(() => {
      state.reconnectTimer = null;
      connectWebSocket();
    }, delay);
    state.reconnectDelay = Math.min(state.reconnectDelay * 2, RECONNECT_MAX_MS);
  }

  function connectWebSocket() {
    if (state.ws) {
      try {
        state.ws.close();
      } catch (err) {
        /* ignore */
      }
    }

    const protocol = location.protocol === "https:" ? "wss:" : "ws:";
    const ws = new WebSocket(protocol + "//" + location.host + "/ws");
    state.ws = ws;
    setConnection(false, "Connecting…");

    ws.onopen = async () => {
      state.wsConnected = true;
      state.reconnectDelay = 1000;
      setConnection(true, "Live");
      try {
        await loadEvents(state.lastSeq);
        await loadStats();
      } catch (err) {
        setStatus("Catch-up failed: " + err.message, true);
      }
    };

    ws.onmessage = (message) => {
      let data = null;
      try {
        data = JSON.parse(message.data);
      } catch (err) {
        return;
      }
      if (data.type === "stats") {
        state.stats = data;
        renderStats();
        return;
      }
      if (data.seq && data.seq > state.lastSeq) {
        handleEvent(data, false);
        state.lastSeq = data.seq;
      }
    };

    ws.onclose = () => {
      state.wsConnected = false;
      // A dropped socket may swallow the matching "up"; never leave the
      // browser tone sounding on its own.
      speakerOff();
      setConnection(false, "Reconnecting…");
      scheduleReconnect();
    };

    ws.onerror = () => {
      // onclose follows and schedules the reconnect.
    };
  }

  function wireControls() {
    $("wpm-select").addEventListener("change", async (event) => {
      const oldWpm = state.config ? state.config.wpm : null;
      try {
        const cfg = await postConfig({ wpm: Number(event.target.value) });
        if (oldWpm !== cfg.wpm) {
          clearDisplay();
          await loadStats();
        }
      } catch (err) {
        setStatus(err.message, true);
        await loadConfig().catch(() => {});
      }
    });

    $("strictness-select").addEventListener("change", async (event) => {
      try {
        await postConfig({ strictness: event.target.value });
        await loadStats();
      } catch (err) {
        setStatus(err.message, true);
        await loadConfig().catch(() => {});
      }
    });

    $("blind-toggle").addEventListener("change", async (event) => {
      try {
        await postConfig({ blind_mode: event.target.checked });
        if (state.blindMode) {
          state.revealed = false;
          state.lastActivity = performance.now();
          updateBlind();
        }
      } catch (err) {
        setStatus(err.message, true);
        await loadConfig().catch(() => {});
      }
    });

    $("buzzer-toggle").addEventListener("change", async (event) => {
      try {
        await postConfig({ buzzer_enabled: event.target.checked });
      } catch (err) {
        setStatus(err.message, true);
        await loadConfig().catch(() => {});
      }
    });

    $("speaker-toggle").addEventListener("change", async (event) => {
      await setSpeakerEnabled(event.target.checked);
    });

    $("speaker-freq").addEventListener("input", (event) => {
      applySpeakerFreq(event.target.value);
    });

    // Web Audio starts suspended until the page sees a gesture; resume on the
    // first interaction anywhere so the very first press is not swallowed.
    const unlockAudio = () => resumeAudio();
    document.addEventListener("pointerdown", unlockAudio, true);
    document.addEventListener("keydown", unlockAudio, true);
    document.addEventListener("touchstart", unlockAudio, true);

    // A backgrounded tab throttles timers, so treat leaving as a key-up.
    window.addEventListener("blur", speakerOff);
    document.addEventListener("visibilitychange", () => {
      if (document.hidden) speakerOff();
    });

    $("reset-button").addEventListener("click", async () => {
      try {
        await fetchJson("/api/reset", { method: "POST" });
        clearDisplay();
        await loadStats();
        setStatus("Session reset.");
      } catch (err) {
        setStatus(err.message, true);
      }
    });

    $("export-button").addEventListener("click", () => {
      const link = document.createElement("a");
      link.href = "/api/export";
      link.download = "cw-session.json";
      document.body.appendChild(link);
      link.click();
      link.remove();
    });

    $("reveal-button").addEventListener("click", () => {
      state.revealed = !state.revealed;
      state.lastActivity = performance.now();
      updateBlind();
    });

    $("symbol-line").addEventListener("click", (event) => {
      const symbol = event.target.closest(".symbol");
      if (symbol && symbol.title) setStatus(symbol.title);
    });
  }

  async function bootstrap() {
    initWpmSelect();
    wireControls();
    updateBlind();
    resetPressBar();
    resetGapBar();
    renderSymbols();
    renderDecoded();
    renderElements();

    state.speakerFreq = clampFreq(readValue(LS_SPEAKER_FREQ, SPEAKER_FREQ_DEFAULT));
    updateSpeakerFreqUI();

    try {
      await loadConfig();
    } catch (err) {
      setStatus("Could not load config: " + err.message, true);
    }

    // Restore the page-local speaker preference. This also re-mutes the device
    // buzzer if the page was reloaded while speaker beep was on.
    if (readValue(LS_SPEAKER_ON, "0") === "1" && audio.supported) {
      await setSpeakerEnabled(true);
    }

    try {
      await loadStats();
    } catch (err) {
      setStatus("Could not load stats: " + err.message, true);
    }

    try {
      await loadEvents(0);
    } catch (err) {
      setStatus("Could not load events: " + err.message, true);
    }

    connectWebSocket();
    requestAnimationFrame(animateBars);

    setInterval(() => {
      if (state.blindMode && !state.revealed &&
          performance.now() - state.lastActivity >= BLIND_IDLE_MS) {
        state.revealed = true;
        updateBlind();
      }
      // Safety net: if an "up" event is ever lost, do not let the browser
      // sidetone hold forever.
      if (state.speakerEnabled && state.keyDown &&
          performance.now() - state.pressStart > SPEAKER_STUCK_MS) {
        state.keyDown = false;
        speakerOff();
      }
    }, 1000);
  }

  bootstrap();
})();
