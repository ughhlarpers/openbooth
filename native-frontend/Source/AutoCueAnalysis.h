#pragma once

#include "HotCueCountdown.h"
#include <atomic>
#include <cstdint>

namespace syzygy {
using HouseCuePoints = std::array<std::optional<double>, 4>;

// Each bar uses the existing three-band envelope and the actual four beat
// intervals. The repetition check compares rhythm within adjacent bars.
struct CueBar {
    double energy = 0, bass = 0;
    std::array<double, 4> pulse{};
};

inline HouseCuePoints houseCuePoints(const Grid& grid, double duration,
    const std::vector<unsigned char>& bands, const std::atomic_bool& cancelled) {
    HouseCuePoints result{};
    if (!usableCueGrid(grid) || !std::isfinite(duration) || duration <= 0 || bands.size() < 12 || bands.size() % 3 != 0)
        return result;

    const auto firstTime = grid.variable ? std::max(0., grid.beats.front()) : 0.;
    const auto lastTime = grid.variable ? std::min(duration, grid.beats.back()) : duration;
    if (lastTime <= firstTime)
        return result;
    const double first = 4. * std::ceil(grid.beatAt(firstTime) / 4.);
    const auto count = static_cast<size_t>(std::clamp(std::floor((grid.beatAt(lastTime) - first) / 4.), 0., 144000.));
    if (count < 8)
        return result;
    const auto bins = bands.size() / 3;
    const auto binAt = [&](double beat) {
        return static_cast<size_t>(std::clamp(grid.timeAt(beat) / duration, 0., 1.) * bins);
    };
    std::vector<CueBar> bars(count);
    double peak = 0.;
    for (size_t i = 0; i < count; ++i) {
        if (cancelled.load(std::memory_order_relaxed))
            return {};
        auto& bar = bars[i];
        for (int b = 0; b < 4; ++b) {
            const auto beat = first + static_cast<double>(i) * 4. + b;
            const auto lo = binAt(beat), hi = binAt(beat + 1.);
            if (hi - lo < 4)
                return {};
            double energy = 0., bass = 0., accent = 0.;
            for (size_t j = lo; j < hi; ++j) {
                const double low = bands[j * 3], mid = bands[j * 3 + 1], high = bands[j * 3 + 2];
                energy += low + mid + high;
                bass += low;
                accent = std::max(accent, low + high);
            }
            const auto length = static_cast<double>(hi - lo);
            bar.energy += energy / (4. * length);
            bar.bass += bass / (4. * length);
            bar.pulse[static_cast<size_t>(b)] = accent / std::max(1., energy / length);
        }
        peak = std::max(peak, bar.energy);
    }
    if (peak < 8.)
        return result;

    const auto position = [&](size_t bar) { return grid.timeAt(first + static_cast<double>(bar) * 4.); };
    const auto stable = [&](size_t i) {
        const auto& left = bars[i];
        const auto& right = bars[i + 1];
        if (std::min(left.energy, right.energy) < .20 * peak || std::abs(left.energy - right.energy) > .15 * peak)
            return false;
        double distance = 0.;
        for (size_t beat = 0; beat < 4; ++beat)
            distance += std::abs(left.pulse[beat] - right.pulse[beat]);
        return distance < .85;
    };
    for (size_t i = 0; i + 2 < count / 2; ++i) {
        if (stable(i) && stable(i + 1)) {
            result[0] = position(i);
            break;
        }
    }
    for (size_t i = 4; i + 3 < count; ++i) {
        const auto& before = bars[i - 1];
        const auto& after = bars[i];
        const double quiet = std::max(before.energy, bars[i - 2].energy);
        const double bass = std::max(before.bass, bars[i - 2].bass);
        if (after.energy > quiet * 1.32 && after.energy - quiet > peak * .16 &&
            after.bass > bass * 1.45 + 3. && bars[i + 1].bass > bass * 1.30 + 3. &&
            stable(i) && stable(i + 1)) {
            result[2] = position(i);
            if (i >= 8 && (!result[0] || position(i - 8) > *result[0]))
                result[1] = position(i - 8);
            break;
        }
    }
    for (size_t i = std::max<size_t>(2, count / 2); i + 2 < count; ++i) {
        if (result[2] && position(i) <= *result[2])
            continue;
        const double louder = std::min(bars[i - 1].energy, bars[i - 2].energy);
        const double bass = std::min(bars[i - 1].bass, bars[i - 2].bass);
        if (louder - bars[i].energy > peak * .16 && bars[i].bass < .68 * bass &&
            stable(i) && stable(i + 1) && bars[i + 2].energy < louder) {
            result[3] = position(i);
            break;
        }
    }
    return result;
}
}
