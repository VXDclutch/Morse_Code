#include "cwcore/session.h"

#include <string.h>

#include "cwcore/quality.h"

namespace cw {

void Session::reset(uint32_t wpm, Strictness s, uint64_t now_abs) {
    wpm_ = wpm ? wpm : 8;
    unit_us_ = 1200000UL / wpm_;
    if (unit_us_ == 0) unit_us_ = 1;
    strictness_ = s;

    classifier_.setUnit(unit_us_);
    stats_.setTarget(wpm_, unit_us_);
    stats_.reset();
    decoder_.reset();

    start_abs_ = now_abs;
    down_abs_ = 0;
    last_release_abs_ = 0;
    key_down_ = false;
    have_release_ = false;
    char_done_ = false;
    word_done_ = false;
    word_has_content_ = false;

    // Keep seq_ monotonic across resets; only the buffered events are cleared.
    count_ = 0;
}

Event& Session::nextEvent(EventType type, uint64_t t_us) {
    const uint32_t s = seq_ + 1;
    Event& e = ring_[s % kRingSize];
    e = Event{};
    e.seq = s;
    e.type = type;
    e.t_us = t_us;
    seq_ = s;
    if (count_ < kRingSize) ++count_;
    return e;
}

void Session::emitGap(int64_t gap_us, ElementClass cls, uint64_t t_us) {
    Event& e = nextEvent(EventType::Gap, t_us);
    e.dur_us = gap_us;
    e.dur_u = classifier_.toUnits(gap_us);
    e.cls = cls;
    e.has_quality = isGraded(cls);
    if (e.has_quality) {
        e.quality = classifyQuality(cls, gap_us, unit_us_, strictness_);
    }
}

void Session::finalizeChar(uint64_t t_us) {
    if (char_done_) return;
    char_done_ = true;
    if (decoder_.empty()) return;

    const DecodedChar dc = decoder_.finalize();
    Event& e = nextEvent(EventType::Char, t_us);
    strncpy(e.symbols, dc.raw, sizeof(e.symbols) - 1);
    e.symbols[sizeof(e.symbols) - 1] = '\0';
    e.ch = dc.text;
    e.known = dc.known;
    stats_.noteChar(dc.known);
    word_has_content_ = true;
}

void Session::emitWord(uint64_t t_us) {
    if (word_done_) return;
    word_done_ = true;
    if (!word_has_content_) return;
    nextEvent(EventType::Word, t_us);
    word_has_content_ = false;
}

void Session::onDown(uint64_t now_abs) {
    if (key_down_) return;

    const uint64_t t = now_abs - start_abs_;

    if (have_release_) {
        const int64_t gap_us = static_cast<int64_t>(now_abs - last_release_abs_);
        const ElementClass gap_cls = classifier_.classifyGap(gap_us);

        // The idle timers normally emit these while the user waits. If loop()
        // was starved, make sure the character/word still appears before the
        // gap event that closes it.
        const int64_t char_thr = classifier_.thresholdUs(thresholds::kIntraChar);
        const int64_t word_thr = classifier_.thresholdUs(thresholds::kCharWord);
        if (gap_us >= char_thr) {
            finalizeChar(t);
            if (gap_us >= word_thr) emitWord(t);
        }

        emitGap(gap_us, gap_cls, t);
        if (isGraded(gap_cls)) stats_.addElement(gap_cls, gap_us);
    }

    nextEvent(EventType::Down, t);
    key_down_ = true;
    down_abs_ = now_abs;
}

void Session::onUp(uint64_t now_abs) {
    if (!key_down_) return;

    const uint64_t t = now_abs - start_abs_;
    const int64_t dur_us = static_cast<int64_t>(now_abs - down_abs_);
    const ElementClass cls = classifier_.classifyDown(dur_us);
    const Quality q = classifyQuality(cls, dur_us, unit_us_, strictness_);

    stats_.addElement(cls, dur_us);
    decoder_.add(cls == ElementClass::Dah ? Symbol::Dah : Symbol::Dit);

    Event& e = nextEvent(EventType::Up, t);
    e.dur_us = dur_us;
    e.dur_u = classifier_.toUnits(dur_us);
    e.cls = cls;
    e.quality = q;
    e.has_quality = true;

    key_down_ = false;
    last_release_abs_ = now_abs;
    have_release_ = true;
    char_done_ = false;
    word_done_ = false;
}

void Session::poll(uint64_t now_abs) {
    if (key_down_ || !have_release_) return;

    const uint64_t t = now_abs - start_abs_;
    const int64_t elapsed_us = static_cast<int64_t>(now_abs - last_release_abs_);

    if (!char_done_ && elapsed_us >= classifier_.thresholdUs(thresholds::kIntraChar)) {
        finalizeChar(t);
    }
    if (!word_done_ && elapsed_us >= classifier_.thresholdUs(thresholds::kCharWord)) {
        emitWord(t);
    }
}

size_t Session::eventsSince(uint32_t since, Event* out, size_t max) const {
    if (out == nullptr || max == 0 || count_ == 0) return 0;

    const uint32_t first = seq_ - count_ + 1;
    if (since + 1 < first) since = first - 1;

    size_t n = 0;
    for (uint32_t s = since + 1; s <= seq_ && n < max; ++s) {
        out[n++] = ring_[s % kRingSize];
    }
    return n;
}

}  // namespace cw
