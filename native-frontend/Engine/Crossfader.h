#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace syzygy {
enum class CrossfaderRoute { a, through, b };
enum class CrossfaderCurve { sharp, medium, smooth };

using CrossfaderGains = std::array<double, 4>;
inline constexpr CrossfaderGains bypassCrossfader{1, 1, 1, 1};

inline double crossfaderGain(double position, CrossfaderRoute route, CrossfaderCurve curve) noexcept {
    if (route == CrossfaderRoute::through) return 1;
    // The reference mixer uses 21 equally spaced attenuation points in dB.
    static constexpr std::array<std::array<double, 21>, 3> attenuation{{
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,-3,-20,-80},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,-.5,-1.5,-3,-5.5,-9,-15,-30,-80},
        {0,0,0,0,-.2,-.5,-.9,-1.4,-2,-2.7,-3.5,-4.5,-5.7,-7.2,-9,-11.5,-15,-20,-28,-45,-80}
    }};
    const auto p = std::clamp(position, 0., 1.);
    const auto fade = route == CrossfaderRoute::a ? p : 1 - p;
    if (fade <= 0) return 1;
    if (fade >= 1) return 0;
    const auto index = fade * 20;
    const auto lower = std::min(static_cast<std::size_t>(index), std::size_t{19});
    const auto& points = attenuation[static_cast<std::size_t>(curve)];
    return std::pow(10., std::lerp(points[lower], points[lower + 1], index - static_cast<double>(lower)) / 20.);
}
}
