// Wake on measurement's DMM activity (include/openosc/measurement/dmm/activity.hpp, GitHub #169, #460).
// The readings are built from the board's own range tables, so the same tests run for both models.
#include "openosc/application/measurement_wake.hpp"
#include "openosc/measurement/dmm/activity.hpp"
#include <cstdio>
#include <cstring>
#include <unity.h>

using namespace openosc;
using namespace openosc::dmm;

void setUp() {}
void tearDown() {}

namespace {
uint32_t sequence = 0;

const RangeInfo &range(Function function, unsigned index) {
    unsigned count = 0;
    const RangeInfo *ranges = Ranges::list(function, count);
    TEST_ASSERT_NOT_NULL(ranges);
    TEST_ASSERT_LESS_THAN_UINT(count, index);
    return ranges[index];
}
unsigned rangeCount(Function function) {
    unsigned count = 0;
    Ranges::list(function, count);
    return count;
}
Result packet(Kind kind, Quantity quantity, const char *unit, unsigned decimals) {
    Result result;
    result.kind = kind;
    result.sequence = ++sequence;
    result.decimals = uint8_t(decimals);
    result.primary.quantity = quantity;
    std::strncpy(result.unit, unit, sizeof result.unit - 1);
    return result;
}
// A value of `fraction` of the full scale of resistance range `index`, as that range shows it.
Result ohms(unsigned index, double fraction) {
    const RangeInfo &r = range(Function::Resistance, index);
    Result result = packet(Kind::Resistance, Quantity::Resistance, r.unit, r.decimals);
    result.primary.status = DataStatus::Ok;
    result.primary.si = r.maximumSi * fraction;
    std::snprintf(result.mainText, sizeof result.mainText, "%.*f", int(r.decimals), fraction * 100);
    return result;
}
Result ohmsOverload(unsigned index) {
    const RangeInfo &r = range(Function::Resistance, index);
    Result result = packet(Kind::Resistance, Quantity::Resistance, r.unit, r.decimals);
    result.primary.status = DataStatus::Overload;
    std::strcpy(result.mainText, "0L");
    return result;
}
Result capacitance(unsigned index, double fraction) {
    const RangeInfo &r = range(Function::Capacitance, index);
    Result result = packet(Kind::Capacitance, Quantity::Capacitance, r.unit, r.decimals);
    result.primary.status = DataStatus::Ok;
    result.primary.si = r.maximumSi * fraction;
    std::snprintf(result.mainText, sizeof result.mainText, "%.*f", int(r.decimals), fraction * 100);
    return result;
}
Result rangeless(Kind kind, bool overload) {
    Result result = packet(kind, kind == Kind::Continuity ? Quantity::Resistance : Quantity::Voltage,
                           kind == Kind::Continuity ? "Ohm" : "V", kind == Kind::Continuity ? 1 : 3);
    result.primary.status = overload ? DataStatus::Overload : DataStatus::Ok;
    result.primary.si = overload ? 0 : kind == Kind::Continuity ? 12.3 : 0.612;
    std::strcpy(result.mainText, overload ? "0L" : kind == Kind::Continuity ? "12.3" : "0.612");
    return result;
}
Kind rangedKind(Function function) {
    switch (function) {
    case Function::VoltageDc: case Function::CurrentDc: case Function::MillivoltsDc: case Function::MilliampsDc: return Kind::Dc;
    case Function::VoltageAc: case Function::CurrentAc: case Function::MillivoltsAc: case Function::MilliampsAc: return Kind::Ac;
    case Function::Resistance: return Kind::Resistance;
    case Function::Capacitance: return Kind::Capacitance;
    default: return Kind::Unknown;
    }
}
Result rangedValue(Function function, unsigned index, double si, DataStatus status = DataStatus::Ok) {
    const RangeInfo &r = range(function, index);
    Result result = packet(rangedKind(function), Functions::quantity(function), r.unit, r.decimals);
    result.primary.status = status;
    result.primary.si = status == DataStatus::Ok ? si : 0;
    if (status == DataStatus::Overload) std::strcpy(result.mainText, "0L");
    return result;
}
Result microampValue(Kind kind, double si) {
    Result result = packet(kind, Quantity::Current, "uA", 3);
    result.primary.status = DataStatus::Ok;
    result.primary.si = si;
    return result;
}
Result rangelessValue(Kind kind, double si) {
    Result result = rangeless(kind, false);
    result.primary.si = si;
    if (kind == Kind::Continuity) std::snprintf(result.mainText, sizeof result.mainText, "%.1f", si);
    else std::snprintf(result.mainText, sizeof result.mainText, "%.3f", si);
    return result;
}
}

// Probes open in Ohm (OL), then on a resistor: the issue's report.
void test_resistor_after_ol_counts() {
    ActivityDetector detector;
    const unsigned top = rangeCount(Function::Resistance) - 2; // ZT703S: not its 25 MOhm OL alias range.
    TEST_ASSERT_FALSE(detector.observe(ohmsOverload(top), true)); // The baseline.
    TEST_ASSERT_TRUE(detector.armed());
    TEST_ASSERT_FALSE(detector.observe(ohmsOverload(top), true));
    TEST_ASSERT_TRUE(detector.observe(ohms(0, 0.04), true)); // 10 Ohm of 250 (ZT703S).
}

// Open probes: OL in one range, or the controller hunting its range on OL packets, never counts.
void test_open_probes_stay_quiet() {
    ActivityDetector detector;
    const unsigned count = rangeCount(Function::Resistance);
    for (unsigned pass = 0; pass < 3; ++pass)
        for (unsigned index = 0; index + 1 < count; ++index) TEST_ASSERT_FALSE(detector.observe(ohmsOverload(index), true));
}

// A reading near the top of its range that flickers to OL is not activity: OL stands for the full scale.
void test_flicker_to_ol_at_the_top_of_a_range_does_not_count() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(ohms(1, 0.96), true));
    for (unsigned pass = 0; pass < 3; ++pass) {
        TEST_ASSERT_FALSE(detector.observe(ohmsOverload(1), true));
        TEST_ASSERT_FALSE(detector.observe(ohms(1, 0.95), true));
    }
}

// Taking the probes off a resistor (a value, then OL) counts as moving the reading does.
void test_ol_after_a_low_reading_counts() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(ohms(0, 0.04), true));
    TEST_ASSERT_TRUE(detector.observe(ohmsOverload(0), true));
}

// A normal one-decade change must count even though the new range has a ten-times larger full scale.
void test_resistor_change_across_ranges_counts() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(ohms(0, 0.04), true));
    TEST_ASSERT_TRUE(detector.observe(ohms(1, 0.04), true)); // 10 Ohm to 100 Ohm (ZT703S).
    TEST_ASSERT_TRUE(detector.observe(ohms(0, 0.04), true)); // And back.
}

void test_small_move_over_a_range_boundary_does_not_count() {
    ActivityDetector detector;
    const double ratio = range(Function::Resistance, 0).maximumSi / range(Function::Resistance, 1).maximumSi;
    TEST_ASSERT_FALSE(detector.observe(ohms(0, 0.98), true));
    TEST_ASSERT_FALSE(detector.observe(ohms(1, 1.02 * ratio), true));
    TEST_ASSERT_FALSE(detector.observe(ohms(0, 0.98), true));
}

// A large resistor change must wake even when both values remain in the highest range.
void test_large_resistance_change_within_high_range_counts() {
    ActivityDetector detector;
    const unsigned index = rangeCount(Function::Resistance) - 1;
    const double full = range(Function::Resistance, index).maximumSi;
    TEST_ASSERT_FALSE(detector.observe(ohms(index, 10000000.0 / full), true)); // 10 MOhm.
    TEST_ASSERT_TRUE(detector.observe(ohms(index, 5000000.0 / full), true));   // 5 MOhm.
}

// Also compare numeric resistance when the packet's decimal layout has no range-table entry.
void test_resistance_change_with_unlisted_range_layout_counts() {
    ActivityDetector detector;
    const unsigned index = rangeCount(Function::Resistance) - 1;
    const double full = range(Function::Resistance, index).maximumSi;
    Result ten = ohms(index, 10000000.0 / full);
    Result five = ohms(index, 5000000.0 / full);
    ten.decimals = 2;
    five.decimals = 2;
    TEST_ASSERT_FALSE(detector.observe(ten, true));
    TEST_ASSERT_TRUE(detector.observe(five, true));
}

// A 0 -> 100 pF change is significant even on the first 9.999 nF range.
void test_capacitance_change_from_zero_wakes_within_range() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(capacitance(0, 0.0), true));
    TEST_ASSERT_TRUE(detector.observe(capacitance(0, 0.01), true)); // About 100 pF.
}

// A few least-significant counts around zero are noise, not activity.
void test_small_capacitance_noise_near_zero_is_ignored() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(capacitance(0, 0.0), true));
    TEST_ASSERT_FALSE(detector.observe(capacitance(0, 0.0003), true)); // About 3 pF, below the 5-count floor.
}

void test_capacitance_change_across_ranges_counts() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(capacitance(0, 0.10), true)); // About 1 nF.
    TEST_ASSERT_TRUE(detector.observe(capacitance(1, 0.10), true));  // About 10 nF.
}

// The DMM can show NoReading while a large capacitor charges; keep the old baseline until it settles.
void test_capacitance_no_reading_keeps_baseline() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(capacitance(0, 0.20), true));
    Result blank = packet(Kind::Capacitance, Quantity::Capacitance, "nF", 255);
    blank.primary.status = DataStatus::NoReading;
    TEST_ASSERT_FALSE(detector.observe(blank, true));
    TEST_ASSERT_TRUE(detector.armed());
    TEST_ASSERT_TRUE(detector.observe(capacitance(0, 0.45), true));
}

// Within a range, movement is relative to the displayed magnitude, not the range full scale.
void test_moves_within_a_range() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(ohms(2, 0.10), true));  // 2500 Ohm baseline.
    TEST_ASSERT_FALSE(detector.observe(ohms(2, 0.105), true)); // +5 %, below threshold.
    TEST_ASSERT_TRUE(detector.observe(ohms(2, 0.22), true));   // More than 10 % from the last baseline.
    TEST_ASSERT_FALSE(detector.observe(ohms(2, 0.225), true)); // +0.5 %, below threshold.
}

// Continuity and the diode have no range: OL to a value and back counts, a value after a value does not.
void test_continuity_and_diode() {
    for (const Kind kind : {Kind::Continuity, Kind::Diode}) {
        ActivityDetector detector;
        TEST_ASSERT_FALSE(detector.observe(rangeless(kind, true), true));
        TEST_ASSERT_FALSE(detector.observe(rangeless(kind, true), true));
        TEST_ASSERT_TRUE(detector.observe(rangeless(kind, false), true));
        TEST_ASSERT_FALSE(detector.observe(rangeless(kind, false), true));
        TEST_ASSERT_TRUE(detector.observe(rangeless(kind, true), true));
    }
}

// Numeric changes in continuity and diode modes count, while sub-five-count noise does not.
void test_continuity_and_diode_numeric_changes_count() {
    {
        ActivityDetector detector;
        const Result zero = rangelessValue(Kind::Continuity, 0.0);
        TEST_ASSERT_FALSE(detector.observe(zero, true));
        TEST_ASSERT_FALSE(detector.observe(rangelessValue(Kind::Continuity, 0.2), true));
        TEST_ASSERT_TRUE(detector.observe(rangelessValue(Kind::Continuity, 20.0), true));
        TEST_ASSERT_TRUE(detector.observe(zero, true));
    }
    {
        ActivityDetector detector;
        const Result forward = rangelessValue(Kind::Diode, 0.243);
        TEST_ASSERT_FALSE(detector.observe(forward, true));
        TEST_ASSERT_FALSE(detector.observe(rangelessValue(Kind::Diode, 0.244), true));
        TEST_ASSERT_TRUE(detector.observe(rangelessValue(Kind::Diode, 0.0), true));
        TEST_ASSERT_TRUE(detector.observe(forward, true));
    }
}

// Exactly ten percent must count in either direction; less than ten percent must not.
void test_capacitance_threshold_is_symmetric() {
    for (const unsigned index : {0U, 5U}) { // 9.999 nF and 999.9 uF ranges.
        const double base = index == 0 ? 100e-12 : 100e-6;
        {
            ActivityDetector detector;
            TEST_ASSERT_FALSE(detector.observe(rangedValue(Function::Capacitance, index, base), true));
            TEST_ASSERT_FALSE(detector.observe(rangedValue(Function::Capacitance, index, base * 1.09), true));
            TEST_ASSERT_TRUE(detector.observe(rangedValue(Function::Capacitance, index, base * 1.10), true));
        }
        {
            ActivityDetector detector;
            TEST_ASSERT_FALSE(detector.observe(rangedValue(Function::Capacitance, index, base), true));
            TEST_ASSERT_TRUE(detector.observe(rangedValue(Function::Capacitance, index, base * 0.90), true));
        }
    }
}

void test_voltage_and_ampere_threshold_is_symmetric() {
    for (const Function function : {Function::VoltageDc, Function::VoltageAc, Function::CurrentDc, Function::CurrentAc}) {
        {
            ActivityDetector detector;
            TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 1.0), true));
            TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 1.09), true));
            TEST_ASSERT_TRUE(detector.observe(rangedValue(function, 0, 1.10), true));
        }
        {
            ActivityDetector detector;
            TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 1.0), true));
            TEST_ASSERT_TRUE(detector.observe(rangedValue(function, 0, 0.90), true));
        }
    }
}

void test_milliamp_and_microamp_activity() {
    for (const Function function : {Function::MilliampsDc, Function::MilliampsAc}) {
        ActivityDetector detector;
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 10e-3), true));
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 10.9e-3), true));
        TEST_ASSERT_TRUE(detector.observe(rangedValue(function, 0, 11e-3), true));
    }
    for (const Kind kind : {Kind::Dc, Kind::Ac}) {
        ActivityDetector detector;
        TEST_ASSERT_FALSE(detector.observe(microampValue(kind, 100e-6), true));
        TEST_ASSERT_FALSE(detector.observe(microampValue(kind, 109e-6), true));
        TEST_ASSERT_TRUE(detector.observe(microampValue(kind, 110e-6), true));
    }
}

void test_voltage_and_current_overload_to_value_counts() {
    for (const Function function : {Function::VoltageDc, Function::VoltageAc, Function::CurrentDc,
                                    Function::CurrentAc, Function::MilliampsDc, Function::MilliampsAc}) {
        ActivityDetector detector;
        const RangeInfo &r = range(function, 0);
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 0, DataStatus::Overload), true));
        TEST_ASSERT_TRUE(detector.observe(rangedValue(function, 0, r.maximumSi * 0.04), true));
    }
}

void test_voltage_and_current_range_change_keeps_si_baseline() {
    for (const Function function : {Function::VoltageDc, Function::VoltageAc, Function::CurrentDc, Function::CurrentAc}) {
        ActivityDetector detector;
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 1.0), true));
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 1, 1.0), true)); // Same SI value, new range.
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 1, 1.09), true));
        TEST_ASSERT_TRUE(detector.observe(rangedValue(function, 1, 1.10), true));
    }
}

// Another function, a blank or an unusable reading is a new baseline, never activity.
void test_baseline_rules_stay() {
    ActivityDetector detector;
    TEST_ASSERT_FALSE(detector.observe(rangeless(Kind::Continuity, true), true));
    TEST_ASSERT_FALSE(detector.observe(ohms(0, 0.04), true)); // Another function.
    Result blank = packet(Kind::Resistance, Quantity::Resistance, "Ohm", 255);
    blank.primary.status = DataStatus::NoReading;
    TEST_ASSERT_FALSE(detector.observe(blank, true));
    TEST_ASSERT_FALSE(detector.armed());
    TEST_ASSERT_FALSE(detector.observe(ohms(1, 0.5), true));
    TEST_ASSERT_FALSE(detector.observe(ohmsOverload(1), false)); // Unusable: dropped.
    TEST_ASSERT_FALSE(detector.armed());
    TEST_ASSERT_FALSE(detector.observe(ohms(0, 0.04), true));
}

// The millivolt functions stay out, OL included.
void test_millivolts_stay_excluded() {
    for (const Function function : {Function::MillivoltsDc, Function::MillivoltsAc}) {
        ActivityDetector detector;
        const RangeInfo &r = range(function, 0);
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, 0, DataStatus::Overload), true));
        TEST_ASSERT_FALSE(detector.observe(rangedValue(function, 0, r.maximumSi * 0.01), true));
        TEST_ASSERT_FALSE(detector.armed());
    }
}

// Through MeasurementWake, as the controller polls it with OL now passed as usable.
void test_wake_from_ol_through_the_poll() {
    MeasurementWake wake;
    MeasurementWake::Pass pass;
    pass.wake = IdleSettings::Wake::Meter;
    pass.mode = MeasurementMode::Multimeter;
    pass.instrument = true;
    pass.usable = true;
    const Result open = ohmsOverload(rangeCount(Function::Resistance) - 2);
    pass.reading = &open;
    TEST_ASSERT_FALSE(wake.poll(pass));
    const Result shorted = ohms(0, 0.001);
    pass.reading = &shorted;
    TEST_ASSERT_TRUE(wake.poll(pass));
    TEST_ASSERT_FALSE(wake.poll(pass)); // The same packet again.
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_resistor_after_ol_counts);
    RUN_TEST(test_open_probes_stay_quiet);
    RUN_TEST(test_flicker_to_ol_at_the_top_of_a_range_does_not_count);
    RUN_TEST(test_ol_after_a_low_reading_counts);
    RUN_TEST(test_resistor_change_across_ranges_counts);
    RUN_TEST(test_small_move_over_a_range_boundary_does_not_count);
    RUN_TEST(test_large_resistance_change_within_high_range_counts);
    RUN_TEST(test_resistance_change_with_unlisted_range_layout_counts);
    RUN_TEST(test_capacitance_change_from_zero_wakes_within_range);
    RUN_TEST(test_small_capacitance_noise_near_zero_is_ignored);
    RUN_TEST(test_capacitance_threshold_is_symmetric);
    RUN_TEST(test_capacitance_change_across_ranges_counts);
    RUN_TEST(test_capacitance_no_reading_keeps_baseline);
    RUN_TEST(test_moves_within_a_range);
    RUN_TEST(test_continuity_and_diode);
    RUN_TEST(test_continuity_and_diode_numeric_changes_count);
    RUN_TEST(test_voltage_and_ampere_threshold_is_symmetric);
    RUN_TEST(test_milliamp_and_microamp_activity);
    RUN_TEST(test_voltage_and_current_overload_to_value_counts);
    RUN_TEST(test_voltage_and_current_range_change_keeps_si_baseline);
    RUN_TEST(test_baseline_rules_stay);
    RUN_TEST(test_millivolts_stay_excluded);
    RUN_TEST(test_wake_from_ol_through_the_poll);
    return UNITY_END();
}
