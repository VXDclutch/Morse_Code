#include "cwcore/decoder.h"

#include <string.h>

namespace cw {

namespace {

struct Entry {
    char ch;
    const char* pattern;
};

// ITU patterns: A-Z, 0-9, . , ? / = + - ' ! ( ) : ; " @ &
const Entry kTable[] = {
    {'A', ".-"},     {'B', "-..."},   {'C', "-.-."},   {'D', "-.."},
    {'E', "."},      {'F', "..-."},   {'G', "--."},    {'H', "...."},
    {'I', ".."},     {'J', ".---"},   {'K', "-.-"},    {'L', ".-.."},
    {'M', "--"},     {'N', "-."},     {'O', "---"},    {'P', ".--."},
    {'Q', "--.-"},   {'R', ".-."},    {'S', "..."},    {'T', "-"},
    {'U', "..-"},    {'V', "...-"},   {'W', ".--"},    {'X', "-..-"},
    {'Y', "-.--"},   {'Z', "--.."},   {'0', "-----"},  {'1', ".----"},
    {'2', "..---"},  {'3', "...--"},  {'4', "....-"},  {'5', "....."},
    {'6', "-...."},  {'7', "--..."},  {'8', "---.."},  {'9', "----."},
    {'.', ".-.-.-"}, {',', "--..--"}, {'?', "..--.."}, {'/', "-..-."},
    {'=', "-...-"},  {'+', ".-.-."},  {'-', "-....-"}, {'\'', ".----."},
    {'!', "-.-.--"}, {'(', "-.--."},  {')', "-.--.-"}, {':', "---..."},
    {';', "-.-.-."}, {'"', ".-..-."}, {'@', ".--.-."}, {'&', ".-..."},
};

constexpr size_t kTableSize = sizeof(kTable) / sizeof(kTable[0]);

bool equals(const char* a, const char* b) { return strcmp(a, b) == 0; }

}  // namespace

Decoder::Decoder() { reset(); }

void Decoder::reset() {
    size_ = 0;
    overflow_ = false;
    raw_[0] = '\0';
}

void Decoder::add(Symbol s) {
    if (size_ < kRawCapacity) {
        symbols_[size_] = s;
        raw_[size_++] = (s == Symbol::Dit) ? '.' : '-';
        raw_[size_] = '\0';
    } else {
        overflow_ = true;
    }
}

const char* Decoder::patternForSymbols() const {
    for (size_t i = 0; i < kTableSize; ++i) {
        if (equals(raw_, kTable[i].pattern)) return kTable[i].pattern;
    }
    return nullptr;
}

DecodedChar Decoder::finalize() {
    DecodedChar out;
    if (raw_[0] != '\0') {
        strncpy(out.raw, raw_, sizeof(out.raw) - 1);
        out.raw[sizeof(out.raw) - 1] = '\0';
    }
    out.text = '?';
    out.known = false;

    if (!overflow_ && size_ > 0 && size_ <= kMaxSymbols) {
        const char* pat = patternForSymbols();
        if (pat != nullptr) {
            for (size_t i = 0; i < kTableSize; ++i) {
                if (equals(pat, kTable[i].pattern)) {
                    out.text = kTable[i].ch;
                    out.known = true;
                    break;
                }
            }
        }
    }

    reset();
    return out;
}

const char* Decoder::patternFor(char ch) {
    for (size_t i = 0; i < kTableSize; ++i) {
        if (kTable[i].ch == ch) return kTable[i].pattern;
    }
    return nullptr;
}

}  // namespace cw