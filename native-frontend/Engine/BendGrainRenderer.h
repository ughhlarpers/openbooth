#pragma once
#include "StereoGrainSearch.h"
#include "CubicTrackSample.h"

namespace syzygy::experimental {
// Editable per-deck bend sample generation. Position is supplied by the caller:
// this class cannot change jog motion, transport, clocks, or routing. Finite
// differential validation precedes any production-engine integration.
class BendGrainRenderer {
public:
    enum class Correlation { stereo, leftOnlyReference };
    struct Frame { float left=0, right=0; };
    struct PreciseFrame {double left=0,right=0;};

    bool reset(StereoGrainSearch::Query source, double position,
               Correlation comparison=Correlation::stereo) noexcept {
        ready=false;
        if (!std::isfinite(position) || source.left.size()<4
            || (!source.right.empty() && source.right.size()!=source.left.size())
            || !std::isfinite(source.trackRate) || source.trackRate<8000 || source.trackRate>192000
            || !std::isfinite(source.outputRate) || source.outputRate<8000 || source.outputRate>192000) return false;
        query=source;mode=comparison;
        hop=static_cast<std::uint64_t>(std::floor(.015*source.outputRate+.5));
        half=hop/2;query.overlapFrames=static_cast<int>(half);
        output=half;lastGrain=0;
        starts={position-static_cast<double>(half)/query.outputRate,0};
        ready=true;return true;
    }
    Frame process(double resolvedPosition, double keyRatio=1) noexcept {
        const auto value=processPrecise(resolvedPosition,keyRatio);
        return {static_cast<float>(value.left),static_cast<float>(value.right)};
    }
    PreciseFrame processPrecise(double resolvedPosition, double keyRatio=1) noexcept {
        if (!ready || !std::isfinite(resolvedPosition)
            || !std::isfinite(keyRatio) || keyRatio<=0 || keyRatio>4) return {};
        const auto at=output++, grain=at/half;
        if (grain!=lastGrain) {
            auto search=query;
            search.previousStartSeconds=starts[(grain+1)%2];
            search.desiredStartSeconds=resolvedPosition;
            if (mode==Correlation::leftOnlyReference) search.right={};
            starts[grain%2]=StereoGrainSearch::find(search,mode!=Correlation::leftOnlyReference).startSeconds;
            lastGrain=grain;
        }
        double left=0,right=0;
        const auto rightSamples=query.right.empty()?query.left:query.right;
        for (auto k=grain>0?grain-1:0; k<=grain; ++k) {
            const auto age=at-k*half;
            if (age>=hop) continue;
            const double position=(starts[k%2]+static_cast<double>(age)*keyRatio/query.outputRate)*query.trackRate;
            if (position<0 || position>=static_cast<double>(query.left.size())) continue;
            constexpr double twoPi=6.283185307179586;
            const double weight=.5-.5*std::cos(twoPi*static_cast<double>(age)/static_cast<double>(hop));
            left+=cubicTrackSample(query.left,position)*weight;
            right+=cubicTrackSample(rightSamples,position)*weight;
        }
        return {left,right};
    }
private:
    bool ready=false;
    StereoGrainSearch::Query query;
    Correlation mode=Correlation::stereo;
    std::array<double,2> starts{};
    std::uint64_t output=0,lastGrain=0,hop=0,half=0;
};
}
