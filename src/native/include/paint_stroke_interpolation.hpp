#pragma once

#include "sdk.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

// Rebuild continuous drags from the recorded per-dab stroke list.
//
// Recording stores the exact value parameters the game received for every
// brush dab.  Replaying those values one-for-one is geometrically correct but
// visually produces isolated dots when the game samples the user's mouse at a
// lower rate than the brush spacing.  This header inserts only the dabs needed
// to connect consecutive recorded points that still belong to one drag.
//
// Nothing here changes a recorded stroke: start/end points are copied byte for
// byte (UV, channel, colour/material, apply mode, per-stroke brush settings,
// world/local anchors, replication id).  Intermediate dabs inherit the source
// recorded stroke's exact values and only receive a linearly interpolated UV.
// The call is pure and deterministic so the bridge and the native tests share
// the same behaviour.
namespace paint_stroke_interpolation
{
    struct Options
    {
        // Used to derive a one-texel floor for the interpolation step.
        int texture_size{1024};
        // A consecutive pair is considered part of one drag when it stays
        // within this UV distance.  The actual threshold is adapted from the
        // recording's typical step and brush radius, then clamped to this range.
        double min_gap_uv{0.01};
        double max_gap_uv{0.35};
        double gap_median_multiplier{4.0};
        double radius_gap_multiplier{8.0};
        // BrushSettings.Spacing is a fraction of Radius.  Clamp malformed
        // values so a zero/NaN spacing cannot produce an unbounded dab stream.
        double min_spacing{0.05};
        double max_spacing{4.0};
        double fallback_spacing{0.25};
        double fallback_radius{0.02};
        // Per-segment and global safety valves.  Recorded strokes are always
        // preserved; only synthesized dabs are capped.
        std::size_t max_dabs_per_segment{512};
        std::size_t max_emitted_dabs{2'000'000};
        double color_epsilon{1.0e-6};
    };

    struct Diagnostics
    {
        std::size_t recorded_strokes{0};
        std::size_t emitted_dabs{0};
        std::size_t interpolated_dabs{0};
        std::size_t deduplicated_dabs{0};
        std::size_t drag_segments{0};
        std::size_t drag_breaks{0};
        std::size_t drag_count{0};
        std::size_t capped_segments{0};
        std::size_t truncated_interpolated_dabs{0};
        double break_threshold_uv{0.0};
        double max_observed_segment_uv{0.0};
        double step_min_uv{0.0};
        double step_max_uv{0.0};
        bool step_initialized{false};
        float radius_min{0.0f};
        float radius_max{0.0f};
        bool radius_initialized{false};
    };

    struct Plan
    {
        std::vector<sdk::FPaintStroke> strokes{};
        Diagnostics diagnostics{};
    };

    namespace detail
    {
        inline auto sanitize_options(Options options) -> Options
        {
            if (!std::isfinite(options.min_gap_uv) || options.min_gap_uv < 0.0)
            {
                options.min_gap_uv = 0.01;
            }
            if (!std::isfinite(options.max_gap_uv) ||
                options.max_gap_uv < options.min_gap_uv)
            {
                options.max_gap_uv = std::max(0.35, options.min_gap_uv);
            }
            if (!std::isfinite(options.gap_median_multiplier) ||
                options.gap_median_multiplier <= 0.0)
            {
                options.gap_median_multiplier = 4.0;
            }
            if (!std::isfinite(options.radius_gap_multiplier) ||
                options.radius_gap_multiplier <= 0.0)
            {
                options.radius_gap_multiplier = 8.0;
            }
            if (!std::isfinite(options.min_spacing) || options.min_spacing <= 0.0)
            {
                options.min_spacing = 0.05;
            }
            if (!std::isfinite(options.max_spacing) ||
                options.max_spacing < options.min_spacing)
            {
                options.max_spacing = std::max(4.0, options.min_spacing);
            }
            if (!std::isfinite(options.fallback_spacing) ||
                options.fallback_spacing <= 0.0)
            {
                options.fallback_spacing = 0.25;
            }
            if (!std::isfinite(options.fallback_radius) ||
                options.fallback_radius <= 0.0)
            {
                options.fallback_radius = 0.02;
            }
            if (options.texture_size <= 0)
            {
                options.texture_size = 1024;
            }
            if (!std::isfinite(options.color_epsilon) || options.color_epsilon < 0.0)
            {
                options.color_epsilon = 1.0e-6;
            }
            if (options.max_dabs_per_segment == 0)
            {
                options.max_dabs_per_segment = 1;
            }
            if (options.max_emitted_dabs == 0)
            {
                options.max_emitted_dabs = 1;
            }
            return options;
        }

        inline auto finite_uv(const sdk::FPaintStroke& stroke) -> bool
        {
            return std::isfinite(stroke.Uv.X) && std::isfinite(stroke.Uv.Y);
        }

        inline auto close_float(float a, float b, double epsilon) -> bool
        {
            if (!std::isfinite(a) || !std::isfinite(b))
            {
                return a == b;
            }
            return std::abs(static_cast<double>(a) - static_cast<double>(b)) <=
                   epsilon;
        }

        inline auto same_material(const sdk::FPaintStroke& a,
                                  const sdk::FPaintStroke& b,
                                  double epsilon) -> bool
        {
            // Radius, hardness, opacity, spacing and rotation may change during
            // one drag (pressure/size ramp), so they do not split a drag.  A
            // channel, apply mode, brush tip, blend/falloff or colour change
            // does: the next dab is a new stroke even if it is spatially close.
            return a.TargetChannel == b.TargetChannel &&
                   a.ChannelData.ApplyMode == b.ChannelData.ApplyMode &&
                   a.BrushSettings.BrushTexture == b.BrushSettings.BrushTexture &&
                   a.BrushSettings.BlendMode == b.BrushSettings.BlendMode &&
                   a.BrushSettings.Falloff == b.BrushSettings.Falloff &&
                   close_float(a.ChannelData.AlbedoColor.R,
                               b.ChannelData.AlbedoColor.R,
                               epsilon) &&
                   close_float(a.ChannelData.AlbedoColor.G,
                               b.ChannelData.AlbedoColor.G,
                               epsilon) &&
                   close_float(a.ChannelData.AlbedoColor.B,
                               b.ChannelData.AlbedoColor.B,
                               epsilon) &&
                   close_float(a.ChannelData.AlbedoColor.A,
                               b.ChannelData.AlbedoColor.A,
                               epsilon) &&
                   close_float(a.ChannelData.Metallic,
                               b.ChannelData.Metallic,
                               epsilon) &&
                   close_float(a.ChannelData.Roughness,
                               b.ChannelData.Roughness,
                               epsilon) &&
                   close_float(a.ChannelData.Height,
                               b.ChannelData.Height,
                               epsilon) &&
                   close_float(a.ChannelData.EmissiveColor,
                               b.ChannelData.EmissiveColor,
                               epsilon);
        }

        inline auto same_full_brush(const sdk::FPaintStroke& a,
                                    const sdk::FPaintStroke& b,
                                    double epsilon) -> bool
        {
            return close_float(a.BrushSettings.Radius,
                               b.BrushSettings.Radius,
                               epsilon) &&
                   close_float(a.BrushSettings.Hardness,
                               b.BrushSettings.Hardness,
                               epsilon) &&
                   close_float(a.BrushSettings.Opacity,
                               b.BrushSettings.Opacity,
                               epsilon) &&
                   close_float(a.BrushSettings.Spacing,
                               b.BrushSettings.Spacing,
                               epsilon) &&
                   close_float(a.BrushSettings.Rotation,
                               b.BrushSettings.Rotation,
                               epsilon);
        }

        inline auto radius_of(const sdk::FPaintStroke& stroke,
                              double fallback) -> double
        {
            const double radius = static_cast<double>(stroke.BrushSettings.Radius);
            return std::isfinite(radius) && radius > 0.0 ? radius : fallback;
        }

        inline auto spacing_of(const sdk::FPaintStroke& stroke,
                               const Options& options) -> double
        {
            double spacing = static_cast<double>(stroke.BrushSettings.Spacing);
            if (!std::isfinite(spacing) || spacing <= 0.0)
            {
                spacing = options.fallback_spacing;
            }
            return std::clamp(spacing, options.min_spacing, options.max_spacing);
        }

        inline auto uv_distance(const sdk::FPaintStroke& a,
                                const sdk::FPaintStroke& b) -> double
        {
            const double du = a.Uv.X - b.Uv.X;
            const double dv = a.Uv.Y - b.Uv.Y;
            return std::sqrt(du * du + dv * dv);
        }

        inline auto median_positive_gaps(const std::vector<sdk::FPaintStroke>& strokes,
                                         const Options& options) -> double
        {
            std::vector<double> gaps{};
            gaps.reserve(strokes.size());
            for (std::size_t index = 1; index < strokes.size(); ++index)
            {
                const auto& previous = strokes[index - 1];
                const auto& current = strokes[index];
                if (!finite_uv(previous) || !finite_uv(current) ||
                    !same_material(previous, current, options.color_epsilon))
                {
                    continue;
                }
                const double gap = uv_distance(previous, current);
                if (std::isfinite(gap) && gap > 1.0e-12)
                {
                    gaps.push_back(gap);
                }
            }
            if (gaps.empty())
            {
                return 0.0;
            }
            const auto middle = gaps.begin() + (gaps.size() / 2);
            std::nth_element(gaps.begin(), middle, gaps.end());
            return *middle;
        }

        inline auto median_radius(const std::vector<sdk::FPaintStroke>& strokes,
                                  const Options& options) -> double
        {
            std::vector<double> radii{};
            radii.reserve(strokes.size());
            for (const auto& stroke : strokes)
            {
                radii.push_back(radius_of(stroke, options.fallback_radius));
            }
            if (radii.empty())
            {
                return options.fallback_radius;
            }
            const auto middle = radii.begin() + (radii.size() / 2);
            std::nth_element(radii.begin(), middle, radii.end());
            return *middle;
        }

        inline auto compute_break_threshold(
            const std::vector<sdk::FPaintStroke>& strokes,
            const Options& options) -> double
        {
            const double typical_gap = median_positive_gaps(strokes, options);
            const double typical_radius = median_radius(strokes, options);
            double threshold = std::max(
                options.min_gap_uv,
                std::max(typical_gap * options.gap_median_multiplier,
                         typical_radius * options.radius_gap_multiplier));
            threshold = std::min(threshold, options.max_gap_uv);
            return std::max(threshold, options.min_gap_uv);
        }

        inline auto lerp(double a, double b, double t) -> double
        {
            return a + (b - a) * t;
        }

        inline auto track_radius(Diagnostics& diagnostics, float radius) -> void
        {
            if (!std::isfinite(radius) || radius <= 0.0f)
            {
                return;
            }
            if (!diagnostics.radius_initialized)
            {
                diagnostics.radius_min = radius;
                diagnostics.radius_max = radius;
                diagnostics.radius_initialized = true;
                return;
            }
            diagnostics.radius_min = std::min(diagnostics.radius_min, radius);
            diagnostics.radius_max = std::max(diagnostics.radius_max, radius);
        }

        inline auto track_step(Diagnostics& diagnostics, double step) -> void
        {
            if (!std::isfinite(step) || step <= 0.0)
            {
                return;
            }
            if (!diagnostics.step_initialized)
            {
                diagnostics.step_min_uv = step;
                diagnostics.step_max_uv = step;
                diagnostics.step_initialized = true;
                return;
            }
            diagnostics.step_min_uv = std::min(diagnostics.step_min_uv, step);
            diagnostics.step_max_uv = std::max(diagnostics.step_max_uv, step);
        }
    }

    inline auto build(const std::vector<sdk::FPaintStroke>& strokes,
                      Options options = {}) -> Plan
    {
        options = detail::sanitize_options(options);
        Plan plan{};
        plan.diagnostics.recorded_strokes = strokes.size();
        if (strokes.empty())
        {
            return plan;
        }

        const double texel_uv =
            1.0 / static_cast<double>(std::max(1, options.texture_size));
        const double min_step_uv = std::max(texel_uv, 1.0e-6);
        // Quarter-texel duplicates are visually indistinguishable and are the
        // only points this planner removes.  Genuine recorded dabs are kept.
        const double dedupe_uv = std::max(1.0e-9, texel_uv * 0.25);
        const double break_threshold_uv =
            detail::compute_break_threshold(strokes, options);
        plan.diagnostics.break_threshold_uv = break_threshold_uv;
        const std::size_t max_emitted =
            std::max(options.max_emitted_dabs, strokes.size());

        plan.strokes.reserve(
            std::min<std::size_t>(max_emitted,
                                  strokes.size() + strokes.size() * 4U));
        const auto append = [&](const sdk::FPaintStroke& stroke,
                                bool interpolated) {
            plan.strokes.push_back(stroke);
            if (interpolated)
            {
                ++plan.diagnostics.interpolated_dabs;
            }
            plan.diagnostics.emitted_dabs = plan.strokes.size();
            detail::track_radius(plan.diagnostics, stroke.BrushSettings.Radius);
        };

        append(strokes.front(), false);
        plan.diagnostics.drag_count = 1;
        const sdk::FPaintStroke* previous = &strokes.front();
        for (std::size_t index = 1; index < strokes.size(); ++index)
        {
            const auto& current = strokes[index];
            const bool finite = detail::finite_uv(*previous) &&
                                detail::finite_uv(current);
            const bool material_matches =
                finite &&
                detail::same_material(*previous, current, options.color_epsilon);
            const double distance =
                finite ? detail::uv_distance(*previous, current) : 0.0;
            if (material_matches)
            {
                plan.diagnostics.max_observed_segment_uv =
                    std::max(plan.diagnostics.max_observed_segment_uv, distance);
            }

            if (material_matches && distance <= dedupe_uv &&
                detail::same_full_brush(*previous,
                                        current,
                                        options.color_epsilon))
            {
                // The game can deliver the same dab twice through the queue and
                // converter.  Do not paint redundant overlapping dabs.
                ++plan.diagnostics.deduplicated_dabs;
                continue;
            }

            if (!material_matches || distance > break_threshold_uv)
            {
                ++plan.diagnostics.drag_breaks;
                ++plan.diagnostics.drag_count;
                append(current, false);
                previous = &current;
                continue;
            }

            ++plan.diagnostics.drag_segments;
            const double radius =
                detail::radius_of(*previous, options.fallback_radius);
            const double spacing = detail::spacing_of(*previous, options);
            const double step =
                std::max(min_step_uv, radius * spacing);
            detail::track_step(plan.diagnostics, step);
            const double usable = distance - dedupe_uv;
            std::size_t insert_count =
                usable > 0.0
                    ? static_cast<std::size_t>(std::floor(usable / step))
                    : 0U;
            if (insert_count > options.max_dabs_per_segment)
            {
                insert_count = options.max_dabs_per_segment;
                ++plan.diagnostics.capped_segments;
            }
            std::size_t inserted = 0;
            for (std::size_t dab = 1; dab <= insert_count; ++dab)
            {
                const double along = step * static_cast<double>(dab);
                if (along >= distance - dedupe_uv)
                {
                    break;
                }
                if (plan.strokes.size() >= max_emitted)
                {
                    plan.diagnostics.truncated_interpolated_dabs +=
                        insert_count - inserted;
                    break;
                }
                const double t = distance > 0.0 ? along / distance : 0.0;
                sdk::FPaintStroke interpolated = *previous;
                interpolated.Uv.X =
                    detail::lerp(previous->Uv.X, current.Uv.X, t);
                interpolated.Uv.Y =
                    detail::lerp(previous->Uv.Y, current.Uv.Y, t);
                append(interpolated, true);
                ++inserted;
            }
            append(current, false);
            previous = &current;
        }
        return plan;
    }
}
