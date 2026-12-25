#include "check.hpp"
#include "frame_pacing_capture.hpp"
#include "frame_pacing_report.hpp"

#include <chrono>
#include <cmath>
#include <sstream>

using mhf::psp::FramePacingCapture;
using mhf::psp::FramePacingReport;
using mhf::psp::FramePacingTotals;
using mhf::psp::PacingEvent;
using namespace std::chrono_literals;

int main() {
    FramePacingCapture capture;
    const auto start = FramePacingCapture::Clock::time_point{};
    const FramePacingTotals empty;
    capture.presented(start, true, empty);
    MHF_CHECK(!capture.finish());

    // A swap already in flight can reach the collector after the next run was requested.
    capture.start(start);
    capture.presented(start - 1ms, false, empty);
    capture.presented(start + 200ms, true, empty); // baseline only
    capture.presented(start + 200ms, false, empty);
    MHF_CHECK(!capture.finish());

    capture.start(start);
    for (int i = 0; i <= 1001; ++i) capture.presented(start + i * 10ms, i % 2 == 1, empty);
    const auto steady = capture.finish();
    MHF_CHECK(steady.has_value());
    if (steady) {
        MHF_CHECK(steady->intervals == 1000 && steady->interpolated == 500);
        MHF_CHECK(steady->seconds == 10.0 && steady->fps == 100.0);
        MHF_CHECK(steady->p99_ms == 10.0 && steady->worst_ms == 10.0);
        MHF_CHECK(steady->low_1_fps == 100.0 && steady->low_01_fps == 100.0);
        MHF_CHECK(steady->interpolated_fps() == 50.0 && steady->non_interpolated_fps() == 50.0);
    }

    // Opening the menu early: keep completed intervals and their actual duration.
    // A single long stall in 100 intervals affects the average and worst, but falls above P99.
    capture.start(start);
    for (int i = 0; i <= 99; ++i) capture.presented(start + i * 10ms, false, empty);
    capture.presented(start + 1990ms, false, empty);
    const auto stutter = capture.finish();
    MHF_CHECK(stutter.has_value());
    if (stutter) {
        MHF_CHECK(stutter->intervals == 100 && stutter->interpolated == 0);
        MHF_CHECK(std::abs(stutter->fps - 100.0 / 1.99) < 0.0001);
        MHF_CHECK(stutter->p99_ms == 10.0 && stutter->worst_ms == 1000.0);
    }

    // A stall crossing the deadline must count in full. Later swaps stay outside the window.
    capture.start(start);
    capture.presented(start + 1s, false, empty);
    capture.presented(start + 13s, false, empty);
    capture.presented(start + 14s, true, empty);
    const auto stall = capture.finish();
    MHF_CHECK(stall.has_value());
    if (stall) {
        MHF_CHECK(stall->intervals == 1 && stall->interpolated == 0);
        MHF_CHECK(stall->seconds == 12.0 && stall->p99_ms == 12000.0 && stall->worst_ms == 12000.0);
    }

    capture.start(start);
    FramePacingTotals totals;
    ++totals[PacingEvent::Scheduled];
    ++totals[PacingEvent::Generated];
    totals.show_us = 10000;
    totals.swap_us = 5000;
    totals.interpolation_vertices_us = 2000;
    totals.game_cpu_us = 70000;
    totals.drawing_cpu_us = 90000;
    capture.presented(start, true, totals);
    ++totals[PacingEvent::Scheduled];
    ++totals[PacingEvent::TooFast];
    totals[PacingEvent::Generated] += 2;
    ++totals[PacingEvent::InterpolatedSwapFailed];
    ++totals[PacingEvent::TickPastDue];
    ++totals[PacingEvent::IntermediateReplacedByFinal];
    ++totals[PacingEvent::IntermediatePreemptedByFlip];
    totals.show_us += 4000;
    totals.swap_us += 2000;
    totals.interpolation_vertices_us += 1000;
    capture.presented(start + 20ms, true, totals);
    totals.game_cpu_us += 10000;
    totals.drawing_cpu_us += 30000;
    totals.show_us += 8000;
    totals.swap_us += 4000;
    capture.presented(start + 40ms, false, totals);
    // Work after the last measured swap must stay out of an early capture's interval statistics.
    ++totals[PacingEvent::Generated];
    capture.presented(start + 40ms, true, totals);
    const auto diagnostics = capture.finish();
    MHF_CHECK(diagnostics.has_value());
    if (diagnostics) {
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::Scheduled] == 1);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::TooFast] == 1);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::LongGap] == 0);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::Generated] == 2);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::InterpolatedSwapFailed] == 1);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::TickPastDue] == 1);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::IntermediateAdvanced] == 0);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::IntermediateReplacedByFinal] == 1);
        MHF_CHECK(diagnostics->diagnostics[PacingEvent::IntermediatePreemptedByFlip] == 1);
        MHF_CHECK(diagnostics->show_ms() == 6.0 && diagnostics->swap_ms() == 3.0);
        MHF_CHECK(diagnostics->interpolated_fps() == 25.0 && diagnostics->non_interpolated_fps() == 25.0);
        const std::string summary = FramePacingReport{"60 fps", *diagnostics}.summary();
        MHF_CHECK(summary.ends_with("Game thread 25%, drawing thread 75%, swap 3.0 ms."));
        std::ostringstream csv;
        FramePacingReport::write_csv_header(csv);
        FramePacingReport{"60 fps, \"test\"", *diagnostics}.write_csv_row(csv, "latest", "0.13.2", "abc");
        MHF_CHECK(csv.str().find("latest,0.13.2,abc,\"60 fps, \"\"test\"\"\",0.04,50,20,20,50,50,1,1,25,25,6,3,0.5,") != std::string::npos);
        MHF_CHECK(csv.str().ends_with("1,0,0,0,0,1,0,0,0,2,1,0,1,0,1,1,25,75,,,,,\r\n"));
    }

    // The Vulkan renderer also says what its swap is made of.
    capture.start(start);
    FramePacingTotals vulkan;
    vulkan.submit_us = 700; // before the first picture counted
    capture.presented(start, false, vulkan);
    vulkan.swap_us += 2000;
    vulkan.image_wait_us += 100;
    vulkan.submit_us += 400;
    vulkan.present_us += 1000;
    vulkan.gpu_wait_us += 500;
    vulkan.before_swap_us += 3000;
    capture.presented(start + 20ms, false, vulkan);
    capture.presented(start + 40ms, false, vulkan);
    const auto parts = capture.finish();
    MHF_CHECK(parts.has_value());
    if (parts) {
        const FramePacingReport report{"Vulkan", *parts};
        MHF_CHECK(report.summary().ends_with("swap 1.0 ms. Of the swap: image wait 0.05, submit 0.20, present 0.50, "
                                             "GPU wait 0.25 ms. Before it: 1.50 ms."));
        std::ostringstream csv;
        report.write_csv_row(csv, "latest", "0.21.0", "abc");
        MHF_CHECK(csv.str().ends_with(",0,0,0.05,0.2,0.5,0.25,1.5\r\n"));
    }

    // Beyond 100 intervals, the 1% tail includes the next-slowest interval while the 0.1% tail still has one.
    capture.start(start);
    for (int i = 0; i <= 99; ++i) capture.presented(start + i * 10ms, false, empty);
    capture.presented(start + 1030ms, false, empty);
    capture.presented(start + 1150ms, false, empty);
    const auto tails = capture.finish();
    MHF_CHECK(tails.has_value());
    if (tails) {
        MHF_CHECK(tails->low_1_fps == 12.5);
        MHF_CHECK(std::abs(tails->low_01_fps - (1.0 / 0.12)) < 0.0001);
        MHF_CHECK(tails->diagnostics[PacingEvent::Generated] == 0);
    }
    return mhf::test::finish("frame pacing capture");
}
