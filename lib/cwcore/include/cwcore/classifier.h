#pragma once
// Fixed-threshold classification, expressed in units of the target unit time.
//
// The classifier is deliberately fixed-speed: durations are always compared
// with the *target* unit (1200/WPM ms), never with an adaptive estimate.

#include <stdint.h>

#include "types.h"

namespace cw {

// Boundaries in units. These are the values from the README (section 7.2).
namespace thresholds {
constexpr double kDitDah = 2.0;      // key-down: <2u dit, >=2u dah
constexpr double kIntraChar = 2.0;   // key-up: <2u intra
constexpr double kCharWord = 5.0;    // key-up: >=2u char, >=5u word
constexpr double kWordPause = 15.0;  // key-up: >=5u word, >=15u pause
}  // namespace thresholds

class Classifier {
public:
    explicit Classifier(uint32_t unit_us = 150000);

    void setUnit(uint32_t unit_us);
    uint32_t unitUs() const { return unit_us_; }

    // Convert a duration in microseconds to units (double, for display).
    double toUnits(int64_t dur_us) const;

    // Key-down duration: <2u is a dit, >=2u is a dah.
    ElementClass classifyDown(int64_t dur_us) const;

    // Key-up duration: <2u intra, [2,5) char, [5,15) word, >=15 pause.
    ElementClass classifyGap(int64_t dur_us) const;

    // Threshold in integer microseconds, rounded to the nearest us.
    int64_t thresholdUs(double units) const;

    int64_t ditDahUs() const { return thresholdUs(thresholds::kDitDah); }
    int64_t charWordUs() const { return thresholdUs(thresholds::kCharWord); }
    int64_t wordPauseUs() const { return thresholdUs(thresholds::kWordPause); }

private:
    uint32_t unit_us_;
};

}  // namespace cw