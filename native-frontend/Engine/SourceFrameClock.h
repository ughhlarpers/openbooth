#pragma once
#include <cmath>
#include <cstdint>
#include <optional>

namespace syzygy::experimental {
// Local callback-entry correlation. Render frames are independent of recorder
// buffers; this anchor is not a calibrated speaker or network clock.
struct SourceFrameClock {
    std::int64_t hostNs = 0;
    std::uint64_t frame = 0;
    double rate = 0;

    std::optional<std::uint64_t> at(std::int64_t deadlineNs, std::int64_t nowNs, double* beforeFirstFrame=nullptr) const noexcept {
        if(hostNs<=0||nowNs<hostNs||nowNs-hostNs>250000000||deadlineNs<0||
           !std::isfinite(rate)||rate<8000||rate>192000)return {};
        const auto offset=(static_cast<long double>(deadlineNs)-hostNs)*rate/1000000000.0L;
        const auto mapped=std::ceil(static_cast<long double>(frame)+offset);
        // Use an exactly representable upper bound even with MSVC long double.
        if(mapped>=0x1p63)return {};
        if(beforeFirstFrame)*beforeFirstFrame=mapped<1?static_cast<double>(1-mapped)/rate:0;
        return static_cast<std::uint64_t>(mapped<1?1:mapped);
    }
};
}
