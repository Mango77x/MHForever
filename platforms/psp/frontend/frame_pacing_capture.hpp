#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <numeric>
#include <optional>
#include <vector>

namespace mhf::psp {

enum class PacingEvent {
    Scheduled, Disabled, NoRenderTarget, NoPrevious, CopyOrSelfSample, TooFast, LongGap, EmptyTape, ChangedSprites,
    Generated, InterpolatedSwapFailed, NonInterpolatedSwapFailed, TickPastDue, IntermediateAdvanced,
    IntermediateReplacedByFinal, IntermediatePreemptedByFlip, Count
};

// Cumulative, drawing-thread only. The collector subtracts the first successful gameplay swap's totals.
struct FramePacingTotals {
    std::array<std::uint64_t, static_cast<std::size_t>(PacingEvent::Count)> events{};
    double show_us{}, swap_us{}, interpolation_vertices_us{};
    double game_cpu_us{}, drawing_cpu_us{}; // CPU time of the two threads that set the pace
    // What swap_us is made of with the Vulkan renderer (OpenGL has one call for all of it, and leaves these at 0): the
    // wait for a window image, the submit, the present, the wait for the GPU to be done with an earlier picture. And
    // the submits and waits before the picture is complete, which no swap has: pixels the game reads back.
    double image_wait_us{}, submit_us{}, present_us{}, gpu_wait_us{}, before_swap_us{};

    std::uint64_t &operator[](PacingEvent event) { return events[static_cast<std::size_t>(event)]; }
    std::uint64_t operator[](PacingEvent event) const { return events[static_cast<std::size_t>(event)]; }

    FramePacingTotals since(const FramePacingTotals &first) const {
        FramePacingTotals result = *this;
        for (std::size_t i = 0; i < events.size(); ++i) result.events[i] -= first.events[i];
        result.show_us -= first.show_us;
        result.swap_us -= first.swap_us;
        result.interpolation_vertices_us -= first.interpolation_vertices_us;
        result.game_cpu_us -= first.game_cpu_us;
        result.drawing_cpu_us -= first.drawing_cpu_us;
        result.image_wait_us -= first.image_wait_us;
        result.submit_us -= first.submit_us;
        result.present_us -= first.present_us;
        result.gpu_wait_us -= first.gpu_wait_us;
        result.before_swap_us -= first.before_swap_us;
        return result;
    }
};

// The menu starts a run and collects its result on reopening. Only the drawing thread records swaps.
class FramePacingCapture {
public:
    using Clock = std::chrono::steady_clock;

    struct Result {
        double seconds, fps, p99_ms, worst_ms, low_1_fps, low_01_fps;
        std::size_t intervals, interpolated;
        FramePacingTotals diagnostics;

        double interpolated_fps() const { return static_cast<double>(interpolated) / seconds; }
        double non_interpolated_fps() const { return static_cast<double>(intervals - interpolated) / seconds; }
        double per_picture_ms(double us) const { return us / static_cast<double>(intervals) / 1000.0; }
        double show_ms() const { return per_picture_ms(diagnostics.show_us); }
        double swap_ms() const { return per_picture_ms(diagnostics.swap_us); }
        bool has_swap_parts() const { return diagnostics.submit_us > 0.0; } // the Vulkan renderer
        // As a share of one core: the one near 100 is what holds the speed back.
        double game_cpu_pct() const { return diagnostics.game_cpu_us / seconds / 10'000.0; }
        double drawing_cpu_pct() const { return diagnostics.drawing_cpu_us / seconds / 10'000.0; }
    };

    bool active() const { return active_.load(std::memory_order_relaxed); }

    void start(Clock::time_point requested) {
        std::lock_guard lock(mutex_);
        requested_ = requested;
        last_.reset();
        intervals_.clear();
        intervals_.reserve(1800); // ten seconds at the highest selectable output rate
        interpolated_ = 0;
        active_.store(true, std::memory_order_relaxed);
    }

    void presented(Clock::time_point now, bool interpolated, const FramePacingTotals &totals) {
        if (!active()) return;
        std::lock_guard lock(mutex_);
        if (!active() || now < requested_) return;
        if (!last_) {
            first_ = now;
            baseline_ = totals;
        } else {
            if (now <= *last_) return;
            intervals_.push_back(now - *last_);
            if (interpolated) ++interpolated_;
            if (now - first_ >= std::chrono::seconds(10)) active_.store(false, std::memory_order_relaxed);
        }
        last_ = now;
        latest_ = totals;
    }

    std::optional<Result> finish() {
        std::lock_guard lock(mutex_);
        active_.store(false, std::memory_order_relaxed);
        if (intervals_.empty()) return std::nullopt;
        const double seconds = std::chrono::duration<double>(*last_ - first_).count();
        std::sort(intervals_.begin(), intervals_.end());
        const std::size_t n = intervals_.size();
        using Milliseconds = std::chrono::duration<double, std::milli>;
        // Low FPS is the reciprocal of the mean of the slowest ceil(n / divisor) intervals.
        const auto low = [&](std::size_t divisor) {
            const auto count = static_cast<std::ptrdiff_t>(1 + (n - 1) / divisor);
            const auto duration = std::accumulate(intervals_.end() - count, intervals_.end(), Clock::duration{});
            return static_cast<double>(count) / std::chrono::duration<double>(duration).count();
        };
        // Nearest-rank P99: the smallest interval at or above the 99th percentile.
        return Result{seconds, static_cast<double>(n) / seconds,
                      Milliseconds(intervals_[n - 1 - n / 100]).count(), Milliseconds(intervals_.back()).count(),
                      low(100), low(1000), n, interpolated_, latest_.since(baseline_)};
    }

private:
    std::atomic<bool> active_{false}; // idle swaps need only this check
    std::mutex mutex_;
    Clock::time_point requested_{}, first_{};
    std::optional<Clock::time_point> last_;
    std::vector<Clock::duration> intervals_;
    std::size_t interpolated_{};
    FramePacingTotals baseline_, latest_;
};

} // namespace mhf::psp
