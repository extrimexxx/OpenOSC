#pragma once
#include "openosc/measurement/dmm/function.hpp"
#include "openosc/measurement/dmm/ranges.hpp"
#include "openosc/measurement/dmm/resolution.hpp"
#include <cmath>
#include <cstdint>

namespace openosc::dmm {
// A DMM reading that moved enough to count as activity (GitHub #169, Settings > Power > Wake on
// measurement): a fresh reading at least Percent of its range's full scale (Ranges::current, the range
// the packet reports) from the reference, the last reading that counted or the baseline. The reference
// then moves to it, so a slow drift counts once each time it has gone that far, and quiet packets or a
// reading seen again (the same sequence) never count again.
// Between two numeric readings, the threshold is relative to the previous accepted reading (10 %),
// with a five-digit-quantum floor to reject display noise. The selected range's
// full scale must not hide a real change: e.g. 10 MOhm -> 5 MOhm on a 250 MOhm range, or 0 -> 100 pF
// on the 9.999 nF range. This applies within and across ranges. If either reading is OL, the larger
// full scale is retained: an OL flicker at the top of a range does not count,
// while probes put on a resistor after OL do (GitHub #460). OL after OL never counts (the controller
// hunts the range on its OL packets); the newest OL becomes the reference. A capacitance NoReading
// packet is a settling interval, not a new baseline: preserve the last value until the settled reading
// arrives. Continuity and the diode have no range table: OL/value transitions count, and numeric
// changes use the same relative threshold and displayed-resolution floor as the ranged functions.
// A new baseline, without activity: the first reading, another function, input or meter REL, and the
// first reading after anything not usable. Not usable (the baseline is dropped): a reading the caller
// marks so (stale, an unconfirmed selection, HOLD of either kind, a thermocouple), a no-value packet
// except capacitance NoReading while it settles, an OL whose range is not known, no range table (temperature), above its
// range, and the DC/AC millivolt functions, whose open inputs pick up static and mains (the issue's
// reports).
class ActivityDetector {
public:
    static constexpr unsigned Percent = 10;
    // True when `reading` is activity. `usable`: the caller's verdict on its freshness and display.
    bool observe(const Result &reading, bool usable) {
        // An unusable reading drops the baseline at once, even when its packet was seen before (the
        // last packet going stale, HOLD): that packet then stays seen, so it never reseeds or counts.
        if (!usable) { armed_ = false; seen_ = true; sequence_ = reading.sequence; return false; }
        if (seen_ && reading.sequence == sequence_) return false; // Each packet once.
        seen_ = true;
        sequence_ = reading.sequence;
        Point point;
        if (!measure(reading, point)) { armed_ = false; return false; }
        if (point.blank) {
            // A large capacitor may report NoReading for seconds while it settles. Keep the previous
            // capacitance reference, but never carry it across a function/input/REL change.
            if (armed_ && !(point.signature == reference_.signature)) armed_ = false;
            return false;
        }
        if (!armed_ || !(point.signature == reference_.signature)) {
            armed_ = true; reference_ = point;
            return false;
        }
        if (!moved(reference_, point)) {
            // A range change or an OL that did not count becomes the new reference. This avoids
            // comparing an OL endpoint against a reading from an obsolete range.
            if (point.open || point.range != reference_.range) reference_ = point;
            return false;
        }
        reference_ = point;
        return true;
    }
    void reset() { seen_ = armed_ = false; }
    bool armed() const { return armed_; } // A baseline is held (tests).

    static bool excluded(Function function) { return function == Function::MillivoltsDc || function == Function::MillivoltsAc; }

private:
    static constexpr uint8_t NoRange = 0xFF;
    struct Signature { // Compact: the controller keeps one detector (DTCM).
        uint8_t function = uint8_t(Function::Unknown);
        bool current = false, relative = false;
        bool operator==(const Signature &o) const {
            return function == o.function && current == o.current && relative == o.relative;
        }
    };
    struct Point {
        Signature signature;
        uint8_t range = NoRange; // Ranges::current's index; NoRange: continuity, the diode.
        bool open = false, blank = false; // OL; a capacitance NoReading while the range settles.
        double si = 0, fullSi = 0, quantum = 0; // SI value, range full scale, and one displayed count.
    };
    static bool rangeless(Function function) { return function == Function::Continuity || function == Function::Diode; }
    static bool moved(const Point &from, const Point &to) {
        if (from.open && to.open) return false;
        const Function function = Function(from.signature.function);
        if (rangeless(function)) {
            if (from.open || to.open) return from.open != to.open;
        } else if (from.open || to.open) {
            // OL is an endpoint at full scale: keep the larger-scale threshold to reject a flicker
            // near the top of the range, while a genuine OL-to-reading transition still wakes.
            const double full = from.fullSi > to.fullSi ? from.fullSi : to.fullSi;
            if (!(full > 0) || !std::isfinite(full)) return false;
            return std::fabs(to.si - from.si) >= full * Percent / 100;
        }
        const double delta = std::fabs(to.si - from.si);
        // The reference magnitude, not the selected range's full scale, sets the threshold; this
        // lets a meaningful change wake the display even on a very wide manual/AUTO range. The
        // quantum floor suppresses small fluctuations around zero (notably an open input in C mode).
        const double magnitude = std::fabs(from.si);
        const double quantum = from.quantum > to.quantum ? from.quantum : to.quantum;
        const double relativeThreshold = magnitude * Percent / 100;
        const double minimumThreshold = quantum * 5;
        const double threshold = relativeThreshold > minimumThreshold ? relativeThreshold : minimumThreshold;
        // The tolerance absorbs only floating-point representation error at an exact display threshold.
        return delta + quantum * 1e-6 >= threshold;
    }
    static bool measure(const Result &reading, Point &point) {
        const Function function = Functions::identify(reading);
        if (function == Function::Unknown || function == Function::Temperature || excluded(function)) return false;
        point.signature.function = uint8_t(function);
        point.signature.current = reading.currentInput;
        point.signature.relative = reading.peerRelative;
        point.open = reading.primary.status == DataStatus::Overload;
        point.blank = reading.primary.status == DataStatus::NoReading && function == Function::Capacitance;
        if (point.blank) return true;
        const bool value = reading.primary.valid() && std::isfinite(reading.primary.si);
        if (!point.open && !value) return false;
        if (rangeless(function)) {
            if (point.open) return true;
            const double quantum = Resolution::of(reading).quantum();
            if (!(quantum > 0) || !std::isfinite(quantum)) return false;
            point.si = reading.primary.si;
            point.quantum = quantum;
            return true;
        }
        unsigned index = 0;
        const RangeInfo *range = Ranges::current(reading, &index);
        if (point.open) {
            // OL is meaningful only when its range and full scale can be identified.
            if (!range || !std::isfinite(range->maximumSi) || !(range->maximumSi > 0) || index >= NoRange)
                return false;
            point.range = uint8_t(index);
            point.fullSi = range->maximumSi;
            point.si = reading.mainText[0] == '-' ? -range->maximumSi : range->maximumSi;
            return true;
        }
        const double quantum = Resolution::of(reading).quantum();
        if (!(quantum > 0) || !std::isfinite(quantum)) return false;
        point.si = reading.primary.si;
        point.quantum = quantum;
        // A numeric reading is still comparable when the unit/decimal layout is absent from the
        // static range table. When the range is known, retain the full-scale sanity check.
        if (range) {
            if (!std::isfinite(range->maximumSi) || !(range->maximumSi > 0) || index >= NoRange) return false;
            point.range = uint8_t(index);
            point.fullSi = range->maximumSi;
            // Above the range in whole counts: rounding removes an ULP difference at full scale.
            const double full = std::round(range->maximumSi / quantum);
            const double scaled = std::round(reading.primary.si / quantum);
            if (!(full >= Percent && full < 1e9) || !std::isfinite(scaled) || !(std::fabs(scaled) <= full)) return false;
        }
        return true;
    }
    Point reference_;
    uint32_t sequence_ = 0;
    bool seen_ = false, armed_ = false;
};
} // namespace openosc::dmm
