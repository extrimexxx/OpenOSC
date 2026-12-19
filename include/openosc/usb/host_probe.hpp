#pragma once
#include <cstdint>

namespace openosc::usb {
// What a live probe of the bus saw, for the "DISCONNECT USB DISK?" prompt's diagnostic line.
struct HostProbe {
    bool connected = false;    // Positive proof of a host during the window (HostProbeWindow below).
    bool inconclusive = false; // The window could not be measured (a stalled tick): keep the prompt.
    uint32_t dsts = 0;         // DSTS at the last sample: FNSOF is the last frame the core received.
    uint32_t sofChanges = 0;   // FNSOF changes counted in the window.
    uint32_t devState = 0;     // USBD dev_state when the probe started.
};

// Positive proof of a host still on the bus, for a device whose VBUS sensing is off: the core then
// reports VBUS valid (GOTGCTL.BVALOEN/BVALOVAL, no VBUS session end) and raises no disconnect, so
// the host is known only by what it still sends.
// - A Full-Speed host (direct or through a hub) sends an SOF every 1 ms whether or not
//   GINTMSK.SOFM is enabled, and the core keeps the frame number of the last one in DSTS.FNSOF.
//   `SofChanges` filters isolated noise and contact-bounce edges during unplug: a live host changes
//   the frame number every millisecond, so three changes arrive in roughly 3 ms.
// - A completed bulk IN/OUT transfer on the MSC endpoints (usbLastActivity moved) is proof too.
// - DSTS.SUSPSTS is deliberately not used: it asserts only after the idle sequence (ESUSP, then
//   USBSUSP), floating-line noise and wakeups clear or delay it, and a zeroed DSTS read also reads
//   as SUSPSTS == 0, so it never proves a host.
// The window never decides "no host" on its own word: a window that cannot be measured reports
// `inconclusive`, which the caller turns into the prompt (the safe answer), not into a release.
// Wraps with the tick; ticks are milliseconds.
class HostProbeWindow {
public:
    static constexpr uint32_t WindowMs = 25, SofChanges = 3;
    // A stalled tick must not hold the key handler. The bound is an estimate, not a measurement:
    // 25 ms at roughly 100 ns a pass is some 250000 reads, so 400000 leaves headroom. A loop fast
    // enough to reach it first only ends an unmeasured window, which is `inconclusive` and keeps the
    // prompt: the bound can delay the fix, never skip the question.
    static constexpr uint32_t MaxSamples = 400000;
    // `activity`: usbLastActivity when the probe starts; any later value is a completed transfer.
    explicit HostProbeWindow(uint32_t activity) : activity_(activity), lastActivity_(activity) {}
    // One read of DSTS.FNSOF and usbLastActivity at tick `at`. True once the window has its verdict:
    // a proven host at once; otherwise the end of the window (an unresponsive bus, not a host) or the
    // sample cap (a window that was never measured: `inconclusive`).
    bool sample(uint32_t at, uint32_t frame, uint32_t activity) {
        if (!started_) { started_ = true; began_ = at; frame_ = frame; }
        else if (frame != frame_) { ++changes_; frame_ = frame; }
        lastActivity_ = activity;
        if (connected()) return true;
        if (++samples_ >= MaxSamples) { inconclusive_ = true; return true; }
        return uint32_t(at - began_) >= WindowMs;
    }
    bool connected() const { return changes_ >= SofChanges || lastActivity_ != activity_; }
    bool inconclusive() const { return inconclusive_; }
    uint32_t changes() const { return changes_; }

private:
    uint32_t activity_, lastActivity_, began_ = 0, frame_ = 0, changes_ = 0, samples_ = 0;
    bool started_ = false, inconclusive_ = false;
};
} // namespace openosc::usb
