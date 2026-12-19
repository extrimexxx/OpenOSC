// The live host probe behind Recovery's "DISCONNECT USB DISK?" prompt
// (include/openosc/usb/host_probe.hpp): SOF frames and bulk traffic prove a host, SUSPSTS never does.
#include "openosc/usb/host_probe.hpp"
#include <unity.h>

using openosc::usb::HostProbeWindow;

void setUp() {}
void tearDown() {}

namespace {
// The probe's loop reads DSTS every pass; a pass per millisecond is the slow case.
uint32_t framePerMs(uint32_t ms) { return ms; }
bool runFor(HostProbeWindow& window, uint32_t first, uint32_t last, uint32_t& endedAt,
            uint32_t (*frame)(uint32_t), uint32_t activity = 0) {
    for (uint32_t ms = first; ms <= last; ++ms) {
        endedAt = ms;
        if (window.sample(ms, frame(ms), activity)) return true;
    }
    return false;
}
}
// A live Full-Speed host sends an SOF every 1 ms: three changes arrive in about 3 ms, not at the end
// of the window (so a wrong host decision is not delayed by 22 ms).
void test_sof_stream_proves_a_host_within_three_frames() {
    HostProbeWindow window(0);
    uint32_t endedAt = 0;
    TEST_ASSERT_TRUE(runFor(window, 0, HostProbeWindow::WindowMs, endedAt, framePerMs));
    TEST_ASSERT_TRUE(window.connected());
    TEST_ASSERT_EQUAL_UINT32(HostProbeWindow::SofChanges, window.changes());
    TEST_ASSERT_EQUAL_UINT32(3, endedAt);
}
// A pulled cable leaves the frame number frozen: the window ends without a host, so the Recovery
// action is entered without the prompt.
void test_frozen_frame_reports_no_host_at_the_windows_end() {
    HostProbeWindow window(0);
    uint32_t endedAt = 0;
    TEST_ASSERT_TRUE(runFor(window, 0, 1000, endedAt, [](uint32_t) { return 0x123u; }));
    TEST_ASSERT_FALSE(window.connected());
    TEST_ASSERT_FALSE(window.inconclusive()); // The window was measured: the answer is a real "no".
    TEST_ASSERT_EQUAL_UINT32(0, window.changes());
    TEST_ASSERT_EQUAL_UINT32(HostProbeWindow::WindowMs, endedAt);
}
// Contact bounce while unplugging: isolated edges are below the threshold.
void test_two_isolated_edges_are_not_a_host() {
    HostProbeWindow window(0);
    uint32_t endedAt = 0;
    TEST_ASSERT_TRUE(runFor(window, 0, 1000, endedAt, [](uint32_t ms) { return ms >= 5 ? 1u : 0u; }));
    TEST_ASSERT_EQUAL_UINT32(1, window.changes());
    TEST_ASSERT_FALSE(window.connected());
    // Two edges, three frames: still no host.
    HostProbeWindow noisy(0);
    TEST_ASSERT_TRUE(runFor(noisy, 0, 1000, endedAt, [](uint32_t ms) { return ms >= 5 ? (ms >= 9 ? 2u : 1u) : 0u; }));
    TEST_ASSERT_EQUAL_UINT32(2, noisy.changes());
    TEST_ASSERT_FALSE(noisy.connected());
}
// Three changes of the frame number are a host; one jump to a new frame number is not.
void test_three_edges_prove_a_host() {
    // One jump to a new frame is one change, not three: three frames are not three edges.
    HostProbeWindow window(0);
    uint32_t endedAt = 0;
    TEST_ASSERT_TRUE(runFor(window, 0, 1000, endedAt, [](uint32_t ms) { return ms >= 7 ? 3u : 0u; }));
    TEST_ASSERT_EQUAL_UINT32(1, window.changes());
    TEST_ASSERT_FALSE(window.connected());
    HostProbeWindow stepped(0);
    uint32_t ignored = 0;
    TEST_ASSERT_TRUE(runFor(stepped, 0, 1000, ignored,
                            [](uint32_t ms) { return ms >= 20 ? 3u : ms >= 10 ? 2u : ms >= 5 ? 1u : 0u; }));
    TEST_ASSERT_TRUE(stepped.connected());
    TEST_ASSERT_EQUAL_UINT32(3, stepped.changes());
}
// The frame number wraps (FNSOF is an 11-bit number at Full Speed): a wrap is still a new frame.
void test_frame_wrap_counts_as_a_change() {
    HostProbeWindow window(0);
    uint32_t endedAt = 0;
    TEST_ASSERT_TRUE(runFor(window, 0, 1000, endedAt,
                            [](uint32_t ms) { return (0x7feu + ms) & 0x7ffu; }));
    TEST_ASSERT_TRUE(window.connected());
    TEST_ASSERT_EQUAL_UINT32(3, window.changes());
    TEST_ASSERT_EQUAL_UINT32(3, endedAt);
}
// A completed bulk IN/OUT transfer on the MSC endpoints proves a host without any SOF.
void test_bulk_traffic_proves_a_host_without_sof() {
    HostProbeWindow window(1000);
    TEST_ASSERT_FALSE(window.sample(0, 0x55, 1000));
    TEST_ASSERT_TRUE(window.sample(1, 0x55, 1001));
    TEST_ASSERT_TRUE(window.connected());
    TEST_ASSERT_EQUAL_UINT32(0, window.changes());
}
// Traffic that ended before the probe started is not evidence of one now.
void test_activity_before_the_probe_is_not_a_host() {
    HostProbeWindow window(1000);
    uint32_t endedAt = 0;
    TEST_ASSERT_TRUE(runFor(window, 0, 1000, endedAt, [](uint32_t) { return 0x55u; }, 1000));
    TEST_ASSERT_FALSE(window.connected());
}
// The window is bounded: an unresponsive bus cannot hold the key handler longer than WindowMs.
void test_window_is_bounded() {
    HostProbeWindow window(0);
    TEST_ASSERT_FALSE(window.sample(10, 0, 0));
    TEST_ASSERT_FALSE(window.sample(34, 0, 0));
    TEST_ASSERT_TRUE(window.sample(35, 0, 0));
    HostProbeWindow wrapped(0);
    TEST_ASSERT_FALSE(wrapped.sample(0xfffffff0u, 0, 0)); // Tick wrap: 32 ms later.
    TEST_ASSERT_TRUE(wrapped.sample(0x00000010u, 0, 0));
}
// A stalled tick cannot hold the key handler, and the read it cuts short is not a verdict: the window
// says "inconclusive", so the caller keeps the prompt instead of releasing the disk on a guess.
void test_stalled_tick_ends_inconclusive() {
    HostProbeWindow window(0);
    uint32_t reads = 0;
    while (!window.sample(7, 0x55, 0)) ++reads; // The tick never advances, the frame never changes.
    TEST_ASSERT_TRUE(window.inconclusive());
    TEST_ASSERT_FALSE(window.connected());
    TEST_ASSERT_EQUAL_UINT32(HostProbeWindow::MaxSamples - 1, reads);
    // A host proven before the cap is a verdict, not an inconclusive window.
    HostProbeWindow host(0);
    TEST_ASSERT_FALSE(host.inconclusive());
    TEST_ASSERT_FALSE(host.sample(0, 0, 0));
    TEST_ASSERT_FALSE(host.sample(1, 1, 0));
    TEST_ASSERT_FALSE(host.sample(2, 2, 0));
    TEST_ASSERT_TRUE(host.sample(3, 3, 0));
    TEST_ASSERT_TRUE(host.connected());
    TEST_ASSERT_FALSE(host.inconclusive());
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_sof_stream_proves_a_host_within_three_frames);
    RUN_TEST(test_frozen_frame_reports_no_host_at_the_windows_end);
    RUN_TEST(test_two_isolated_edges_are_not_a_host);
    RUN_TEST(test_three_edges_prove_a_host);
    RUN_TEST(test_frame_wrap_counts_as_a_change);
    RUN_TEST(test_bulk_traffic_proves_a_host_without_sof);
    RUN_TEST(test_activity_before_the_probe_is_not_a_host);
    RUN_TEST(test_window_is_bounded);
    RUN_TEST(test_stalled_tick_ends_inconclusive);
    return UNITY_END();
}
