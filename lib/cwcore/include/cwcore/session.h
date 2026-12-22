#pragma once
// Session state machine: turns debounced key edges into classified events,
// decodes characters, and feeds statistics. Pure C++; the firmware supplies
// absolute timestamps from esp_timer_get_time() and never touches this state
// from the ISR.
//
// The event ring keeps the most recent 512 events. `seq` is monotonic for the
// whole boot, including across resets, so a browser can always ask for
// "everything after N" without reusing sequence numbers.

#include <stddef.h>
#include <stdint.h>

#include "cwcore/classifier.h"
#include "cwcore/decoder.h"
#include "cwcore/stats.h"
#include "cwcore/types.h"

namespace cw {

enum class EventType { Down = 0, Up, Gap, Char, Word };

inline const char* eventTypeName(EventType t) {
    switch (t) {
        case EventType::Down: return "down";
        case EventType::Up:   return "up";
        case EventType::Gap:  return "gap";
        case EventType::Char: return "char";
        case EventType::Word: return "word";
    }
    return "?";
}

struct Event {
    uint32_t seq = 0;
    EventType type = EventType::Down;
    uint64_t t_us = 0;       // relative to session start
    int64_t dur_us = 0;      // up and gap events
    double dur_u = 0.0;      // up and gap events
    ElementClass cls = ElementClass::Dit;
    Quality quality = Quality::Good;
    bool has_quality = false;
    char symbols[17] = {0};  // char events
    char ch = '?';           // char events
    bool known = false;      // char events
};

class Session {
public:
    static constexpr size_t kRingSize = 512;

    Session() { reset(8, Strictness::Normal, 0); }

    // Clear statistics, events and decoder state and start a new session at
    // now_abs. The event sequence number deliberately keeps counting.
    void reset(uint32_t wpm, Strictness s, uint64_t now_abs);

    void setStrictness(Strictness s) { strictness_ = s; }
    Strictness strictness() const { return strictness_; }

    uint32_t wpm() const { return wpm_; }
    uint32_t unitUs() const { return unit_us_; }
    const Stats& stats() const { return stats_; }
    bool keyDown() const { return key_down_; }
    uint32_t latestSeq() const { return seq_; }

    // Key edges. now_abs is an absolute esp_timer_get_time() value.
    void onDown(uint64_t now_abs);
    void onUp(uint64_t now_abs);

    // Called often from loop(): emits the char event at 2u and the word event
    // at 5u while the key is up. Safe to call at any time.
    void poll(uint64_t now_abs);

    // Copy up to max events with seq > since into out. Returns the number
    // copied. If `since` is older than the ring, the oldest available event is
    // returned first.
    size_t eventsSince(uint32_t since, Event* out, size_t max) const;

private:
    Event& nextEvent(EventType type, uint64_t t_us);
    void emitGap(int64_t gap_us, ElementClass cls, uint64_t t_us);
    void finalizeChar(uint64_t t_us);
    void emitWord(uint64_t t_us);

    Classifier classifier_;
    Decoder decoder_;
    Stats stats_;
    Strictness strictness_ = Strictness::Normal;
    uint32_t wpm_ = 8;
    uint32_t unit_us_ = 150000;

    uint64_t start_abs_ = 0;
    uint64_t down_abs_ = 0;
    uint64_t last_release_abs_ = 0;
    bool key_down_ = false;
    bool have_release_ = false;

    // Idle-timer bookkeeping. Each gap gets one char event and one word event.
    bool char_done_ = false;
    bool word_done_ = false;
    bool word_has_content_ = false;

    Event ring_[kRingSize];
    uint32_t seq_ = 0;
    uint32_t count_ = 0;
};

}  // namespace cw
