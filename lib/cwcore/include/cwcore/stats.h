#pragma once
// Running statistics (Welford), median-based speed estimate, and plain-language
// findings. Pure C++; no Arduino/ESP headers.

#include <stddef.h>
#include <stdint.h>
#include <cmath>
#include <string>
#include <vector>

#include "types.h"

namespace cw {

struct ClassStat {
    uint32_t n = 0;
    double mean_u = 0.0;
    double m2 = 0.0;
    double min_u = 0.0;
    double max_u = 0.0;

    void add(double u) {
        if (n == 0) {
            min_u = u;
            max_u = u;
        } else {
            if (u < min_u) min_u = u;
            if (u > max_u) max_u = u;
        }
        ++n;
        const double delta = u - mean_u;
        mean_u += delta / static_cast<double>(n);
        m2 += delta * (u - mean_u);
    }

    // Population standard deviation (Welford's M2 / n).
    double sd_u() const {
        return n > 0 ? std::sqrt(m2 / static_cast<double>(n)) : 0.0;
    }
};

struct Finding {
    std::string class_name;  // "dit", "dah", "intra", "char", "word", or "speed"
    std::string severity;    // "bad" or "ok"
    std::string message;
    double error = 0.0;      // sort key: larger = more important
};

class Stats {
public:
    // Recent-sample cap for the median speed estimate. Keeps memory bounded on
    // the ESP32 during long sessions; statistics themselves use Welford and
    // therefore cover the whole session.
    static constexpr size_t kSampleCap = 1024;

    Stats() { reset(); }

    void reset();

    void setTarget(uint32_t wpm, uint32_t unit_us) {
        wpm_target_ = wpm;
        unit_us_ = unit_us ? unit_us : 1;
    }

    uint32_t wpmTarget() const { return wpm_target_; }
    uint32_t unitUs() const { return unit_us_; }

    // Add a measured duration (microseconds) for a graded class.
    void addElement(ElementClass cls, int64_t dur_us);

    // Count a finalized character (known or unknown).
    void noteChar(bool known);

    const ClassStat& stat(ElementClass c) const { return classes_[classIndex(c)]; }

    uint32_t charsTotal() const { return chars_total_; }
    uint32_t charsUnknown() const { return chars_unknown_; }

    // Median dit duration in ms; falls back to median dah / 3 with < 3 dits.
    double unitMsMeasured() const;
    double wpmEffective() const;

    // Up to five findings, sorted by severity (bad first) then error size.
    std::vector<Finding> findings(Strictness s) const;

private:
    struct SampleRing {
        std::vector<double> data;
        size_t head = 0;
        size_t count = 0;

        explicit SampleRing(size_t cap = Stats::kSampleCap) : data(cap) {}

        void add(double x) {
            if (data.empty()) return;
            if (count < data.size()) {
                data[count] = x;
                ++count;
            } else {
                data[head] = x;
                head = (head + 1) % data.size();
            }
        }

        void clear() {
            head = 0;
            count = 0;
        }

        std::vector<double> values() const {
            std::vector<double> v;
            v.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                v.push_back(data[(head + i) % data.size()]);
            }
            return v;
        }
    };

    static double median(std::vector<double> v);

    ClassStat classes_[static_cast<int>(ElementClass::Count)];
    uint32_t wpm_target_ = 8;
    uint32_t unit_us_ = 150000;
    uint32_t chars_total_ = 0;
    uint32_t chars_unknown_ = 0;
    SampleRing dit_ms_;
    SampleRing dah_ms_;
};

}  // namespace cw