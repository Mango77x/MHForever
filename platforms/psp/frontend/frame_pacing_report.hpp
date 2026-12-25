#pragma once

#include "frame_pacing_capture.hpp"

#include <cstdio>
#include <ostream>
#include <string>
#include <string_view>

namespace mhf::psp {

struct FramePacingReport {
    std::string settings;
    FramePacingCapture::Result result;

    std::string summary() const {
        char metrics[256];
        std::snprintf(metrics, sizeof metrics,
                      "%.1f fps over %.1f s. P99 %.1f ms, worst %.1f ms. %zu/%zu frames interpolated. "
                      "Game thread %.0f%%, drawing thread %.0f%%, swap %.1f ms.",
                      result.fps, result.seconds, result.p99_ms, result.worst_ms, result.interpolated, result.intervals,
                      result.game_cpu_pct(), result.drawing_cpu_pct(), result.swap_ms());
        std::string text = settings + ". " + metrics;
        if (result.has_swap_parts()) {
            const FramePacingTotals &d = result.diagnostics;
            std::snprintf(metrics, sizeof metrics,
                          " Of the swap: image wait %.2f, submit %.2f, present %.2f, GPU wait %.2f ms. Before it: %.2f ms.",
                          result.per_picture_ms(d.image_wait_us), result.per_picture_ms(d.submit_us),
                          result.per_picture_ms(d.present_us), result.per_picture_ms(d.gpu_wait_us),
                          result.per_picture_ms(d.before_swap_us));
            text += metrics;
        }
        return text;
    }

    void write_csv_row(std::ostream &out, std::string_view run, std::string_view version, std::string_view revision) const {
        out << run << ',' << version << ',' << revision << ",\"";
        for (const char c : settings) {
            if (c == '"') out << '"';
            out << c;
        }
        out << "\"," << result.seconds << ',' << result.fps << ',' << result.p99_ms << ',' << result.worst_ms << ','
            << result.low_1_fps << ',' << result.low_01_fps << ','
            << result.intervals - result.interpolated << ',' << result.interpolated << ','
            << result.non_interpolated_fps() << ',' << result.interpolated_fps() << ','
            << result.show_ms() << ',' << result.swap_ms() << ',';
        const auto generated = result.diagnostics[PacingEvent::Generated];
        if (generated != 0) out << result.diagnostics.interpolation_vertices_us / static_cast<double>(generated) / 1000.0;
        for (const auto count : result.diagnostics.events) out << ',' << count;
        out << ',' << result.game_cpu_pct() << ',' << result.drawing_cpu_pct();
        const FramePacingTotals &d = result.diagnostics;
        for (const double us : {d.image_wait_us, d.submit_us, d.present_us, d.gpu_wait_us, d.before_swap_us}) {
            out << ',';
            if (result.has_swap_parts()) out << result.per_picture_ms(us); // empty with OpenGL: not measured
        }
        out << "\r\n";
    }

    static void write_csv_header(std::ostream &out) {
        // Decision counts are per game flip. Late/advanced/preempted counts describe due callbacks, not a count of
        // missing fixed slots. The three timing columns measure host elapsed time from the existing renderer stamps.
        constexpr std::array event_columns{
            "flips_scheduled", "flips_disabled", "flips_no_render_target", "flips_no_valid_previous",
            "flips_copy_or_self_sample", "flips_under_22_ms", "flips_over_150_ms", "flips_empty_tape",
            "flips_changed_sprites", "interpolated_pictures_generated", "interpolated_swaps_failed",
            "non_interpolated_swaps_failed", "ticks_past_due", "due_intermediate_advanced",
            "due_intermediate_replaced_by_final", "due_intermediate_preempted_by_next_flip"
        };
        static_assert(event_columns.size() == static_cast<std::size_t>(PacingEvent::Count));
        out << "run,version,source_revision,settings,seconds,fps,p99_ms,worst_ms,low_1_pct_fps,low_0_1_pct_fps,"
               "non_interpolated_intervals,interpolated_intervals,non_interpolated_fps,interpolated_fps,"
               "mean_show_wall_ms,mean_sdl_swap_wall_ms,mean_interpolation_vertices_wall_ms";
        for (const auto *name : event_columns) out << ',' << name;
        out << ",game_thread_cpu_pct,drawing_thread_cpu_pct";
        out << ",mean_vk_image_wait_wall_ms,mean_vk_submit_wall_ms,mean_vk_present_wall_ms,mean_vk_gpu_wait_wall_ms,"
               "mean_vk_before_swap_wall_ms";
        out << "\r\n";
    }
};

} // namespace mhf::psp
