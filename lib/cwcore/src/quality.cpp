#include "cwcore/quality.h"

#include <cmath>

namespace cw {

namespace {

// Indexed by ElementClass: Dit, Dah, Intra, Char, Word.
const Band kNormal[5] = {
    {0.7, 1.4, 0.5, 1.8},  // dit
    {2.5, 3.5, 2.0, 4.0},  // dah
    {0.7, 1.5, 0.5, 1.9},  // intra
    {2.5, 4.0, 2.0, 5.0},  // char
    {6.0, 9.0, 5.0, 12.0},  // word
};

const Band kStrict[5] = {
    {0.8, 1.25, 0.6, 1.5},  // dit
    {2.7, 3.3, 2.4, 3.6},   // dah
    {0.8, 1.3, 0.6, 1.6},   // intra
    {2.7, 3.5, 2.4, 4.0},   // char
    {6.5, 8.0, 5.5, 9.5},   // word
};

int64_t scale(double units, uint32_t unit_us) {
    return static_cast<int64_t>(std::llround(units * static_cast<double>(unit_us)));
}

}  // namespace

Band bandFor(ElementClass cls, Strictness s) {
    const int i = classIndex(cls);
    if (i < 0 || i >= 5) return Band{0.0, 0.0, 0.0, 0.0};
    return (s == Strictness::Strict) ? kStrict[i] : kNormal[i];
}

QualityEdges qualityEdges(ElementClass cls, Strictness s, uint32_t unit_us) {
    const Band b = bandFor(cls, s);
    const uint32_t u = unit_us ? unit_us : 1;
    QualityEdges e;
    e.good_lo_us = scale(b.good_lo, u);
    e.good_hi_us = scale(b.good_hi, u);
    e.ok_lo_us = scale(b.ok_lo, u);
    e.ok_hi_us = scale(b.ok_hi, u);
    return e;
}

}  // namespace cw