#pragma once

#include "MusicalGrid.h"
#include <array>

namespace syzygy {
struct HotCueDistance {
    size_t slot;
    double beats;
};

inline bool usableCueGrid(const Grid& grid) {
    if (!std::isfinite(grid.bpm) || grid.bpm < 20 || grid.bpm > 400 || !std::isfinite(grid.origin))
        return false;
    if (!grid.variable)
        return true;
    if (grid.beats.size() < 2 || !std::isfinite(grid.beats.front()))
        return false;
    for (size_t i = 1; i < grid.beats.size(); ++i) {
        const auto period = grid.beats[i] - grid.beats[i - 1];
        if (!(period >= .15 - 1e-8 && period <= 3. + 1e-8))
            return false;
    }
    return true;
}

// Call with a validated grid. A loop's end is exclusive in the render graph.
inline std::optional<HotCueDistance> nextHotCue(
    const Grid& grid, const std::array<std::optional<double>, 8>& cues,
    double position, double duration, bool looping, double start, double end) {
    const auto measured = [&](double time) {
        return !grid.variable || (time >= grid.beats.front() && time <= grid.beats.back());
    };
    if (!std::isfinite(position) || !measured(position))
        return {};
    std::optional<HotCueDistance> next;
    for (size_t i = 0; i < cues.size(); ++i) {
        if (!cues[i])
            continue;
        const auto cue = *cues[i];
        if (!std::isfinite(cue) || cue < 0 || cue >= duration || !measured(cue) || (looping && cue >= end))
            continue;
        double distance = 0.;
        if (cue > position)
            distance = grid.beatAt(cue) - grid.beatAt(position);
        else if (looping && position >= start && position < end && cue >= start && measured(start) && measured(end))
            distance = grid.beatAt(end) - grid.beatAt(position) + grid.beatAt(cue) - grid.beatAt(start);
        if (distance > 1e-8 && (!next || distance < next->beats))
            next = HotCueDistance{i, distance};
    }
    return next;
}
}
