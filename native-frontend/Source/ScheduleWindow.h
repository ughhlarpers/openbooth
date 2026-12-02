#pragma once
#include <cmath>
namespace syzygy {
// Four bars can exceed ten seconds at slow tempos. Only musical transport and
// loop geometry receive the longer window; ordinary metadata keeps its bound.
inline constexpr double musicalScheduleWindowMs=120000.;
inline constexpr double metadataScheduleWindowMs=10000.;
inline bool withinScheduleWindow(double at,double now,bool musical){
    return std::isfinite(at)&&std::isfinite(now)&&at-now<=(musical?musicalScheduleWindowMs:metadataScheduleWindowMs);
}
}
