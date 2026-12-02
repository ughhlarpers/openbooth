#pragma once
#include "CubicTrackSample.h"

namespace syzygy::experimental {
// Candidate correction belongs at per-deck generation, before routing. The
// resolved motion remains caller-owned. No master/recording-only filter.
class ScratchSampleRenderer {
public:
    struct Frame {float left=0,right=0;};
    struct PreciseFrame {double left=0,right=0;};
    bool reset(std::span<const float> l,std::span<const float> r,double track,double output,
               bool correctStationary=true) noexcept {
        ready=false;
        if(l.size()<4||(!r.empty()&&r.size()!=l.size())||!std::isfinite(track)||!std::isfinite(output)
            ||track<8000||track>192000||output<8000||output>192000)return false;
        left=l;right=r.empty()?l:r;trackRate=track;step=1/(.002*output);gain=1;correct=correctStationary;ready=true;return true;
    }
    Frame process(double position,double velocity,bool held) noexcept {
        const auto value=processPrecise(position,velocity,held);
        return {static_cast<float>(value.left),static_cast<float>(value.right)};
    }
    PreciseFrame processPrecise(double position,double velocity,bool held) noexcept {
        if(!ready||!std::isfinite(position)||!std::isfinite(velocity))return {};
        // At this velocity even a 20 kHz input is below 0.02 Hz. Repeating
        // that sample is DC, not audible scratch motion. Fade only a held,
        // stationary hand; moving playback stays sample-identical at unity.
        const double target=correct&&held&&std::abs(velocity)<=1e-6?0:1;
        if(gain<target)gain=std::min(target,gain+step);
        else if(gain>target)gain=std::max(target,gain-step);
        return {cubicTrackSample(left,position*trackRate)*gain,
                cubicTrackSample(right,position*trackRate)*gain};
    }
private:
    std::span<const float> left,right;
    double trackRate=48000,step=0,gain=1;
    bool ready=false,correct=true;
};
}
