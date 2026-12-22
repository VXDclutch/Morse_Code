#include "cwcore/stats.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "cwcore/quality.h"

namespace cw {

namespace {

double idealUnits(ElementClass cls) {
    switch (cls) {
        case ElementClass::Dit:   return 1.0;
        case ElementClass::Dah:   return 3.0;
        case ElementClass::Intra: return 1.0;
        case ElementClass::Char:  return 3.0;
        case ElementClass::Word:  return 7.0;
        default:                  return 0.0;
    }
}

const char* pluralName(ElementClass cls) {
    switch (cls) {
        case ElementClass::Dit:   return "Dits";
        case ElementClass::Dah:   return "Dahs";
        case ElementClass::Intra: return "Element gaps";
        case ElementClass::Char:  return "Letter gaps";
        case ElementClass::Word:  return "Word gaps";
        default:                  return "Elements";
    }
}

std::string meanMessage(ElementClass cls, double mean, double target) {
    char buf[192];
    const char* name = pluralName(cls);
    if (cls == ElementClass::Dit) {
        if (mean < target) {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are releasing too quickly",
                          name, mean, target);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are holding the key too long",
                          name, mean, target);
        }
    } else if (cls == ElementClass::Dah) {
        if (mean < target) {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): dahs are too short",
                          name, mean, target);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): dahs are too long",
                          name, mean, target);
        }
    } else if (cls == ElementClass::Intra) {
        if (mean < target) {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are running elements together",
                          name, mean, target);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are leaving too much space inside letters",
                          name, mean, target);
        }
    } else if (cls == ElementClass::Char) {
        if (mean < target) {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are running letters together",
                          name, mean, target);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are pausing too long between letters",
                          name, mean, target);
        }
    } else {
        if (mean < target) {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are running words together",
                          name, mean, target);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "%s average %.1fu (target %.1fu): you are pausing too long between words",
                          name, mean, target);
        }
    }
    return std::string(buf);
}

std::string varianceMessage(ElementClass cls, double spread) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s vary a lot (spread %.1fu)",
                  pluralName(cls), spread);
    return std::string(buf);
}

int severityRank(const std::string& severity) {
    return severity == "bad" ? 0 : 1;
}

}  // namespace

void Stats::reset() {
    for (int i = 0; i < static_cast<int>(ElementClass::Count); ++i) {
        classes_[i] = ClassStat{};
    }
    chars_total_ = 0;
    chars_unknown_ = 0;
    dit_ms_.clear();
    dah_ms_.clear();
}

void Stats::addElement(ElementClass cls, int64_t dur_us) {
    if (!isGraded(cls)) return;
    const double u = static_cast<double>(dur_us) / static_cast<double>(unit_us_);
    classes_[classIndex(cls)].add(u);
    if (cls == ElementClass::Dit) {
        dit_ms_.add(static_cast<double>(dur_us) / 1000.0);
    } else if (cls == ElementClass::Dah) {
        dah_ms_.add(static_cast<double>(dur_us) / 1000.0);
    }
}

void Stats::noteChar(bool known) {
    ++chars_total_;
    if (!known) ++chars_unknown_;
}

double Stats::median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    if (n % 2 == 1) return v[n / 2];
    return (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

double Stats::unitMsMeasured() const {
    // Prefer the median dit, but only once there are enough dits to be
    // representative. Otherwise use a third of the median dah.
    if (dit_ms_.count >= 3) {
        return median(dit_ms_.values());
    }
    if (dah_ms_.count > 0) {
        return median(dah_ms_.values()) / 3.0;
    }
    return 0.0;
}

double Stats::wpmEffective() const {
    const double unit_ms = unitMsMeasured();
    return unit_ms > 0.0 ? 1200.0 / unit_ms : 0.0;
}

std::vector<Finding> Stats::findings(Strictness s) const {
    std::vector<Finding> out;

    for (int i = 0; i < static_cast<int>(ElementClass::Count); ++i) {
        const ElementClass cls = static_cast<ElementClass>(i);
        if (!isGraded(cls)) continue;
        const ClassStat& st = classes_[i];
        if (st.n < 5) continue;

        const Band band = bandFor(cls, s);
        const double target = idealUnits(cls);
        const double mean = st.mean_u;
        const bool outside_good = mean < band.good_lo || mean > band.good_hi;
        const bool outside_ok = mean < band.ok_lo || mean > band.ok_hi;

        if (outside_good) {
            Finding f;
            f.class_name = elementName(cls);
            f.severity = outside_ok ? "bad" : "ok";
            f.message = meanMessage(cls, mean, target);
            f.error = std::fabs(mean - target);
            out.push_back(f);
        }

        const double sd = st.sd_u();
        if (mean > 0.0 && sd / mean > 0.25) {
            Finding f;
            f.class_name = elementName(cls);
            f.severity = outside_ok ? "bad" : "ok";
            f.message = varianceMessage(cls, st.max_u - st.min_u);
            // The spread itself is the useful error size for an inconsistency
            // finding. Keep it comparable with the mean error findings.
            f.error = st.max_u - st.min_u;
            out.push_back(f);
        }
    }

    const double effective = wpmEffective();
    const double target_wpm = static_cast<double>(wpm_target_);
    if (effective > 0.0 && target_wpm > 0.0) {
        const double rel = std::fabs(effective - target_wpm) / target_wpm;
        if (rel > 0.15) {
            Finding f;
            f.class_name = "speed";
            f.severity = "bad";
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "Speed is %.1f WPM (target %.0f WPM): %s", effective,
                          target_wpm,
                          effective > target_wpm ? "slow down" : "speed up");
            f.message = buf;
            f.error = rel * target_wpm;
            out.push_back(f);
        }
    }

    std::stable_sort(out.begin(), out.end(), [](const Finding& a, const Finding& b) {
        const int sa = severityRank(a.severity);
        const int sb = severityRank(b.severity);
        if (sa != sb) return sa < sb;
        return a.error > b.error;
    });

    if (out.size() > 5) out.resize(5);
    return out;
}

}  // namespace cw
