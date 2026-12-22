#include <unity.h>

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <cwcore/classifier.h>
#include <cwcore/decoder.h>
#include <cwcore/quality.h>
#include <cwcore/session.h>
#include <cwcore/stats.h>

using namespace cw;

void setUp(void) {}
void tearDown(void) {}

namespace {

constexpr uint32_t kUnit8 = 150000;

void feedPattern(Session& s, const char* pattern, uint64_t& t) {
    const size_t len = std::strlen(pattern);
    for (size_t i = 0; i < len; ++i) {
        s.onDown(t);
        t += (pattern[i] == '.') ? kUnit8 : 3 * kUnit8;
        s.onUp(t);
        if (i + 1 < len) {
            t += kUnit8;  // intra-character gap
            s.poll(t);
        }
    }
}

std::string decodedText(const Session& s) {
    Event events[Session::kRingSize];
    const size_t n = s.eventsSince(0, events, Session::kRingSize);
    std::string out;
    for (size_t i = 0; i < n; ++i) {
        if (events[i].type == EventType::Char) out.push_back(events[i].ch);
        if (events[i].type == EventType::Word) out.push_back(' ');
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// PARIS at 8 WPM, ideal timings.
// ---------------------------------------------------------------------------
static void test_paris_at_8wpm_decodes_and_is_all_good(void) {
    Session s;
    s.reset(8, Strictness::Normal, 0);

    uint64_t t = 0;
    const char* word = "PARIS";
    for (size_t i = 0; i < 5; ++i) {
        char pat[2] = {word[i], '\0'};
        const char* p = Decoder::patternFor(word[i]);
        TEST_ASSERT_NOT_NULL(p);
        (void)pat;
        feedPattern(s, p, t);

        if (i + 1 < 5) {
            t += 3 * kUnit8;  // character gap
            s.poll(t);
        } else {
            t += 2 * kUnit8;  // reach the 2u char threshold
            s.poll(t);
            t += 3 * kUnit8;  // reach the 5u word threshold
            s.poll(t);
            t += 2 * kUnit8;  // reach a full 7u word gap
            s.onDown(t);      // closes the word gap for statistics
        }
    }

    TEST_ASSERT_EQUAL_STRING("PARIS ", decodedText(s).c_str());

    Event events[Session::kRingSize];
    const size_t n = s.eventsSince(0, events, Session::kRingSize);
    TEST_ASSERT_TRUE(n > 0);
    for (size_t i = 0; i < n; ++i) {
        if (events[i].type == EventType::Up || events[i].type == EventType::Gap) {
            if (events[i].cls != ElementClass::Pause) {
                TEST_ASSERT_EQUAL_STRING("good", qualityName(events[i].quality));
            }
        }
    }

    TEST_ASSERT_FLOAT_WITHIN(0.01, 1.0, s.stats().stat(ElementClass::Dit).mean_u);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 3.0, s.stats().stat(ElementClass::Dah).mean_u);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 1.0, s.stats().stat(ElementClass::Intra).mean_u);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 3.0, s.stats().stat(ElementClass::Char).mean_u);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 7.0, s.stats().stat(ElementClass::Word).mean_u);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 150.0, s.stats().unitMsMeasured());
    TEST_ASSERT_FLOAT_WITHIN(0.01, 8.0, s.stats().wpmEffective());
    TEST_ASSERT_EQUAL_UINT32(5, s.stats().charsTotal());
    TEST_ASSERT_EQUAL_UINT32(0, s.stats().charsUnknown());
}

// ---------------------------------------------------------------------------
// Classification boundaries at 8 WPM.
// ---------------------------------------------------------------------------
static void test_classification_boundaries_at_8wpm(void) {
    Classifier c(kUnit8);

    TEST_ASSERT_TRUE(c.classifyDown(299900) == ElementClass::Dit);
    TEST_ASSERT_TRUE(c.classifyDown(300000) == ElementClass::Dah);

    TEST_ASSERT_TRUE(c.classifyGap(299900) == ElementClass::Intra);
    TEST_ASSERT_TRUE(c.classifyGap(300000) == ElementClass::Char);
    TEST_ASSERT_TRUE(c.classifyGap(749900) == ElementClass::Char);
    TEST_ASSERT_TRUE(c.classifyGap(750000) == ElementClass::Word);
    TEST_ASSERT_TRUE(c.classifyGap(2249900) == ElementClass::Word);
    TEST_ASSERT_TRUE(c.classifyGap(2250000) == ElementClass::Pause);
}

// ---------------------------------------------------------------------------
// Quality bands: every edge, both profiles.
// ---------------------------------------------------------------------------
static void test_quality_band_edges_both_profiles(void) {
    const ElementClass classes[] = {ElementClass::Dit, ElementClass::Dah,
                                    ElementClass::Intra, ElementClass::Char,
                                    ElementClass::Word};
    const Strictness profiles[] = {Strictness::Normal, Strictness::Strict};

    for (Strictness s : profiles) {
        for (ElementClass cls : classes) {
            const Band b = bandFor(cls, s);
            const double eps = 0.001;

            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.good_lo, s) == Quality::Good);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.good_hi, s) == Quality::Good);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.good_lo - eps, s) == Quality::Ok);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.good_hi + eps, s) == Quality::Ok);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.ok_lo, s) == Quality::Ok);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.ok_hi, s) == Quality::Ok);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.ok_lo - eps, s) == Quality::Bad);
            TEST_ASSERT_TRUE(classifyQualityUnits(cls, b.ok_hi + eps, s) == Quality::Bad);
        }
    }

    // Integer-microsecond path, including a value just inside and outside the
    // normal dit good band (0.7u to 1.4u).
    TEST_ASSERT_TRUE(classifyQuality(ElementClass::Dit, 105000, kUnit8,
                                     Strictness::Normal) == Quality::Good);
    TEST_ASSERT_TRUE(classifyQuality(ElementClass::Dit, 104000, kUnit8,
                                     Strictness::Normal) == Quality::Ok);
    TEST_ASSERT_TRUE(classifyQuality(ElementClass::Dit, 74000, kUnit8,
                                     Strictness::Normal) == Quality::Bad);
}

// ---------------------------------------------------------------------------
// Statistics and findings.
// ---------------------------------------------------------------------------
static void test_stats_mean_sd_and_speed_estimate(void) {
    Stats st;
    st.setTarget(8, kUnit8);

    st.addElement(ElementClass::Dit, 150000);  // 1u
    st.addElement(ElementClass::Dit, 300000);  // 2u
    st.addElement(ElementClass::Dit, 450000);  // 3u

    TEST_ASSERT_EQUAL_UINT32(3, st.stat(ElementClass::Dit).n);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 2.0, st.stat(ElementClass::Dit).mean_u);
    TEST_ASSERT_FLOAT_WITHIN(0.001, std::sqrt(2.0 / 3.0),
                             st.stat(ElementClass::Dit).sd_u());
    TEST_ASSERT_FLOAT_WITHIN(0.001, 1.0, st.stat(ElementClass::Dit).min_u);
    TEST_ASSERT_FLOAT_WITHIN(0.001, 3.0, st.stat(ElementClass::Dit).max_u);

    Stats speed;
    speed.setTarget(8, kUnit8);
    speed.addElement(ElementClass::Dit, 150000);
    speed.addElement(ElementClass::Dit, 150000);
    speed.addElement(ElementClass::Dit, 150000);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 150.0, speed.unitMsMeasured());
    TEST_ASSERT_FLOAT_WITHIN(0.01, 8.0, speed.wpmEffective());

    Stats fallback;
    fallback.setTarget(8, kUnit8);
    fallback.addElement(ElementClass::Dah, 450000);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 150.0, fallback.unitMsMeasured());
    TEST_ASSERT_FLOAT_WITHIN(0.01, 8.0, fallback.wpmEffective());
}

static void test_stats_running_letters_finding(void) {
    Stats st;
    st.setTarget(8, kUnit8);
    for (int i = 0; i < 5; ++i) {
        st.addElement(ElementClass::Char, static_cast<int64_t>(1.8 * kUnit8));
    }

    const std::vector<Finding> f = st.findings(Strictness::Normal);
    TEST_ASSERT_TRUE(!f.empty());
    TEST_ASSERT_EQUAL_STRING("char", f[0].class_name.c_str());
    TEST_ASSERT_EQUAL_STRING("bad", f[0].severity.c_str());
    TEST_ASSERT_TRUE(f[0].message.find("running letters together") != std::string::npos);
}

static void test_stats_ideal_series_has_no_findings(void) {
    Stats st;
    st.setTarget(8, kUnit8);
    for (int i = 0; i < 6; ++i) {
        st.addElement(ElementClass::Dit, kUnit8);
        st.addElement(ElementClass::Dah, 3 * kUnit8);
        st.addElement(ElementClass::Intra, kUnit8);
        st.addElement(ElementClass::Char, 3 * kUnit8);
        st.addElement(ElementClass::Word, 7 * kUnit8);
    }
    TEST_ASSERT_TRUE(st.findings(Strictness::Normal).empty());
}

// ---------------------------------------------------------------------------
// Decoder table.
// ---------------------------------------------------------------------------
static void test_decoder_every_entry_round_trips(void) {
    const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,?/=+-'!():;\"@&";
    for (const char* p = chars; *p; ++p) {
        const char* pattern = Decoder::patternFor(*p);
        TEST_ASSERT_NOT_NULL(pattern);

        Decoder d;
        for (const char* q = pattern; *q; ++q) {
            d.add(*q == '.' ? Symbol::Dit : Symbol::Dah);
        }
        const DecodedChar out = d.finalize();
        TEST_ASSERT_TRUE(out.known);
        TEST_ASSERT_EQUAL_CHAR(*p, out.text);
        TEST_ASSERT_EQUAL_STRING(pattern, out.raw);
    }
}

static void test_decoder_unknown_and_overlong(void) {
    Decoder unknown;
    for (int i = 0; i < 8; ++i) unknown.add(Symbol::Dit);
    DecodedChar out = unknown.finalize();
    TEST_ASSERT_FALSE(out.known);
    TEST_ASSERT_EQUAL_CHAR('?', out.text);
    TEST_ASSERT_EQUAL_STRING("........", out.raw);

    Decoder overlong;
    for (int i = 0; i < 9; ++i) overlong.add(Symbol::Dit);
    out = overlong.finalize();
    TEST_ASSERT_FALSE(out.known);
    TEST_ASSERT_EQUAL_CHAR('?', out.text);
    TEST_ASSERT_EQUAL_STRING(".........", out.raw);

    Decoder empty;
    out = empty.finalize();
    TEST_ASSERT_FALSE(out.known);
    TEST_ASSERT_EQUAL_CHAR('?', out.text);
    TEST_ASSERT_EQUAL_STRING("", out.raw);
}

// ---------------------------------------------------------------------------
// Speed change scales every threshold.
// ---------------------------------------------------------------------------
static void test_speed_change_scales_thresholds(void) {
    Classifier c(120000);  // 10 WPM
    TEST_ASSERT_EQUAL_UINT32(120000, c.unitUs());
    TEST_ASSERT_EQUAL_INT64(240000, c.ditDahUs());
    TEST_ASSERT_EQUAL_INT64(600000, c.charWordUs());
    TEST_ASSERT_EQUAL_INT64(1800000, c.wordPauseUs());

    TEST_ASSERT_TRUE(c.classifyDown(239900) == ElementClass::Dit);
    TEST_ASSERT_TRUE(c.classifyDown(240000) == ElementClass::Dah);
    TEST_ASSERT_TRUE(c.classifyGap(239900) == ElementClass::Intra);
    TEST_ASSERT_TRUE(c.classifyGap(240000) == ElementClass::Char);
    TEST_ASSERT_TRUE(c.classifyGap(599900) == ElementClass::Char);
    TEST_ASSERT_TRUE(c.classifyGap(600000) == ElementClass::Word);
}

// ---------------------------------------------------------------------------
// Session event order and idle timers.
// ---------------------------------------------------------------------------
static void test_session_gap_then_down_and_idle_char(void) {
    Session s;
    s.reset(8, Strictness::Normal, 1000000);

    s.onDown(1000000);   // t=0
    s.onUp(1150000);     // t=150ms, dit
    s.poll(1450000);     // t=450ms, 2u after release -> char E
    s.onDown(1750000);   // t=750ms, gap 600ms -> gap event then down

    Event e[Session::kRingSize];
    const size_t n = s.eventsSince(0, e, Session::kRingSize);
    TEST_ASSERT_EQUAL_UINT32(5, n);
    TEST_ASSERT_TRUE(e[0].type == EventType::Down);
    TEST_ASSERT_TRUE(e[1].type == EventType::Up);
    TEST_ASSERT_TRUE(e[2].type == EventType::Char);
    TEST_ASSERT_EQUAL_CHAR('E', e[2].ch);
    TEST_ASSERT_TRUE(e[3].type == EventType::Gap);
    TEST_ASSERT_TRUE(e[3].cls == ElementClass::Char);
    TEST_ASSERT_FLOAT_WITHIN(0.01, 4.0, e[3].dur_u);
    TEST_ASSERT_TRUE(e[4].type == EventType::Down);
}

static void test_session_word_event_and_pause(void) {
    Session s;
    s.reset(8, Strictness::Normal, 0);

    s.onDown(0);
    s.onUp(150000);       // E
    s.poll(900000);       // 750ms after release -> char then word
    s.onDown(2400000);    // 2250ms after release -> pause gap

    Event e[Session::kRingSize];
    const size_t n = s.eventsSince(0, e, Session::kRingSize);
    bool saw_char = false;
    bool saw_word = false;
    bool saw_pause = false;
    for (size_t i = 0; i < n; ++i) {
        if (e[i].type == EventType::Char) saw_char = true;
        if (e[i].type == EventType::Word) saw_word = true;
        if (e[i].type == EventType::Gap && e[i].cls == ElementClass::Pause) {
            saw_pause = true;
            TEST_ASSERT_FALSE(e[i].has_quality);
        }
    }
    TEST_ASSERT_TRUE(saw_char);
    TEST_ASSERT_TRUE(saw_word);
    TEST_ASSERT_TRUE(saw_pause);
    // A pause is deliberately excluded from statistics, and no ordinary word
    // gap was closed in this test.
    TEST_ASSERT_EQUAL_UINT32(0, s.stats().stat(ElementClass::Word).n);
    TEST_ASSERT_EQUAL_UINT32(0, s.stats().stat(ElementClass::Pause).n);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_paris_at_8wpm_decodes_and_is_all_good);
    RUN_TEST(test_classification_boundaries_at_8wpm);
    RUN_TEST(test_quality_band_edges_both_profiles);
    RUN_TEST(test_stats_mean_sd_and_speed_estimate);
    RUN_TEST(test_stats_running_letters_finding);
    RUN_TEST(test_stats_ideal_series_has_no_findings);
    RUN_TEST(test_decoder_every_entry_round_trips);
    RUN_TEST(test_decoder_unknown_and_overlong);
    RUN_TEST(test_speed_change_scales_thresholds);
    RUN_TEST(test_session_gap_then_down_and_idle_char);
    RUN_TEST(test_session_word_event_and_pause);
    return UNITY_END();
}
