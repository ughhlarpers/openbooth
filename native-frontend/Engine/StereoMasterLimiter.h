#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace syzygy::experimental {
// Standard stereo-linked output model. Alternate analogue output models are
// separate DSP. No lookahead, delay, clock, ownership or allocation is added.
class StereoMasterLimiter {
    double gain=1,attack=0,release=0;
    bool ready=false;
    static double rail(double value)noexcept{
        const double magnitude=std::abs(value);
        if(magnitude<=.98)return value;
        constexpr double span=1-.98;
        const double limited=.98+span*std::tanh((magnitude-.98)/span);
        return std::copysign(limited,value);
    }
public:
    bool reset(double rate)noexcept{
        ready=false;gain=1;
        if(!std::isfinite(rate)||rate<8000||rate>192000)return false;
        attack=1-std::exp(-1/(.0008*rate));release=1-std::exp(-1/(.12*rate));ready=true;return true;
    }
    bool process(std::span<const float> left,std::span<const float> right,
                 std::span<float> outLeft,std::span<float> outRight,bool enabled=true)noexcept{
        const auto count=left.size();
        const auto quiet=[&]{std::fill(outLeft.begin(),outLeft.end(),0.f);std::fill(outRight.begin(),outRight.end(),0.f);};
        if(!ready||!count||count>8192||right.size()!=count||outLeft.size()<count||outRight.size()<count){quiet();return false;}
        const auto overlaps=[count](const auto a,const auto b){
            const auto x=reinterpret_cast<std::uintptr_t>(a.data()),y=reinterpret_cast<std::uintptr_t>(b.data());
            return x<=y?y-x<count*sizeof(float):x-y<count*sizeof(float);
        };
        if(overlaps(outLeft,outRight)){quiet();return false;}
        for(auto output:{outLeft,outRight})for(auto input:{left,right})
            if(overlaps(output,input)&&output.data()!=input.data()){quiet();return false;}
        for(std::size_t i=0;i<count;++i)if(!std::isfinite(left[i])||!std::isfinite(right[i])){gain=1;quiet();return false;}
        for(std::size_t i=0;i<count;++i){
            const double l=left[i],r=right[i],peak=std::max(std::abs(l),std::abs(r));
            const double target=enabled&&peak*gain>.98?.98/std::max(.000001,peak):1;
            gain+=(std::min(target,1.0)-gain)*(target<gain?attack:release);
            outLeft[i]=static_cast<float>(rail(l*gain));outRight[i]=static_cast<float>(rail(r*gain));
        }
        return true;
    }
    double gainReduction()const noexcept{return gain;}
};
}
