#pragma once
// ITU Morse decoder: accumulated symbols -> character.
//
// Patterns longer than kMaxSymbols (8) are rejected as unknown. The caller
// finalizes a character when a character gap is detected (or when the idle
// timer fires); the decoder itself is stateless between calls except for the
// current symbol buffer.

#include <stddef.h>
#include <stdint.h>

#include "types.h"

namespace cw {

enum class Symbol { Dit = 0, Dah = 1 };

struct DecodedChar {
    char text = '?';          // decoded character, '?' when unknown
    bool known = false;
    char raw[16] = {0};       // raw symbols, e.g. ".-" (null-terminated)
};

class Decoder {
public:
    static constexpr size_t kMaxSymbols = 8;
    // Room for an over-long pattern so the UI can show what was sent.
    static constexpr size_t kRawCapacity = 16;

    Decoder();

    void reset();

    void add(Symbol s);

    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    const char* raw() const { return raw_; }

    // Decode and clear the current pattern. Unknown/over-long -> '?' with
    // known=false; raw[] always contains the symbols that were sent.
    DecodedChar finalize();

    // Standard ITU pattern for a character, or nullptr if not in the table.
    static const char* patternFor(char ch);

private:
    const char* patternForSymbols() const;

    Symbol symbols_[kRawCapacity] = {};
    char raw_[kRawCapacity + 1] = {0};
    size_t size_ = 0;
    bool overflow_ = false;
};

}  // namespace cw