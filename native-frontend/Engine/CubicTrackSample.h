#pragma once
#include <algorithm>
#include <cmath>
#include <span>
#include "DeckSampleView.h"

namespace syzygy::experimental {
inline double cubicTrackSample(DeckSampleView data,double position) noexcept {
    if (!std::isfinite(position) || position<0 || position>=static_cast<double>(data.size())) return 0;
    const auto i=static_cast<std::size_t>(position);
    if (i<1 || i+2>=data.size()) return data[std::min(i,data.size()-1)];
    const double x=position-static_cast<double>(i);
    const double a=data[i-1],b=data[i],c=data[i+1],d=data[i+2];
    return .5*((((3*b-a)-3*c)+d)*x*x*x+((4*c-5*b+2*a)-d)*x*x+(c-a)*x+b+b);
}
}
