#include "cwcore/classifier.h"

#include <cmath>

namespace cw {

Classifier::Classifier(uint32_t unit_us) : unit_us_(unit_us ? unit_us : 1) {}

void Classifier::setUnit(uint32_t unit_us) { unit_us_ = unit_us ? unit_us : 1; }

double Classifier::toUnits(int64_t dur_us) const {
    return static_cast<double>(dur_us) / static_cast<double>(unit_us_);
}

ElementClass Classifier::classifyDown(int64_t dur_us) const {
    return dur_us >= thresholdUs(thresholds::kDitDah) ? ElementClass::Dah
                                                      : ElementClass::Dit;
}

ElementClass Classifier::classifyGap(int64_t dur_us) const {
    if (dur_us >= thresholdUs(thresholds::kWordPause)) return ElementClass::Pause;
    if (dur_us >= thresholdUs(thresholds::kCharWord)) return ElementClass::Word;
    if (dur_us >= thresholdUs(thresholds::kIntraChar)) return ElementClass::Char;
    return ElementClass::Intra;
}

int64_t Classifier::thresholdUs(double units) const {
    return static_cast<int64_t>(std::llround(units * static_cast<double>(unit_us_)));
}

}  // namespace cw