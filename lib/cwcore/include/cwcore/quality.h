#pragma once
// Good/ok/bad quality bands for each element class and strictness profile.
//
// Bands are configuration data (in units of the target unit time), not logic.
// The two profiles are the README defaults (section 7.5).

#include <stdint.h>

#include "types.h"

namespace cw {

struct Band {
    double good_lo;
    double good_hi;
    double ok_lo;
    double ok_hi;
};

// Returns the band for a graded class. Pause has no band (all zeros).
Band bandFor(ElementClass cls, Strictness s);

// Integer microsecond edges, precomputed for a given target unit.
struct QualityEdges {
    int64_t good_lo_us = 0;
    int64_t good_hi_us = 0;
    int64_t ok_lo_us = 0;
    int64_t ok_hi_us = 0;
};

QualityEdges qualityEdges(ElementClass cls, Strictness s, uint32_t unit_us);

// Classify a duration in microseconds. Pause is not quality-rated and is
// never passed here.
inline Quality classifyQuality(ElementClass cls, int64_t dur_us,
                               uint32_t unit_us, Strictness s) {
    const QualityEdges e = qualityEdges(cls, s, unit_us);
    if (dur_us >= e.good_lo_us && dur_us <= e.good_hi_us) return Quality::Good;
    if (dur_us >= e.ok_lo_us && dur_us <= e.ok_hi_us) return Quality::Ok;
    return Quality::Bad;
}

// Convenience for callers that already have a duration in units.
inline Quality classifyQualityUnits(ElementClass cls, double dur_u, Strictness s) {
    const Band b = bandFor(cls, s);
    if (dur_u >= b.good_lo && dur_u <= b.good_hi) return Quality::Good;
    if (dur_u >= b.ok_lo && dur_u <= b.ok_hi) return Quality::Ok;
    return Quality::Bad;
}

}  // namespace cw