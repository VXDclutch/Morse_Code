#pragma once
// Shared types for the pure-C++ Morse core.
//
// This library must not include Arduino or ESP headers so it can be compiled
// and unit-tested on the host with `pio test -e native`.

#include <stdint.h>

namespace cw {

// Two quality profiles, selected by the user.
enum class Strictness { Normal = 0, Strict = 1 };

// Every measurable interval. Pause is emitted as an event but excluded from
// statistics and is not quality-rated.
enum class ElementClass {
    Dit = 0,
    Dah = 1,
    Intra = 2,
    Char = 3,
    Word = 4,
    Pause = 5,
    Count = 6
};

enum class Quality { Good = 0, Ok = 1, Bad = 2 };

inline const char* elementName(ElementClass c) {
    switch (c) {
        case ElementClass::Dit:   return "dit";
        case ElementClass::Dah:   return "dah";
        case ElementClass::Intra: return "intra";
        case ElementClass::Char:  return "char";
        case ElementClass::Word:  return "word";
        case ElementClass::Pause: return "pause";
        default:                  return "?";
    }
}

inline const char* qualityName(Quality q) {
    switch (q) {
        case Quality::Good: return "good";
        case Quality::Ok:   return "ok";
        case Quality::Bad:  return "bad";
    }
    return "?";
}

// True for the five classes that feed statistics and quality bands.
inline bool isGraded(ElementClass c) {
    return c != ElementClass::Pause && c != ElementClass::Count;
}

inline int classIndex(ElementClass c) { return static_cast<int>(c); }

}  // namespace cw